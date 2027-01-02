"""Native plugin projects for the SDK: start one from feature templates, and build it.

plugin-scaffold features
plugin-scaffold new   --name NAME --out DIR --features ID [ID ...] [--game DIR]
plugin-scaffold build FOLDER [--sdk DIR] [--game DIR]

A feature is a folder in modules/ReDeploy/plugins/scaffold/features with a feature.json; a part several features share is a
folder in scaffold/parts with a part.json. New ones need no change here. Installing stays with universal_replug.py.
"""

from __future__ import annotations

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402,F401  (finds every scripts folder and the workspace)
import rut_scratch  # noqa: E402

import argparse
import json
import os
import re
import shutil
import subprocess

SCAFFOLD = Path(__file__).resolve().parents[1] / 'plugins/scaffold'
# Every plugin reports to the console through these, so a new one gets the same files.
SHARED = ('plugin_output.cpp', 'plugin_host.cpp')  # the files they include come along by themselves
PROFILE = 'build-profile.json'
FORMAT = 'resource-plugin-build-v1'
SDK_MARKER = 'src/pluginsystem/ipluginsystem.h'
MERGED = ('defines', 'forceIncludes', 'libraries', 'libraryLists', 'sdkIncludes', 'sdkForceIncludes', 'sdkLibraries',
          'linkOptions')

# C++20 keywords and alternative tokens: a name must be usable as a C++ and as a Squirrel identifier.
KEYWORDS = set('''alignas alignof and and_eq asm auto bitand bitor bool break case catch char char8_t char16_t char32_t
class compl concept const consteval constexpr constinit const_cast continue co_await co_return co_yield decltype
default delete do double dynamic_cast else enum explicit export extern false float for friend goto if inline int long
mutable namespace new noexcept not not_eq nullptr operator or or_eq private protected public register reinterpret_cast
requires return short signed sizeof static static_assert static_cast struct switch template this thread_local throw
true try typedef typeid typename union unsigned using virtual void volatile wchar_t while xor xor_eq
function local null foreach in yield typeof instanceof clone resume base constructor thread table array entity var
global globalize_all_functions untyped expect ornull'''.split())
# Device names Windows keeps for itself, so no file can have them.
DEVICES = {'con', 'prn', 'aux', 'nul', *(f'{d}{n}' for d in ('com', 'lpt') for n in range(10))}


class Refused(ValueError):
    def __init__(self, title, reason, **more):
        self.row = dict(title=title, reason=reason, message=f'{title}. {reason}', **more)
        super().__init__(self.row['message'])


def _manifests(kind, name):
    found = {}
    for path in sorted((SCAFFOLD / kind).glob('*/' + name)):
        value = json.loads(path.read_text(encoding='utf-8'))
        if value['id'] in found:
            raise ValueError(f'Two templates are called {value["id"]}')
        found[value['id']] = dict(value, folder=path.parent)
    return found


def features():
    return _manifests('features', 'feature.json')


def parts():
    return _manifests('parts', 'part.json')


def check_name(name):
    title = 'The plugin was not created'
    if not re.fullmatch(r'[A-Za-z_][A-Za-z0-9_]*', name):
        raise Refused(title, f'"{name}" is not a usable name. Use letters, digits and _, and start with no digit.')
    if name in KEYWORDS or name.lower() in DEVICES:
        raise Refused(title, f'"{name}" is a reserved word.')


def _game_plugin(game, name):
    """A DLL of this name anywhere the game's own binaries or plugins are."""
    from universal_replug import Layout

    layout = Layout(game)
    folders = {layout.folder, layout.direct, layout.root, *layout.direct.parents} - set(layout.root.parents)
    wanted = f'{name}.dll'.lower()
    return next((p for f in sorted(folders) if f.is_dir() for p in f.iterdir() if p.name.lower() == wanted), None)


