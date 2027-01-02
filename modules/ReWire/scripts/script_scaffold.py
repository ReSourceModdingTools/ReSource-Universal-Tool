"""Script scaffolds: a new menu or HUD element, in a new mod or added to an existing one.

script-scaffold list
script-scaffold menu --mod DIR --name NAME [--title TEXT] [--open-from MENU [--open-button BUTTON]] [--dev-menu]
script-scaffold hud  --mod DIR --name NAME (--asset ui/NAME.rpak | --project control.json) [--bundle DIR]
                     [--surface ID] [--sort N] [--value ARG=TYPE:VALUE ...] [--track ARG=TYPE:RUI_TRACK_X ...]
Both take --game DIR to check the names against an install, and --id ID --author NAME when the mod is new.

A scaffold is a folder in modules/ReWire/scaffold with a scaffold.json and its templates. The RUI calls of a HUD
element come from ReInterface (rui_script.py), its RPAK from a ReInterface bundle.
"""

from __future__ import annotations

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402
import rut_scratch  # noqa: E402

sys.path.insert(1, str(rut_paths.ROOT / 'modules/ReInterface/rui'))

import argparse
import json
import os
import re

import rui_script  # noqa: E402
import universal_mod_files as mod_files  # noqa: E402
from plugin_scaffold import DEVICES, KEYWORDS, Refused  # noqa: E402

