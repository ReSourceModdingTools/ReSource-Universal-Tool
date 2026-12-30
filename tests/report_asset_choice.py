"""Choose the assets of the RePort GUI tests by their properties, from the files and indexes of this computer.

    python tests/report_asset_choice.py OUT.json [--loose FOLDER ...] [--index FILE.cache ...] [--listings FOLDER --game FOLDER ...]

--loose     a game unpacked to files: models, VMT materials and VTF textures are read from their headers.
--index     a source index of ReSearch (`index FOLDER --cache FILE`): every package with its assets and their versions.
--listings  the package listings RUT keeps (type, GUID, name and dependencies); only packages below a --game folder count.

For every kind the smallest and largest value of every property is chosen, and enough assets to hold every shader, texture
layout, proxy and shaderset at least once. Nothing is named here, so a new game file changes the choice by itself. Read only.
"""
import argparse
import collections
import json
import os
import re
import struct
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PATCH = re.compile(r'\(\d+\)$')
PAIR = re.compile(r'^\s*"?([$%\w?!<>=.]+)"?\s+"?([^"\r\n]*)"?', re.M)


def layout():
    fields = json.loads((ROOT / 'formats/profiles/formats/studio-mdl.json').read_text(encoding='utf-8'))['fields']
    return lambda name, version: fields[name].get(str(version), fields[name].get('*'))


FIELD = layout()


def model(path):
    """Counts of the studio header. LODs come from the VTX data, which v53 holds itself and older models keep beside them."""
    data = path.read_bytes()
    if data[:4] != b'IDST' or len(data) < 400:
        return {'damaged': 1}
    version, = struct.unpack_from('<i', data, 4)

    def count(at):
        return struct.unpack_from('<i', data, at)[0]
    parts = FIELD('numbodyparts', version)
    out = {
        'kind': f'mdl v{version}', 'bytes': len(data), 'bones': count(156 + FIELD('header_shift', version)),
        'animations': count(FIELD('localanim_pair', version)), 'sequences': count(FIELD('localseq_pair', version)),
        'materials': count(FIELD('numtextures', version)), 'skins': count(parts - 8), 'bodyparts': count(parts),
        'pose parameters': count(FIELD('localposeparam_pair', version)), 'ik chains': count(FIELD('ikchain_pair', version)),
    }
    first = parts + 4
    choices = [count(count(first) + 16 * i + 4) for i in range(out['bodyparts'])]
    out['choices of a bodygroup'] = max(choices, default=0)
    vtx = b''
    if version == 53:
        at = count(FIELD('vtx_offset', version))
        vtx, out['collision bytes'] = data[at:at + 24] if at else b'', count(FIELD('phy_size', version))
    else:
        beside = [path.with_name(path.stem + end) for end in ('.dx90.vtx', '.dx11.vtx', '.vtx')]
        vtx = next((p.read_bytes()[:24] for p in beside if p.is_file()), b'')
        phy = path.with_suffix('.phy')
        out['collision bytes'] = phy.stat().st_size if phy.is_file() else 0
    out['LODs'] = struct.unpack_from('<i', vtx, 20)[0] if len(vtx) == 24 else 0
    return out


def material(path):
    text = re.sub(r'//.*', '', path.read_text(encoding='utf-8-sig', errors='replace'))
    head = re.search(r'^\s*"?(\w+)"?\s*\{', text, re.M)
    keys = [key.casefold() for key, _ in PAIR.findall(text) if key[0] in '$%']
    block = re.search(r'"?proxies"?\s*\{(.*)', text, re.S | re.I)
    proxies = {p.casefold() for p in re.findall(r'^\s*"?([A-Za-z_]\w*)"?\s*\{', block.group(1), re.M)} if block else set()
    return {'kind': 'vmt ' + (head.group(1).casefold() if head else 'without shader'), 'parameters': len(set(keys)),
            '_holds': sorted({'key ' + k for k in keys} | {'proxy ' + p for p in proxies})}