def _write_new(files, target):
    """All files or none. The folder appears under its own name only when it is complete."""
    target.parent.mkdir(parents=True, exist_ok=True)
    draft = target.with_name(f'.{target.name}.{os.getpid()}.new')
    draft.mkdir()
    try:
        for name, text in files.items():
            with (draft / name).open('w', encoding='utf-8', newline='\n') as stream:
                stream.write(text)
        rut_scratch.publish(draft, target)
    except BaseException:
        shutil.rmtree(draft, ignore_errors=True)
        raise


def new(name, out, chosen, game=None):
    title = 'The plugin was not created'
    check_name(name)
    offered, shared = features(), parts()
    unknown = [f for f in chosen if f not in offered]
    if unknown or not chosen:
        raise Refused(title, 'Choose from these features: ' + ', '.join(offered) + '.')
    target = Path(out).expanduser().absolute() / name
    if target.exists():
        raise Refused(title, f'{target} already exists.')
    taken = _game_plugin(game, name) if game else None
    if taken:
        raise Refused(title, f'The game already has {taken}. Choose another name.')

    # Template order, not the order they were ticked in, so the same choice always gives the same plugin.
    picked = [value for key, value in offered.items() if key in set(chosen)]
    needed = {need for value in picked for need in value.get('needs', [])}
    missing = needed - set(shared)
    if missing:
        raise ValueError('A template needs parts that do not exist: ' + ', '.join(sorted(missing)))
    rows = [value for key, value in shared.items() if key in needed] + picked

    def fill(text):
        return text.replace('@NAME@', name)

    files, merged = {}, {key: [] for key in MERGED}
    core = SCAFFOLD / 'core'
    for path in sorted(p for p in core.iterdir() if p.is_file()):
        files[path.name] = path.read_text(encoding='utf-8')
    shared = list(SHARED)
    for file in shared:  # grows while it runs: each file brings the files that it includes
        files[file] = (rut_paths.ROOT / 'foundation' / file).read_text(encoding='utf-8')
        shared += [name for name in re.findall(r'(?m)^#include "([^"]+)"', files[file])
                   if name not in shared and (rut_paths.ROOT / 'foundation' / name).is_file()]
    for row in rows:
        for file in row['files']:
            if file in files:
                raise ValueError(f'Two templates write {file}')
            files[file] = (row['folder'] / file).read_text(encoding='utf-8')
        for key in MERGED:
            merged[key] += [value for value in row.get(key, []) if value not in merged[key]]

    declared, table = '', ''
    for row in rows:
        if not row.get('load'):
            continue
        unload = row.get('unload')
        declared += f'bool {row["load"]}();\n' + (f'void {unload}();\n' if unload else '')
        table += f'    {{"{row["id"]}", &{row["load"]}, {"&" + unload if unload else "nullptr"}}},\n'
    uses_sdk = any(merged[key] for key in MERGED if key.startswith('sdk') or key == 'libraryLists')
    sdk_note = ('It also needs the source of the SDK, already built once. Pass `-SdkRoot` or set `RUT_SDK_ROOT`.\n'
                if uses_sdk else '')
    about = '\n\n'.join(f'## {row["label"]}\n\n{row["about"]}. See `{row["files"][0]}`.'
                        + (f'\n\n{row["note"]}' if row.get('note') else '') for row in picked)
    marks = {'@DECLARATIONS@\n': declared, '@ROWS@': table, '@SDK_NOTE@\n': sdk_note, '@FEATURES@': about}
    for file, text in files.items():
        for mark, value in marks.items():
            text = text.replace(mark, value)
        files[file] = fill(text)

    profile = dict(format=FORMAT, name=name, features=[row['id'] for row in picked], standard='c++20',
                   sources=[file for file in files if file.endswith('.cpp')], sdk=uses_sdk, sdkMarker=SDK_MARKER,
                   **merged)
    files[PROFILE] = json.dumps(profile, indent=1, ensure_ascii=False) + '\n'
    natives = [entry for row in picked for entry in row.get('natives', [])]
    if natives:
        table = dict(format='resource-script-api-v1', origin='plugin', source=name, entries=natives)
        files[f'{name}.script_api.json'] = fill(json.dumps(table, indent=1, ensure_ascii=False)) + '\n'
    _write_new(files, target)
    return dict(ok=True, folder=str(target), files=sorted(files))