SCAFFOLD = Path(__file__).resolve().parents[1] / 'scaffold'
PROFILES = SCAFFOLD.parent / 'profiles'
API_FORMAT = 'resource-script-api-v1'
SCRIPT_LIST = mod_files.SCRIPT_ROOT + '/scripts.rson'
PAK_FOLDER = 'paks/Win64'
PRELOAD = PAK_FOLDER + '/preload.rson'
SCRIPT_SUFFIXES = ('.nut', '.gnut')
TITLE = 'Nothing was created'
IDENTIFIER = re.compile(r'[A-Za-z_][A-Za-z0-9_]*')
# Comments and string literals, blanked before a script is searched for code.
NOT_CODE = re.compile(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"', re.S)


def refuse(reason):
    raise Refused(TITLE, reason)


def scaffolds():
    found = {}
    for path in sorted(SCAFFOLD.glob('*/scaffold.json')):
        value = json.loads(path.read_text(encoding='utf-8'))
        found[value['id']] = dict(value, folder=path.parent)
    return found


def read_text(path):
    """Text with its own line ends, without a byte order mark."""
    return Path(path).read_bytes().decode('utf-8-sig')


def code_only(text):
    """The same text at the same offsets, with comments and strings blanked."""
    return NOT_CODE.sub(lambda m: re.sub(r'[^\n]', ' ', m[0]), text)


def scripts_below(folder):
    for where, _, names in os.walk(folder):
        for name in sorted(names):
            if name.lower().endswith(SCRIPT_SUFFIXES):
                yield Path(where, name)


def global_functions(code):
    found = set(re.findall(r'^[ \t]*global\s+function\s+(\w+)', code, re.M))
    if re.search(r'^[ \t]*globalize_all_functions\b', code, re.M):
        found |= set(re.findall(r'\bfunction\s+(\w+)\s*\(', code))
    return found


def check_identifier(value, what):
    if not IDENTIFIER.fullmatch(value) or value in KEYWORDS or value.lower() in DEVICES:
        refuse(f'"{value}" is not a usable {what}. '
               'Use letters, digits and _, start with no digit, and avoid reserved words.')
    return value


def check_text(value, what):
    if not value.strip() or not value.isprintable() or '"' in value or '\\' in value:
        refuse(f'The {what} needs text on 1 line without quotes or backslashes.')
    return value


# HUD arguments

def _literal(kind, text):
    try:
        if kind == 'bool':
            return {'true': 'true', '1': 'true', 'false': 'false', '0': 'false'}[text.strip().lower()]
        if kind == 'int':
            return str(int(text, 0))
        if kind in ('float', 'gametime'):
            return rui_script._number(float(text))
        if kind in ('float2', 'float3'):
            numbers = [float(part) for part in text.split()]
            if len(numbers) != int(kind[-1]):
                raise ValueError
            return rui_script._vector((numbers + [0.0])[:3])
        if kind in ('asset', 'image'):
            return '$"' + check_text(text, kind) + '"'
        return json.dumps(check_text(text, kind), ensure_ascii=False)
    except (KeyError, ValueError) as error:
        if isinstance(error, Refused):
            raise
        refuse(f'"{text}" is not a {kind}.')


def _argument(row, offered, form):
    name, equals, rest = row.partition('=')
    kind, colon, value = rest.partition(':')
    if not (name and equals and colon and value):
        refuse(f'"{row}" is not in the form {form}.')
    suffix = {item.lower(): item for item in offered}.get(kind.lower())
    if not suffix:
        refuse(f'"{kind}" is not an argument type here. Use ' + ', '.join(item.lower() for item in offered) + '.')
    return json.dumps(check_text(name, 'argument name')), suffix, value


def hud_arguments(name, values, tracks):
    lines = []
    for row in values:
        argument, suffix, value = _argument(row, [item[0] for item in rui_script.SETTERS], 'NAME=TYPE:VALUE')
        lines.append(f'\t{name}_Set{suffix}( rui, {argument}, {_literal(suffix.lower(), value)} )')
    if tracks:
        lines.append('\tentity player = GetLocalClientPlayer()')
    for row in tracks:
        argument, suffix, value = _argument(row, rui_script.TRACKERS, 'NAME=TYPE:RUI_TRACK_NAME')
        lines.append(f'\t{name}_Track{suffix}( rui, {argument}, player, {check_identifier(value, "track")} )')
    return '\n'.join(lines)


def hud_manifest(name, surface, asset=None, project=None, sort=None):
    """The ReInterface project the bindings are generated from, placed on the chosen HUD surface."""
    if bool(asset) == bool(project):
        refuse('Choose either the RUI asset or a ReInterface project.')
    if project:
        manifest = json.loads(read_text(project))
        if not isinstance(manifest, dict) or not isinstance(manifest.get('name'), str):
            refuse(f'{project} is not a ReInterface project.')
        if manifest.get('native_version') == 30:
            refuse('This is a Titanfall 2 widget. Convert it for Season 3 in ReInterface first.')
        placement = dict(manifest.get('script_placement') or {})
    else:
        manifest, placement = dict(name=check_text(asset, 'asset')), dict(asset=asset)
    placement.update(mode='screen', prefix=name, draw_group=surface['drawGroup'])
    if sort is not None:
        placement['sort_key'] = sort
    return dict(manifest, script_placement=placement)


# Mod files

def _append(text, block):
    """block at the end of a file, in the file's own line ends."""
    newline = '\r\n' if '\r\n' in text else '\n'
    head = text.rstrip()
    return (head + newline * 2 if head else '') + block.replace('\n', newline)


def _add_paks(text, names):
    """names at the end of the Paks list, keeping the rest of the file."""
    code = re.sub(r'//[^\n]*|/\*.*?\*/', lambda m: re.sub(r'[^\n]', ' ', m[0]), text, flags=re.S)
    found = re.search(r'\bPaks\s*:\s*\[([^\]]*)\]', code)
    if not found:
        return _append(text, 'Paks:\n[\n' + ''.join(f'    {name}\n' for name in names) + ']\n')
    listed = {item.strip('"').lower() for item in re.split(r'[\s,]+', found[1])}
    new = [name for name in names if name.lower() not in listed]
    newline = '\r\n' if '\r\n' in text else '\n'
    at = found.end(1)
    lead = '' if text[:at].endswith('\n') else newline
    return text[:at] + (lead + ''.join(f'    {name}{newline}' for name in new) if new else '') + text[at:]


def _call_from_entry(mod, callback, call):
    """(path in the mod, new text) with call added to the mod's own entry point, or None when it has none."""
    found = []
    for path in scripts_below(mod / mod_files.SCRIPT_ROOT):
        text = read_text(path)
        for match in re.finditer(r'\bfunction\s+' + re.escape(callback) + r'\s*\(\s*\)\s*\{', code_only(text)):
            found.append((path, text, match.end()))
    if not found:
        return None
    if len(found) > 1:
        refuse(f'{callback} is defined more than once: ' + ', '.join(str(row[0]) for row in found) + '.')
    path, text, at = found[0]
    newline = '\r\n' if '\r\n' in text else '\n'
    rest = text[at:]
    after = '' if re.match(r'[ \t]*\r?\n', rest) else newline
    return path.relative_to(mod).as_posix(), text[:at] + newline + '\t' + call + after + rest


def _bundle_files(bundle):
    """({path in the mod: source file}, load order) of a ReInterface bundle."""
    from universal_redeploy import _rson_arrays

    folder = Path(bundle) / PAK_FOLDER
    if not (folder / 'preload.rson').is_file():
        refuse(f'{bundle} is not a ReInterface bundle, {PRELOAD} is missing.')
    files = {f'{PAK_FOLDER}/{p.name}': p for p in sorted(folder.iterdir()) if p.is_file() and p.name != 'preload.rson'}
    return files, _rson_arrays(folder / 'preload.rson').get('Paks', [])


def commit(root, changes):
    """Write every file or none. changes: {path in the mod: bytes}."""
    root = Path(root).resolve()
    before, made = {}, []
    try:
        for name, data in changes.items():
            target = (root / name).resolve()
            if not target.is_relative_to(root) or target == root:
                raise ValueError('A file would leave the mod folder: ' + name)
            for folder in reversed([p for p in (target.parent, *target.parent.parents) if not p.exists()]):
                folder.mkdir()
                made.append(folder)
            before[target] = target.read_bytes() if target.exists() else None
            draft = target.with_name(f'{target.name}.{os.getpid()}.new')
            try:
                draft.write_bytes(data)
                rut_scratch.replace(draft, target)
            finally:
                draft.unlink(missing_ok=True)
    except BaseException:
        for target, data in before.items():
            if data is None:
                target.unlink(missing_ok=True)
            else:
                target.write_bytes(data)
        for folder in reversed(made):
            try:
                folder.rmdir()
            except OSError:
                pass  # something else put a file there
        raise


# Checks against an install

def _api_names():
    """Natives of the script API tables ReWire shows; scripts need not use a native for it to exist."""
    names = set()
    for root in (PROFILES, rut_paths.WORKSPACE / 'game-tables'):
        for path in root.rglob('*.json') if root.is_dir() else ():
            value = json.loads(read_text(path))
            if isinstance(value, dict) and value.get('format') == API_FORMAT:
                names |= {entry['name'] for entry in value['entries']}
    return names


def check_game(game, mod, name, changes, new_scripts):
    """Refuse names the install already uses. Returns warnings for what the new files use and the install lacks."""
    game, mod = Path(game), Path(mod).resolve()
    scripts = game / 'platform' / mod_files.SCRIPT_ROOT
    if not scripts.is_dir():
        refuse(f'{game} is not the game folder, platform/{mod_files.SCRIPT_ROOT} is missing.')
    for path in changes:
        if path != SCRIPT_LIST and path.startswith('scripts/') and (game / 'platform' / path).exists():
            refuse(f'The game has its own {path}, which would be used instead. Choose another name.')

    code = code_only('\n'.join(new_scripts))
    ours, defined = global_functions(code), set(re.findall(r'\bfunction\s+(\w+)\s*\(', code))
    defined |= set(re.findall(r'\bfunctionref\s*\([^()]*\)\s*(\w+)', code))  # variables that hold a function
    menus = re.compile(r'\bAddMenu\s*\(\s*"' + re.escape(name) + '"', re.I)
    registers = any(menus.search(text) for text in new_scripts)
    words, warnings = set(), []
    import universal_mod_packs as packs

    installed = [path for root in packs.entries(game / 'mods').values() for path in scripts_below(root)]
    for path in [*scripts_below(scripts), *installed]:
        own = scripts in path.parents
        if not own and mod in path.resolve().parents:
            continue
        try:
            text = path.read_bytes().decode('utf-8', 'replace')
        except OSError as error:
            warnings.append(f'{path} could not be read and was not checked: {error.strerror}')
            continue
        theirs = code_only(text)
        if own:
            words |= set(re.findall(r'\w+', theirs))
        clash = sorted(ours & global_functions(theirs))
        what = f'the function {clash[0]}' if clash else f'a menu {name}' if registers and menus.search(text) else None
        if what and own:
            refuse(f'{path} already has {what}. Choose another name.')
        if what:
            warnings.append(f'{path} also has {what}. The 2 mods cannot be used together.')

    used = set(re.findall(r'\b([A-Za-z_]\w*)\s*\(', code)) | set(re.findall(r'\b[A-Z][A-Z0-9]*_[A-Z0-9_]+\b', code))
    missing = used - defined - words
    if missing:
        missing -= _api_names()
    if missing:
        warnings.append('Not found in the scripts of this game: ' + ', '.join(sorted(missing)))

    presets = {}
    for path, data in changes.items():
        if path.endswith('.menu'):
            for preset in re.findall(r'^\s*InheritProperties\s+"?(\w+)', data.decode('utf-8'), re.M):
                presets.setdefault(preset, path)
    if presets:
        sections = set()
        for path in (game / 'platform/resource').rglob('*.res'):
            sections |= set(re.findall(r'^\s*"?(\w+)"?\s*$', path.read_bytes().decode('utf-8', 'replace'), re.M))
        lost = sorted(set(presets) - sections)
        if lost:
            warnings.append('Control styles not found in the interface schemes of this game: ' + ', '.join(lost))
    return warnings


def create(kind, mod, name, *, title=None, mod_id=None, author=None, game=None, marks=None, parts=(), bundle=None,
           manifest=None):
    """Add 1 scaffold to a mod folder, making the mod when the folder is new or empty."""
    scaffold = scaffolds()[kind]
    check_identifier(name, 'name')
    title = check_text(title or name, 'title')
    mod = Path(mod).expanduser().absolute()
    vdf = mod / 'mod.vdf'
    changes = {}
    if vdf.is_file():
        found = mod_files.read_mod_id(vdf)
        if mod_id and mod_id != found:
            refuse(f'The mod id is {found}, not {mod_id}.')
        mod_id = found
    elif mod.exists() and (not mod.is_dir() or any(mod.iterdir())):
        refuse(f'{mod} is not a mod, mod.vdf is missing.')
    else:
        if not mod_id or not (author or '').strip():
            refuse('A new mod needs an id and an author.')
    error = mod_files.mod_id_error(mod_id)
    if error:
        refuse(error + '.')
    if not vdf.is_file():
        fields = dict(name=mod.name, id=mod_id, description=title, version='1.0.0', author=author)
        changes['mod.vdf'] = mod_files.mod_vdf(fields).encode('utf-8')

    marks = {'NAME': name, 'FILE': name.lower(), 'TITLE': title, **(marks or {})}

    def fill(text):
        # Longer marks first; a mark on a line of its own leaves no blank line when it is empty.
        for key in sorted(marks, key=len, reverse=True):
            if not marks[key]:
                text = text.replace(f'@{key}@\n', '')
            text = text.replace(f'@{key}@', marks[key])
        return text

    if scaffold.get('menuFile'):
        marks['MENU_FILE'] = fill(scaffold['menuFile'])
    chosen = [part for part in scaffold.get('parts', []) if part['option'] in parts]
    marks['PART_CALLS'] = '\n'.join('\t' + fill(part['call']) for part in chosen)

    context, listed, new_scripts = scaffold['context'], [], []
    for row in scaffold['files']:
        if row.get('generate') == 'rui_bindings':
            text = rui_script.generate(manifest)
        else:
            text = (scaffold['folder'] / row['template']).read_text(encoding='utf-8')
            if row.get('script'):
                text += ''.join((scaffold['folder'] / part).read_text(encoding='utf-8')
                                for part in dict.fromkeys(part['template'] for part in chosen))
            text = fill(text)
        path = fill(row['path'])
        if (mod / path).exists():
            refuse(f'The mod already has {path}. Choose another name.')
        changes[path] = text.encode('utf-8')
        if row.get('script'):
            listed.append(path.removeprefix(mod_files.SCRIPT_ROOT + '/'))
            new_scripts.append(text)

    callback = mod_files.mod_init_callback(mod_id, context)
    call = fill(scaffold['init']) + '()'
    entry = _call_from_entry(mod, callback, call)
    if entry:
        changes[entry[0]] = entry[1].encode('utf-8')
    else:
        folder = Path(listed[-1]).parent.as_posix()
        path = f'{folder}/{mod_files.normalized_mod_id(mod_id).lower()}_{context.lower()}_init.gnut'
        if (mod / mod_files.SCRIPT_ROOT / path).exists():
            refuse(f'The mod already has {path}, without the function {callback}.')
        text = (f'global function {callback}\n\n// The game calls this. It can run more than once.\n'
                f'void function {callback}()\n{{\n\t{call}\n}}\n')
        changes[f'{mod_files.SCRIPT_ROOT}/{path}'] = text.encode('utf-8')
        listed.append(path)
        new_scripts.append(text)
    listing = mod / SCRIPT_LIST
    changes[SCRIPT_LIST] = _append(read_text(listing) if listing.is_file() else '',
                                   mod_files.scripts_rson([(context, listed)])).encode('utf-8')

    def script_text(script):
        path = f'{mod_files.SCRIPT_ROOT}/{script}'
        return changes[path].decode('utf-8') if path in changes else read_text(mod / path) if (mod / path).is_file() else None

    for script, text in mod_files.start_functions(mod_id, script_text('scripts.rson'), script_text)[1].items():
        changes[f'{mod_files.SCRIPT_ROOT}/{script}'] = text.encode('utf-8')
    if bundle:
        paks, order = _bundle_files(bundle)
        for path, source in paks.items():
            data = source.read_bytes()
            if (mod / path).is_file():
                if (mod / path).read_bytes() != data:
                    refuse(f'The mod already has another {path}.')
                continue
            changes[path] = data
        preload = mod / PRELOAD
        changes[PRELOAD] = _add_paks(read_text(preload) if preload.is_file() else '', order).encode('utf-8')

    warnings = check_game(game, mod, name, changes, new_scripts) if game else []
    changed = [path for path in changes if (mod / path).exists()]
    commit(mod, changes)
    return dict(ok=True, mod=str(mod), id=mod_id, added=[path for path in changes if path not in changed],
                changed=changed, warnings=warnings, note=fill(scaffold['note']))


def new_menu(mod, name, *, title=None, open_from=None, open_button='BUTTON_X', dev_menu=False, **common):
    title = title or name
    marks, parts = {}, []

    def label(button):
        # The footer shows the button in front of its text; a localization token has to stand alone.
        return title if title.startswith('#') else f'%[{button.removeprefix("BUTTON_")}_BUTTON|]% {title}'

    if open_from:
        check_identifier(open_from, 'menu name')
        check_identifier(open_button, 'button')
        marks.update(OPEN_FROM=open_from, OPEN_BUTTON=open_button, OPEN_LABEL=label(open_button))
        parts.append('open_from')
    if dev_menu:
        marks['DEV_LABEL'] = label('BUTTON_X')
        parts.append('dev_menu')
    return create('menu', mod, name, title=title, marks=marks, parts=parts, **common)


def new_hud(mod, name, *, asset=None, project=None, surface=None, sort=None, values=(), tracks=(), **common):
    check_identifier(name, 'name')
    surfaces = scaffolds()['hud']['surfaces']
    surface = surface or next(iter(surfaces))
    if surface not in surfaces:
        refuse(f'"{surface}" is not a HUD surface. Use ' + ', '.join(surfaces) + '.')
    manifest = hud_manifest(name, surfaces[surface], asset, project, sort)
    shown = manifest['script_placement'].get('asset') or manifest['name']
    marks = dict(ASSET=shown, TOPOLOGY=surfaces[surface]['topology'], ARGUMENTS=hud_arguments(name, values, tracks))
    return create('hud', mod, name, marks=marks, manifest=manifest, **common)


def main(args):
    parser = argparse.ArgumentParser(
        prog='universal_worker.py script-scaffold', description='New menus and HUD elements')
    actions = parser.add_subparsers(dest='action', required=True)
    offered = scaffolds()
    actions.add_parser('list', help='What can be created')
    common = argparse.ArgumentParser(add_help=False)
    common.add_argument('--mod', required=True, help='Mod folder: an existing mod, or a new folder')
    common.add_argument('--name', required=True)
    common.add_argument('--title', help='Text shown to the player')
    common.add_argument('--id', dest='mod_id', help='Id of a new mod')
    common.add_argument('--author', help='Author of a new mod')
    common.add_argument('--game', help='Installed game folder, to check the names against')
    action = actions.add_parser('menu', parents=[common], help=offered['menu']['about'])
    action.add_argument('--open-from', metavar='MENU', help='Menu whose footer gets an entry that opens this one')
    action.add_argument('--open-button', default='BUTTON_X', help='Button of that entry')
    action.add_argument('--dev-menu', action='store_true', help='Add an entry to the developer menu')
    action = actions.add_parser('hud', parents=[common], help=offered['hud']['about'])
    action.add_argument('--asset', help='RUI asset, for example ui/my_widget.rpak')
    action.add_argument('--project', help='ReInterface project of the widget')
    action.add_argument('--bundle', help='ReInterface bundle folder whose RPAKs go into the mod')
    action.add_argument('--surface', choices=list(offered['hud']['surfaces']))
    action.add_argument('--sort', type=int, help='Higher is drawn later')
    action.add_argument('--value', dest='values', action='append', default=[], metavar='ARG=TYPE:VALUE')
    action.add_argument('--track', dest='tracks', action='append', default=[], metavar='ARG=TYPE:RUI_TRACK_NAME')
    opts = vars(parser.parse_args(args))
    kind = opts.pop('action')
    try:
        if kind == 'list':
            rows = [{key: row[key] for key in ('id', 'label', 'about', 'surfaces') if key in row}
                    for row in offered.values()]
            value = dict(ok=True, scaffolds=rows)
        else:
            value = (new_menu if kind == 'menu' else new_hud)(opts.pop('mod'), opts.pop('name'), **opts)
    except Refused as error:
        value = dict(ok=False, errors=[error.row])
    except (ValueError, OSError) as error:
        value = dict(ok=False, errors=[dict(message=str(error))])
    print(json.dumps(value))
    return 0 if value['ok'] else 1


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
