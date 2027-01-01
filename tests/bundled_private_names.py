"""Do the names a finished bundled mod gives its files belong to it alone, and is there something behind every name it says?

    python tests/bundled_private_names.py shared MADE GAME     names it has in common with the installed mods and the game
    python tests/bundled_private_names.py named MADE GAME      what its settings and scripts name, and is nowhere
    python tests/bundled_private_names.py same MADE MADE       2 runs, best with 2 RUT_WORKSPACE folders: the same names and files

MADE: the output folder of a mod, with mods/<name> in it. The same name for the same content is no conflict: what the game
loads is the same. Exits with 1 when something was found. Read only.
"""
import hashlib
import json
import re
import sys
from collections import Counter, defaultdict
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.path[:0] = [str(Path(__file__).resolve().parents[1] / folder) for folder in ('app/scripts', 'modules/RePort/porting', 'foundation/scripts')]
import rut_paths  # noqa: E402

rut_paths.bootstrap()
import port_sounds  # noqa: E402
import rut_scratch  # noqa: E402
import universal_tf2port as tf2port  # noqa: E402
from universal_map_audio_names import miles_inventory  # noqa: E402
from weapon_config import parse_weapon_config  # noqa: E402

CLIENT, SERVER = 'Win64', 'Win64_server'
QUOTED = re.compile(r'"([^"\n]*)"')
ASSET = re.compile(r'\$"([^"\n]+)"')
COMMENT = re.compile(r'//[^\n]*|/\*.*?\*/', re.S)
# What a setting names, by the words in its key. Keys with these words that hold a number or a point of a model are not names.
NAMED_MODEL, NAMED_SOUND = re.compile(r'\.rmdl$', re.I), re.compile('sound')
NAMED_EFFECT, NOT_EFFECT = re.compile('effect|fx'), re.compile('table|attach|delay|interval|scale|rate|style|type')


def read(path):
    return path.read_bytes().decode('utf-8', 'replace').replace('\r', '')


def paks(folder, side=CLIENT):
    return sorted(p for p in Path(folder).rglob('*.rpak') if p.parent.name == side)


def assets(tools, files):
    """{GUID: [asset]} of packages, and {package: why it cannot be read}."""
    lists, failed = tf2port.readable_lists(tools, files)
    found = defaultdict(list)
    for package, rows in lists.items():
        for row in rows:
            found[row['guid']].append({**row, 'package': str(package)})
    return found, failed


def digests(tools, rows, folder):
    """{(package, name): digest} of assets as ReSearch gives them out, 1 run for each package."""
    by_package, out = defaultdict(set), {}
    for row in rows:
        by_package[row['package']].add(row['name'])
    for number, (package, names) in enumerate(sorted(by_package.items())):
        names = sorted(names)
        for name in names:  # apart, so an asset that cannot be read does not hide the others
            try:
                (path,) = tools.extract_all(package, [name], Path(folder) / f'{number}')
                out[package, name] = hashlib.sha256(path.read_bytes()).hexdigest()
            except (RuntimeError, OSError) as error:
                out[package, name] = f'not read: {str(error)[:120]}'
    return out


def owners(game, own):
    """{who: packages} of the game and each installed mod but the one that is compared."""
    found = {'Season 3': sorted((Path(game) / 'paks' / CLIENT).glob('*.rpak'))}
    for folder in sorted((Path(game) / 'mods').iterdir()):
        if folder.is_dir() and folder.name.casefold() not in own and (files := paks(folder)):
            found[folder.name] = files
    return found


def shared(made, game):
    """Names and GUIDs that others have too. Faults: those with another content, and every weapon class."""
    tools, faults, facts = tf2port.Tools(), [], {}
    mods = [p for p in (Path(made) / 'mods').iterdir() if p.is_dir()]
    mine, failed = assets(tools, paks(made))
    faults += [f'{package} cannot be read: {why}' for package, why in failed.items()]
    for guid, rows in mine.items():
        if len({row['name'] for row in rows}) > 1:
            faults.append(f'{guid} has 2 names in the mod: {sorted({row["name"] for row in rows})}')
    classes = {p.name.casefold() for p in (Path(made) / 'mods').glob('*/scripts/weapons/*.txt') if re.search(r'\bWeaponData\b', read(p))}
    with rut_scratch.TemporaryDirectory() as folder:
        for number, (who, files) in enumerate(owners(game, {p.name.casefold() for p in mods}).items()):
            theirs, unread = assets(tools, files)
            common = sorted(mine.keys() & theirs.keys())
            pairs = [(mine[guid][0], theirs[guid][-1]) for guid in common]
            with ThreadPoolExecutor() as pool:
                ours, other = pool.map(lambda side: digests(tools, [p[side] for p in pairs], Path(folder) / f'{number}-{side}'), (0, 1))
            differ = [(a, b) for a, b in pairs if ours[a['package'], a['name']] != other[b['package'], b['name']]]
            facts[who] = {'assets': len(theirs), 'shared': len(common), 'other content': dict(Counter(a['type'] for a, _ in differ)),
                          'packages not read': len(unread)}
            faults += [f'{who} has another {a["type"]} {a["name"]} ({b["name"]})' for a, b in differ]
    for path in [*(Path(game) / 'mods').glob('*/scripts/weapons/*.txt'), *(Path(game) / 'platform/scripts/weapons').glob('*.txt')]:
        if path.name.casefold() in classes and path.parents[2] not in {Path(game) / 'mods' / p.name for p in mods}:
            faults.append(f'{path} has the same weapon class')
    return faults, {'assets': len(mine), 'weapon classes': len(classes), 'compared with': facts}


