"""Says whether a plugin DLL was built from the sources that are here.

plugins/build_plugin.ps1 puts 1 string into every DLL: "RUT-PLUGIN-SOURCES:", the mark, a zero byte. The mark is the
SHA-256 over everything of RUT that goes into the plugin: the sources its build-profile.json names, each file they
include, and the settings of the profile. A pack has those of all its parts. Found by content, never by file time.

python plugins/plugin_sources.py                the state of every plugin, exit code 1 when a DLL does not fit
python plugins/plugin_sources.py --old          only the names of the plugins whose DLL has to be built
python plugins/plugin_sources.py --mark NAME    the mark of the plugin in plugins/NAME
python plugins/plugin_sources.py --dll FILE ... the mark inside a DLL
"""
import hashlib
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PREFIX = b'RUT-PLUGIN-SOURCES:'
# An include can also be named by a macro: #define PLUGIN_FEATURES "features.hpp", or the same among the profile's defines.
INCLUDE = re.compile(r'^[ \t]*#[ \t]*(?:include|define[ \t]+\w+)[ \t]*["<]([^">\n]+)[">]', re.M)
DEFINED = re.compile(r'^\w+=["<]([^">]+)[">]$')
# What a profile says for people or for the tests. It does not change the DLL.
NOT_BUILT = ('tests', 'features', 'about', 'format')


def _json(path: Path) -> dict:
    return json.loads(path.read_text(encoding='utf-8-sig'))


def _inside(path: Path, root: Path) -> Path | None:
    if not path.is_file():
        return None
    path = path.resolve()
    return path if path.is_relative_to(root) else None


def _follow(starts: list[Path], folders: list[Path], root: Path, found: dict[Path, bytes]) -> None:
    """Adds the files and all they include, as far as they belong to RUT. The SDK and the compiler are not RUT's."""
    waiting = list(starts)
    # The compiler also looks beside the files that include the including file.
    folders = [*folders, *dict.fromkeys(path.parent for path in starts)]
    places: dict[tuple[Path, str], Path | None] = {}  # every place is asked once, however many files include the same name
    while waiting:
        path = waiting.pop()
        if path in found:
            continue
        found[path] = content = path.read_bytes().replace(b'\r\n', b'\n')
        for name in INCLUDE.findall(content.decode('utf-8', 'replace')):
            for folder in (path.parent, *folders):
                if (place := (folder, name)) not in places:
                    places[place] = _inside(folder / name, root)
                if target := places[place]:
                    waiting.append(target)
                    break


def _part(folder: Path, root: Path, found: dict[Path, bytes]) -> dict:
    """Adds the files of 1 plugin and gives the settings it is built with."""
    profile = _json(folder / 'build-profile.json')
    starts = []
    for name in [*(profile.get('sources') or []), *(profile.get('forceIncludes') or [])]:
        if not (path := _inside(folder / name, root)):
            raise FileNotFoundError(f'{folder.name}: the source {name} is missing')
        starts.append(path)
    folders = [folder / name for name in profile.get('includes') or []]
    for value in profile.get('defines') or []:
        if hit := DEFINED.match(value):
            starts += [path for base in folders if (path := _inside(base / hit.group(1), root))][:1]
    _follow(starts, folders, root, found)
    return {key: value for key, value in profile.items() if key not in NOT_BUILT}


def mark(name: str, root: Path = ROOT) -> str | None:
    """The mark a DLL of plugins/<name> has when it is built now. None: its sources are not here."""
    root = root.resolve()
    folder = root / 'plugins' / name
    info = _json(folder / 'plugin.json') if (folder / 'plugin.json').is_file() else {}
    parts = [part for part in info.get('parts') or [] if part]
    found: dict[Path, bytes] = {}
    try:
        if parts:
            rules = _json(root / 'foundation/plugin-pack.json')
            settings = {'pack': {key: value for key, value in rules.items() if key not in NOT_BUILT},
                        'name': info.get('packName'), 'parts': parts,
                        'profiles': [_part(root / 'plugins' / part['plugin'], root, found) for part in parts]}
            _follow([(root / path).resolve() for path in rules.get('host') or []], [root], root, found)
        else:
            settings = _part(folder, root, found)
    except FileNotFoundError:
        return None
    digest = hashlib.sha256(json.dumps(settings, sort_keys=True).encode())
    for path, content in sorted((path.relative_to(root).as_posix(), content) for path, content in found.items()):
        digest.update(b'\0' + path.encode() + b'\0' + content)
    return digest.hexdigest()


def read(dll: Path) -> str | None:
    """The mark inside a DLL. None: it was built before there were marks, or not by RUT."""
    hit = re.search(re.escape(PREFIX) + rb'([0-9a-f]{64})\0', Path(dll).read_bytes())
    return hit.group(1).decode() if hit else None


def problem(name: str, dll: Path, root: Path = ROOT) -> str:
    """Why this DLL of plugins/<name> is not the one its sources give, or nothing. Without sources nothing is asked."""
    if (wanted := mark(name, root)) is None:
        return ''
    if not (has := read(dll)):
        return f'{Path(dll).name} does not say from which sources it was built. Build plugins/{name} again.'
    if has != wanted:
        return f'{Path(dll).name} was built from other sources ({has[:12]}, now {wanted[:12]}). Build plugins/{name} again.'
    return ''


def states(root: Path = ROOT) -> list[tuple[str, str, str]]:
    """(plugin, DLL, problem) of every plugin with a DLL. A DLL that is not there is a problem too."""
    rows = []
    for path in sorted((root / 'plugins').glob('*/plugin.json')):
        info = _json(path)
        for name in info.get('files') or []:
            dll = root / (info.get('binaries') or f'plugins/{path.parent.name}/bin') / name
            rows.append((path.parent.name, name, problem(path.parent.name, dll, root) if dll.is_file() else f'{name} is not built.'))
    return rows


def main(arguments: list[str]) -> int:
    if arguments[:1] == ['--mark'] and len(arguments) == 2:
        value = mark(arguments[1])
        print(value or f'plugins/{arguments[1]} has no sources here')
        return 0 if value else 1
    if arguments[:1] == ['--dll'] and len(arguments) > 1:
        for name in arguments[1:]:
            print(read(Path(name)) or 'no mark', name)
        return 0
    if arguments == ['--old']:
        print(*dict.fromkeys(plugin for plugin, _, text in states() if text), sep='\n')
        return 0
    if arguments:
        print(__doc__)
        return 2
    rows = states()
    wrong = [row for row in rows if row[2]]
    for plugin, _, text in wrong:
        print(f'{plugin}: {text}')
    print(f'{len(rows) - len(wrong)} of {len(rows)} plugin DLLs fit their sources')
    return 1 if wrong else 0


if __name__ == '__main__':
    raise SystemExit(main(sys.argv[1:]))
