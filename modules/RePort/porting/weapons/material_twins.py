"""Materials that a script names and Season 3 lacks, although it has the same material under another name.

Both games come from one tree: where 2 materials of the source game draw the same and the target game has one of them, the
target's own version is what the other one looks like there. It is added under the name that the script asks for. Its textures,
shaders and depth passes stay those of the game.
"""

import json
from pathlib import Path
import re
import shutil

import port_materials
import universal_tf2port as tf2port

# Of a rope: how its curve is divided, and a hint for the smoothing over time. Neither is part of what the surface draws.
GEOMETRY = {'$catmullromspline', '$tsaaresponsive'}
ROUTE = re.compile(r'material/(.+)_([a-z]{4})\.rpak')
PASSES = re.compile(r'_(?:colpass|shadow|prepass|vsm|tightshadow)$')


def drawn(text):
    """What a source material draws, to compare it with another one."""
    parsed = port_materials.parse_vmt(text)
    values = {k: re.sub(r'[\\/]+', '/', v).casefold().strip() for k, v in parsed['values'].items() if k not in GEOMETRY}
    return json.dumps([parsed['shader'], values, parsed['proxies'], parsed['other_blocks']], sort_keys=True)


def base(route):
    """cable/zipline for material/cable/zipline_rgdu.rpak, which is how a script names it. None for its depth passes."""
    match = ROUTE.fullmatch((route or '').replace('\\', '/').casefold())
    return match[1] if match and not PASSES.search(match[1]) else None


def plain(name):
    return re.sub(r'\.vmt$', '', name.replace('\\', '/').casefold())


def find(wanted, files, rows):
    """{name: row of the target game that looks the same}. rows: its materials that are always loaded. files: those of the source game."""
    have = {}
    for row in rows:
        if name := base(row['name']):
            have.setdefault(name, row)
    source = {re.sub(r'^materials/|\.vmt$', '', n.casefold()): n for n in files.names if n.casefold().startswith('materials/') and n.casefold().endswith('.vmt')}
    lost = sorted({plain(n) for n in wanted} & source.keys() - have.keys())
    if not lost:
        return {}
    shared = sorted(have.keys() & source.keys())
    looks = {}
    for path in files.unpack([source[n] for n in (*lost, *shared)]).items():
        looks[re.sub(r'^materials/|\.vmt$', '', path[0].casefold())] = path[1]
    same = {}
    for name in shared:
        same.setdefault(look(looks[name]), have[name])
    return {name: same[key] for name in lost if (key := look(looks[name])) in same}


def look(path):
    try:
        return drawn(Path(path).read_text(encoding='utf-8', errors='replace'))
    except ValueError:  # a file that the source game cannot read either
        return str(path)


def make(tools, twins, work, name):
    """A package with a copy of each found material under the name that is asked for, or None. All else it uses stays in the game's own."""
    work, assets, entries = Path(work), Path(work, 'assets'), []
    for index, (wanted, row) in enumerate(sorted(twins.items())):
        route, taken = Path(row['name'].replace('\\', '/')), work / f'taken{index}'
        tools._json(['export', row['package'], '--guid', row['guid'], '--no-auto-dependencies', '--out', taken])
        new = Path('material', wanted + route.stem[-len('_rgdu'):])  # the family of its shaders stays the end of its name
        (assets / new).parent.mkdir(parents=True, exist_ok=True)
        body = json.loads((taken / route.with_suffix('.json')).read_text(encoding='utf-8-sig'))
        (assets / new.with_suffix('.json')).write_text(json.dumps({**body, 'name': wanted}) + '\n', encoding='utf-8', newline='\n')
        shutil.copyfile(taken / route.with_suffix('.uber'), assets / new.with_suffix('.uber'))
        entries.append({'_type': 'matl', '_path': new.with_suffix('.rpak').as_posix()})
    if not entries:
        return None
    manifest = port_materials._write_build(work, name, entries)
    made = tools.porter(['merge', manifest, '--output', work / 'pak', '--name', name, '--pack', '--link', '--allow-external'])
    if made.get('status') != 'complete':
        raise ValueError(f'The materials that scripts name could not be packed: {tf2port.porter_reason(made)}')
    return Path(made['rpak'])