def settings(nodes):
    for node in nodes:
        if node.value is not None:
            yield node.key.value.casefold(), node.value.value.strip()
        if node.children:
            yield from settings(node.children)


def named(made, game):
    """What the weapon files and scripts of a mod name and neither the mod nor the game has."""
    tools, faults = tf2port.Tools(), []
    lists, _ = assets(tools, paks(made) + sorted((Path(game) / 'paks' / CLIENT).glob('*.rpak')))
    there = {row['name'].casefold().removesuffix('.rpak') for rows in lists.values() for row in rows if row['name']}
    there |= {name.removeprefix('effect/') for name in there}
    ship = Path(game) / 'audio/ship'
    stock = [p for p in port_sounds.loaded_banks(ship) if p.stem.casefold() in {n.casefold() for n in port_sounds.own_banks(ship)}]
    events = {port_sounds.event_key(e) for _, e in miles_inventory(rut_paths.HOST, [*stock, *Path(made).glob('audio/ship/*.mbnk')])}
    counts = Counter()

    def check(kind, name, file, known):
        counts[kind] += 1
        if not known:
            faults.append(f'{file} names the {kind} {name}, which is nowhere')

    def asset(kind, name, file):
        check(kind, name, file, name.replace('\\', '/').casefold().removesuffix('.vpcf') in there)

    for mod in sorted((Path(made) / 'mods').iterdir()):
        for path in sorted((mod / 'scripts/weapons').glob('*.txt')):
            if not re.search(r'\bWeaponData\b', read(path)):
                continue
            for key, value in settings(parse_weapon_config(read(path)).weapon.children):
                if not value or re.fullmatch(r'[-+.\d\s]+', value):
                    continue
                if NAMED_MODEL.search(value):
                    asset('model', value, path.name)
                elif NAMED_SOUND.search(key):
                    check('sound', value, path.name, port_sounds.event_key(value) in events)
                elif NAMED_EFFECT.search(key) and not NOT_EFFECT.search(key):
                    asset('effect', value, path.name)
        for path in sorted((mod / 'scripts/vscripts').rglob('*nut')):
            text = COMMENT.sub('', read(path))
            for name in ASSET.findall(text):
                asset('model' if name.casefold().endswith('.rmdl') else 'asset', name, path.name)
            for name in re.findall(r'Emit\w*Sound\w*\([^"\n]*"([^"\n]+)"', text):
                check('sound', name, path.name, port_sounds.event_key(name) in events)
    return faults, dict(counts)


def same(first, second):
    """Two runs of the same mod: every asset has the same name and GUID, every other file the same content."""
    tools, sides = tf2port.Tools(), []
    for made in (first, second):
        found, failed = assets(tools, paks(made) + paks(made, SERVER))
        rows = {(Path(r['package']).relative_to(Path(made).resolve()).as_posix(), r['type'], r['guid'], r['name']) for many in found.values() for r in many}
        files = {p.relative_to(made).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest() for p in Path(made).rglob('*')
                 if p.is_file() and p.suffix in ('.txt', '.gnut', '.nut', '.rson', '.vdf', '.mbnk')}
        sides.append((rows, files, [f'{package} cannot be read: {why}' for package, why in failed.items()]))
    (rows, files, bad), (others, more, worse) = sides
    faults = [*bad, *worse, *(f'Only 1 run has {row}' for row in sorted(rows ^ others, key=str))]
    faults += [f'{name} differs' for name in sorted(files.keys() | more.keys()) if files.get(name) != more.get(name)]
    return faults, {'assets': len(rows), 'files': len(files)}


if __name__ == '__main__':
    if len(sys.argv) != 4 or sys.argv[1] not in ('shared', 'named', 'same'):
        sys.exit(__doc__)
    faults, facts = {'shared': shared, 'named': named, 'same': same}[sys.argv[1]](*(Path(p).resolve() for p in sys.argv[2:]))
    print(json.dumps(facts, indent=1))
    print(*faults[:400], f'{len(faults)} faults', sep='\n')
    sys.exit(bool(faults))
