"""Which image names the atlases of a set of packages hold.

The game keeps 1 owner for each image name. When 2 loaded atlases have the same name, the first one to unload removes it
and the second one searches for it forever: the game hangs when it closes.
"""

from pathlib import Path

import package_listings
from rui_unpack import open_native_package


def atlases(package, decoder=None):
    """[{package, guid, names: {hash: name or None}}] of 1 package. Packages of the game often leave the names out."""
    found = []
    with open_native_package(Path(package), decoder) as (pak, _):
        for guid, asset in pak.assets.items():
            if asset['type'] != 'uimg':
                continue
            header = pak.asset_header(asset)
            (count,), names = pak.read('H', header + 0x0C), {}
            strings = pak.resolve(header + 0x30) if any(pak.read('2I', header + 0x30)) else None
            at = pak.resolve(header + 0x28, count * 8)[0] if count else 0
            for i in range(count):
                name, offset = pak.read('I', at + i * 8)[0], pak.read('H', at + i * 8 + 6)[0]
                text = None
                if strings:
                    start = strings[0] + offset
                    stop = pak.data.find(b'\0', start, strings[1])
                    text = pak.data[start:stop].decode('utf-8', 'replace') if stop >= start else None
                names[name] = text or None
            found.append(dict(package=str(package), guid=guid, names=names))
    return found


def target_images(targets, decoder, report=print):
    """The hashes of the image names that the target game has. Patch files that it never opens are left out. A package that
    cannot be read is reported and the others count: an image that only it has is then made once more."""
    lists, there = {}, set()
    for package in map(Path, targets):
        if package_listings.never_opened(package, lists):
            report(f'{package.name}: not read, the game never opens this patch file')
            continue
        try:
            there.update(image for atlas in atlases(package, decoder) for image in atlas['names'])
        except (ValueError, OSError) as error:
            report(f'Warning: the images of {package.name} were not compared: {error}')
    return there


def shared(found):
    """names: images in atlases with different asset names. replaced: atlases with the same asset name, of which 1 shows."""
    owners, same = {}, {}
    for atlas in found:
        same.setdefault(atlas['guid'], []).append(atlas['package'])
        for name, text in atlas['names'].items():
            row = owners.setdefault(name, dict(text=None, guids=set(), paks=[]))
            row['text'] = row['text'] or text
            row['guids'].add(atlas['guid'])
            row['paks'].append(atlas['package'])
    return dict(
        names=[dict(hash=f'0x{name:08x}', name=r['text'], paks=r['paks']) for name, r in sorted(owners.items()) if len(r['guids']) > 1],
        replaced=[dict(atlas=f'0x{guid:016x}', paks=paks) for guid, paks in sorted(same.items()) if len(paks) > 1],
    )


def check(packages, decoder=None):
    """Refuse packages that load together and share an image name or an atlas."""
    found = shared([atlas for package in packages for atlas in atlases(package, decoder)])

    def files(row):
        return ' and '.join(Path(p).name for p in row['paks'])

    if rows := found['names']:
        raise ValueError(
            f'The game would hang when it closes: {len(rows)} images are in more than 1 atlas. '
            f'First: {rows[0]["name"] or rows[0]["hash"]} in {files(rows[0])}. Leave out the older package or convert the images again.'
        )
    if rows := found['replaced']:
        raise ValueError(f'{files(rows[0])} hold the same atlas, so only the images of the last one would show. Leave out the older package.')
