"""Does a bundled mod generate everything a finished copy of the same mod has?

    python tests/bundled_coverage.py census OUT.json FOLDER [FOLDER ...] [--stock GAME CLEAN_SCRIPTS]
    python tests/bundled_coverage.py compare REFERENCE.json GENERATED.json

census lists every asset of every type in the paks of the mod folders, every loose file and every function of
its scripts. compare names what only the reference has. A mod can also depend on a change made by hand in the scripts of the
game itself, outside its folder: --stock GAME CLEAN_SCRIPTS (a vscripts folder nobody changed) adds the functions of GAME that
the clean scripts do not have. Read only: nothing is written but OUT.json.
"""
import json
import re
import sys
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.path[:0] = [str(Path(__file__).resolve().parents[1] / 'app/scripts')]
import universal_tf2port as tf2port  # noqa: E402

LISTS = ('.rson', '.vdf')  # which files a mod has, not content of its own
COPIES = re.compile(r'\.(bak|before-[^/]*|source-link[^/]*)$')
FUNCTION = re.compile(r'^[ \t]*(?:(?!global\b|return\b|//)[\w<>, \t]+[ \t])?function[ \t]+(\w+)[ \t]*\(', re.M)
CONTENT_HASH = re.compile(r'_[0-9a-f]{8}(?=[/_.]|$)')


def functions(path):
    if path.suffix not in ('.gnut', '.nut'):
        return set()
    return set(FUNCTION.findall(path.read_text(encoding='utf-8', errors='replace').replace('\r', '')))


def stock_functions(game, clean):
    """{'script function': script} the game has and a clean copy of its scripts does not."""
    ours, clean = Path(game) / 'platform/scripts/vscripts', Path(clean)
    if not ours.is_dir() or not clean.is_dir():
        raise ValueError(f'No scripts in {ours if clean.is_dir() else clean}')
    known = {name for path in clean.rglob('*.*nut') for name in functions(path)}
    return {name: 'stock ' + path.relative_to(ours).as_posix() for path in sorted(ours.rglob('*.*nut')) for name in functions(path) - known}


def census(folders):
    tools, paks, files, unread = tf2port.Tools(), [], {}, []
    scripts = {}
    for folder in map(Path, folders):
        found = [p for p in tf2port.mod_paks(folder)]
        clients = {p.name.casefold() for p in found if p.parent.name == 'Win64'}
        paks += [p for p in found if p.parent.name == 'Win64' or p.name.casefold() not in clients]
        for path in folder.rglob('*'):
            name = path.relative_to(folder).as_posix()
            if path.is_file() and not name.startswith('paks/') and not name.endswith(LISTS) and not COPIES.search(name):
                files[name.removeprefix('overrides/').casefold()] = path.stat().st_size
                scripts |= dict.fromkeys(functions(path), name)

    def rows(pak):
        try:
            return tools.list([pak])
        except (RuntimeError, OSError) as error:
            unread.append(f'{pak}: {error}')
            return []
    with ThreadPoolExecutor(4) as pool:
        listed = list(pool.map(rows, paks))
    assets = {}
    for pak, found in zip(paks, listed):
        for row in found:
            if row.get('guid'):
                assets.setdefault(row['guid'], {'type': row['type'], 'name': row.get('name') or '', 'pak': pak.name})
    return {'assets': assets, 'files': files, 'functions': scripts, 'unread': unread}


def plain(asset):
    """Name without the content hash the porter adds and without folders, so 2 conversions of 1 source match."""
    return asset['type'], CONTENT_HASH.sub('', asset['name'].casefold()).rsplit('/', 1)[-1]


def compare(reference, generated):
    names = {plain(a) for a in generated['assets'].values()}
    missing = {g: a for g, a in reference['assets'].items() if g not in generated['assets'] and plain(a) not in names}
    total, lacking = (Counter(a['type'] for a in rows.values()) for rows in (reference['assets'], missing))
    made = Counter(a['type'] for a in generated['assets'].values())
    leaves = {f.rsplit('/', 1)[-1] for f in generated['files']}
    packed = {tf2port.guid_key(g) for g, a in generated['assets'].items() if a['type'] == 'wrap'}  # loose files inside a pak
    return {'types': {t: {'reference': total[t], 'generated': made[t], 'missing': lacking[t]} for t in sorted(total)},
            'missing_assets': sorted((a['type'], a['name'] or g, a['pak']) for g, a in missing.items()),
            'missing_files': sorted(f for f in reference['files'] if f not in generated['files'] and f.rsplit('/', 1)[-1] not in leaves
                                    and not packed & {tf2port.name_guid(f), tf2port.name_guid(f.replace('/', '\\'))}),
            'missing_functions': sorted((script, name) for name, script in reference.get('functions', {}).items()
                                        if name not in generated.get('functions', {})),
            'unread': reference['unread'] + generated['unread'] + [f'{side}: made before census listed functions, run census again'
                       for side, data in (('reference', reference), ('generated', generated)) if 'functions' not in data]}


def main(args):
    if len(args) >= 3 and args[0] == 'census':
        stock = args[args.index('--stock') + 1:] if '--stock' in args else []
        data = census(args[2:len(args) - len(stock) - bool(stock)])
        if stock:
            data['functions'] |= stock_functions(*stock)
        Path(args[1]).write_text(json.dumps(data), encoding='utf-8', newline='\n')
        print(json.dumps({'types': Counter(a['type'] for a in data['assets'].values()), 'files': len(data['files']), 'functions': len(data['functions']), 'unread': data['unread']}))
        return bool(data['unread'])
    if len(args) == 3 and args[0] == 'compare':
        result = compare(*(json.loads(Path(p).read_text(encoding='utf-8')) for p in args[1:]))
        print(json.dumps(result, indent=1))
        return bool(result['missing_assets'] or result['missing_files'] or result['missing_functions'] or result['unread'])
    print(__doc__)
    return 2


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