def texture(path):
    head = path.open('rb').read(96)
    if head[:4] != b'VTF\0' or len(head) < 65:
        return {'damaged': 1}
    minor, = struct.unpack_from('<I', head, 8)
    width, height, flags, frames = struct.unpack_from('<HHIH', head, 16)
    depth = struct.unpack_from('<H', head, 63)[0] if minor >= 2 else 1
    form = 'cubemap' if flags & 0x4000 else 'volume' if depth > 1 else 'animated' if frames > 1 else 'picture'
    return {'kind': f'vtf 7.{minor} format {struct.unpack_from("<i", head, 52)[0]} {form}', 'pixels': width * height,
            'mips': head[56], 'sides': max(width, height) // max(1, min(width, height))}


READERS = {'.mdl': model, '.vmt': material, '.vtf': texture}


def read_loose(path):
    try:
        return path, READERS[path.suffix.lower()](path)
    except (OSError, struct.error, ValueError) as error:
        return path, {'damaged': 1, 'error': str(error)}


def cover(rows, holds):
    """The fewest rows, chosen greedily, that together hold every value."""
    left, chosen = set().union(*(holds(r) for r in rows)) if rows else set(), []
    while left:
        best = max(rows, key=lambda r: len(left & holds(r)))
        chosen.append((best, sorted(left & holds(best))))
        left -= holds(best)
    return chosen


def loose(folder):
    paths = sorted(p for p in Path(folder).rglob('*') if p.suffix.lower() in READERS and p.is_file())
    with ThreadPoolExecutor() as pool:
        rows = list(pool.map(read_loose, paths))
    kinds, picks = collections.defaultdict(list), collections.defaultdict(list)
    for path, info in rows:
        kinds[info.get('kind') or 'damaged ' + path.suffix.lower()].append((path, info))
    for kind, group in kinds.items():
        for name in {k for _, info in group for k in info if k not in ('kind', 'error', '_holds')}:
            having = [r for r in group if name in r[1]]
            for word, pick in (('least', min), ('most', max)):
                path, info = pick(having, key=lambda r: r[1][name])
                picks[str(path.relative_to(folder)).replace('\\', '/')].append(f'{kind}: {word} {name} ({info[name]})')
    for (path, _), added in cover([r for r in rows if r[1].get('_holds')], lambda r: set(r[1]['_holds'])):
        picks[str(path.relative_to(folder)).replace('\\', '/')].append('cover: ' + ', '.join(added))
    return {'files': {k: len(v) for k, v in sorted(kinds.items())}, 'choice': dict(sorted(picks.items()))}


def read_index(path):
    """(package, kind, bytes, [(guid, name, type, version)]) of a source index."""
    data, at = Path(path).read_bytes(), 16
    if data[:8] != b'RSRLOC1\0':
        raise ValueError(f'{path} is not a source index')

    def number(form):
        nonlocal at
        value, = struct.unpack_from(form, data, at)
        at += struct.calcsize(form)
        return value

    def text():
        nonlocal at
        size = number('<I')
        at += size
        return data[at - size:at].decode('utf-8')
    packages = number('<Q')
    at += 72  # Size and digest of what follows.
    for _ in range(packages):
        package, kind, size = text(), text(), number('<Q')
        at += 8  # Time of the package file.
        yield package, kind, size, [(number('<Q'), text(), text(), number('<I')) for _ in range(number('<I'))]


def index(path):
    kinds, holders, names, packages = collections.Counter(), collections.defaultdict(list), collections.defaultdict(set), []
    for package, kind, size, assets in read_index(path):
        packages.append((size, len(assets), package, kind))
        for guid, name, sort, version in assets:
            sort = f'{sort} v{version}' if kind == 'rpak' else 'archive ' + Path(name).suffix.lower()
            kinds[sort] += 1
            holders[sort, guid if kind == 'rpak' else name].append(package)
            names[sort, name].add(guid)
    out = {'assets': dict(kinds.most_common()), 'choice': collections.defaultdict(list)}
    for sort in kinds:
        own = [(len(set(where)), asset, where) for (s, asset), where in holders.items() if s == sort]
        for word, pick in (('fewest', min), ('most', max)):
            count, asset, where = pick(own, key=lambda r: (r[0], str(r[1])))
            out['choice'][sort].append({'why': f'in the {word} packages ({count})', 'asset': f'0x{asset:016x}' if isinstance(asset, int) else asset, 'package': where[0]})
        clash = [name for (s, name), guids in names.items() if s == sort and not sort.startswith('archive') and len(guids) > 1]
        if clash:
            out['choice'][sort].append({'why': f'1 name, several GUIDs ({len(clash)} such names)', 'asset': min(clash)})
    families = collections.defaultdict(list)
    for size, count, package, kind in packages:
        if kind == 'rpak':
            families[str(Path(package).with_name(PATCH.sub('', Path(package).stem)))].append(package)
    chain = max(families.items(), key=lambda r: len(r[1]))
    filled = [p for p in packages if p[1]]
    out['packages'] = {'read': len(packages), 'smallest': min(filled)[:3], 'largest': max(filled)[:3], 'most assets': max(filled, key=lambda p: p[1])[:3],
                       'longest patch chain': [chain[0], len(chain[1])], 'patched families': sum(len(v) > 1 for v in families.values())}
    return out


def listings(folder, games):
    games, rows, known = [os.path.normcase(os.path.abspath(g)) + os.sep for g in games], {}, set()

    def read(file):
        data = json.loads(file.read_bytes())
        package = os.path.normcase(data['identity'][1])
        return package, data['rows'] if any(package.startswith(g) for g in games) and os.path.isfile(package) else None
    with ThreadPoolExecutor() as pool:
        for package, assets in pool.map(read, sorted(Path(folder).glob('*.json'))):
            for sort, guid, name, needs in assets or ():
                known.add(guid)
                rows.setdefault((sort, guid), (sort, guid, name, tuple(needs), package))
    kinds, out = collections.defaultdict(list), {}
    for row in rows.values():
        kinds[row[0]].append(row)
    sets = {guid for sort, guid in rows if sort == 'shds'}
    for sort, group in sorted(kinds.items()):
        picks = [('fewest dependencies', min(group, key=lambda r: len(r[3]))), ('most dependencies', max(group, key=lambda r: len(r[3])))]
        lacking = [r for r in group if set(r[3]) - known]
        if lacking:
            picks.append((f'a dependency in no package ({len(lacking)} such assets)', max(lacking, key=lambda r: len(set(r[3]) - known))))
        if sort == 'matl':
            families = collections.defaultdict(list)
            for row in group:
                families[re.sub(r'\.\w+$', '', row[2]).rsplit('_', 1)[-1]].append(row)
            usual = {k: v for k, v in families.items() if re.fullmatch(r'(rgd|skn|wld|ptc)\w', k)}
            for name, members in sorted(usual.items()):
                picks += [(f'{name}, fewest dependencies of {len(members)}', min(members, key=lambda r: len(r[3]))), (f'{name}, most', max(members, key=lambda r: len(r[3])))]
            used = collections.defaultdict(list)
            for row in group:
                for need in sets & set(row[3]):
                    used[need].append(row)
            out['shadersets in use'] = len(used)
            order = sorted(used, key=lambda s: -len(used[s]))
            out['1 material per shaderset'] = [[s, len(used[s]), used[s][0][1], used[s][0][2]] for s in order]
        out[sort] = {'count': len(group), 'choice': [{'why': why, 'guid': r[1], 'name': r[2], 'dependencies': len(r[3]), 'package': r[4]} for why, r in picks]}
    return out


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('out')
    parser.add_argument('--loose', action='append', default=[])
    parser.add_argument('--index', action='append', default=[])
    parser.add_argument('--listings')
    parser.add_argument('--game', action='append', default=[])
    args = parser.parse_args()
    result = {'loose': {f: loose(f) for f in args.loose}, 'index': {f: index(f) for f in args.index},
              'listings': {g: listings(args.listings, [g]) for g in args.game} if args.listings else {}}
    Path(args.out).write_text(json.dumps(result, indent=1), encoding='utf-8', newline='\n')
    print(f'Wrote {args.out}')


if __name__ == '__main__':
    main()
