"""Choose stock assets that differ as much as possible, for each type and version, from the installed asset index.

usage: repackage_asset_choice.py INDEX GAME_FOLDER [LISTINGS_FOLDER] [--type T]
INDEX is the resource-assets.cache of `resource_universal index`; LISTINGS_FOLDER holds the kept package listings,
which add the dependencies. Only the packages below GAME_FOLDER are used and nothing is written."""
import collections
import json
import os
import struct
import sys
from pathlib import Path


def read_index(path):
    data = Path(path).read_bytes()
    if data[:8] not in (b'RSRLOC1\0', b'RSELOC1\0'):
        raise ValueError(f'{path} is not an asset index')
    count, at = struct.unpack_from('<Q', data, 16)[0], 96

    def text():
        nonlocal at
        size = struct.unpack_from('<I', data, at)[0]
        at += 4 + size
        return data[at - size:at].decode('utf-8', 'replace')

    for _ in range(count):
        package, form = text(), text()
        size, _, assets = struct.unpack_from('<QqI', data, at)
        at += 20
        rows = []
        for _ in range(assets):
            guid = struct.unpack_from('<Q', data, at)[0]
            at += 8
            name, kind = text(), text()
            rows.append((guid, name, kind, struct.unpack_from('<I', data, at)[0]))
            at += 4
        yield package, form, size, rows


def key(path):
    return os.path.normcase(str(path))


def dependencies(folder, wanted):
    """GUIDs each asset names, by package. A listing of a package not in `wanted` is skipped."""
    found = {}
    for file in Path(folder).glob('*.json') if folder else ():
        try:
            kept = json.loads(file.read_bytes())
            package = key(kept['identity'][1])
        except (ValueError, KeyError, IndexError, OSError):
            continue
        if package in wanted:
            found[package] = {int(str(r[1]), 0): len(r[3] or ()) for r in kept['rows'] if r[1] is not None}
    return found


def choose(index, game, listings=None, only=None):
    root = key(Path(game).resolve()) + os.sep
    packages = {key(p): (p, form, size, rows) for p, form, size, rows in read_index(index) if key(p).startswith(root)}
    uses = dependencies(listings, {p for p, v in packages.items() if v[1] == 'rpak'})
    groups, homes = collections.defaultdict(dict), collections.Counter()
    for p, (path, form, size, rows) in packages.items():
        for guid, name, kind, version in rows:
            if form == 'vpk':
                kind, version = 'vpk ' + (os.path.splitext(name)[1].lower() or '(none)'), 0
            if only and kind.strip() != only:
                continue
            homes[kind, version, guid] += 1
            groups[kind, version].setdefault((guid, name), (path, size, uses.get(p, {}).get(guid)))
    result = {}
    for (kind, version), rows in sorted(groups.items()):
        order = sorted(rows.items(), key=lambda r: (r[0][1], r[0][0]))
        known = [r for r in order if r[1][2] is not None]
        picks = {'smallest package': min(order, key=lambda r: r[1][1]), 'largest package': max(order, key=lambda r: r[1][1]),
                 'in most packages': max(order, key=lambda r: homes[kind, version, r[0][0]]),
                 'longest name': max(order, key=lambda r: len(r[0][1]))}
        if known:
            picks['fewest dependencies'] = min(known, key=lambda r: r[1][2])
            picks['most dependencies'] = max(known, key=lambda r: r[1][2])
        result[kind, version] = len(order), len(known), {
            why: (r[0][1], f'0x{r[0][0]:016x}', os.path.relpath(r[1][0], game), r[1][2]) for why, r in picks.items()}
    return len(packages), len(uses), result


if __name__ == '__main__':
    args = sys.argv[1:]
    only = None
    if '--type' in args:
        i = args.index('--type')
        only = args[i + 1]
        del args[i:i + 2]
    if not 2 <= len(args) <= 3:
        sys.exit(__doc__)
    packages, listed, result = choose(*args[:2], args[2] if len(args) == 3 else None, only)
    print(f'{packages} packages, {listed} with dependencies known')
    for (kind, version), (count, known, picks) in result.items():
        print(f'{kind} v{version}: {count} assets, {known} with dependencies known')
        for why, (name, guid, package, uses) in picks.items():
            print(f'  {why}: {name} {guid} in {package}' + ('' if uses is None else f', {uses} dependencies'))