def _is_sdk(folder):
    return (Path(folder) / SDK_MARKER).is_file()


def find_sdk(given=None, game=None):
    title = 'The plugin was not built'
    if given:
        if not _is_sdk(given):
            raise Refused(title, f'{given} is not the source of the SDK, {SDK_MARKER} is missing.', needs='sdk')
        return Path(given)
    if os.environ.get('RUT_SDK_ROOT') and _is_sdk(os.environ['RUT_SDK_ROOT']):
        return Path(os.environ['RUT_SDK_ROOT'])
    found = []
    for folder, below, _ in os.walk(game) if game else ():
        if _is_sdk(folder):
            found.append(folder)
            below.clear()
    if len(found) == 1:
        return Path(found[0])
    reason = ('Several SDK source folders were found: ' + ', '.join(found) if found
              else 'It needs the source of the SDK, and none was found')
    raise Refused(title, reason + '. Choose the folder.', needs='sdk')


def build(folder, sdk=None, game=None):
    title = 'The plugin was not built'
    folder = Path(folder).expanduser().absolute()
    if not (folder / PROFILE).is_file():
        raise Refused(title, f'{folder} is not a plugin project, {PROFILE} is missing.')
    profile = json.loads((folder / PROFILE).read_text(encoding='utf-8'))
    if profile.get('format') != FORMAT:
        raise Refused(title, f'{PROFILE} is not a format RUT can read.')
    command = ['powershell.exe', '-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File',
               str(folder / 'build.ps1')]
    if profile['sdk']:
        command += ['-SdkRoot', str(find_sdk(sdk, game))]
    dll = folder / 'bin' / f'{profile["name"]}.dll'
    before = dll.stat().st_mtime_ns if dll.is_file() else None
    run = subprocess.run(command, cwd=folder, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                         stderr=subprocess.STDOUT, creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
    output = run.stdout.decode('utf-8', 'replace')
    if run.returncode or not dll.is_file() or dll.stat().st_mtime_ns == before:
        # The compiler's and linker's own error lines; without any, everything that was printed.
        lines = [line.strip() for line in output.splitlines() if re.search(r'\berror\s+[A-Z]+\d+\s*:', line)]
        raise Refused(title, '\n'.join(dict.fromkeys(lines)) or output.strip() or 'The build printed nothing.')
    return dict(ok=True, dll=str(dll), warnings=len(re.findall(r'\bwarning\s+[A-Z]+\d+\s*:', output)))


def main(args):
    parser = argparse.ArgumentParser(prog='universal_worker.py plugin-scaffold', description='Native plugin projects')
    actions = parser.add_subparsers(dest='action', required=True)
    actions.add_parser('features', help='What a new plugin can start with')
    action = actions.add_parser('new', help='Create a plugin project')
    action.add_argument('--name', required=True)
    action.add_argument('--out', required=True, help='Folder the project folder is created in')
    action.add_argument('--features', nargs='+', required=True)
    action.add_argument('--game', help='Installed game folder, to refuse a name it already uses')
    action = actions.add_parser('build', help='Build a plugin project')
    action.add_argument('folder')
    action.add_argument('--sdk', help='Source folder of the SDK')
    action.add_argument('--game', help='Installed game folder, searched for the SDK source')
    opts = parser.parse_args(args)
    try:
        if opts.action == 'features':
            rows = [{key: row[key] for key in ('id', 'label', 'about', 'needs')} for row in features().values()]
            value = dict(ok=True, features=rows)
        elif opts.action == 'new':
            value = new(opts.name, opts.out, opts.features, opts.game)
        else:
            value = build(opts.folder, opts.sdk, opts.game)
    except Refused as error:
        value = dict(ok=False, errors=[error.row])
    except (ValueError, OSError) as error:
        value = dict(ok=False, errors=[dict(message=str(error))])
    print(json.dumps(value))
    return 0 if value['ok'] else 1


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
