"""One patch list for the mods that bring patches of packages.

The game reads the newest patch number of every package from 1 asset (Ptch). A mod with a patch file brings its own copy
of that list. All copies have the same GUID, so they share 1 place in memory: the one that was made last is used and the
entries of the others are ignored. The generated mod holds the entries of all of them and is made after them.
An entry counts only when its patch file is there, so nothing is left of a mod that is taken out.
"""

from pathlib import Path
import json
import mmap
import struct
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402
import rut_scratch  # noqa: E402
import universal_mod_packs as packs  # noqa: E402

for _folder in ('modules/ReInterface/rui', 'modules/RePackage/packing'):
    if str(rut_paths.ROOT / _folder) not in sys.path:
        sys.path.append(str(rut_paths.ROOT / _folder))

TYPE = 'Ptch'
CREATED = 8  # file time in the package header


def read(path):
    """{guid, created, version, entries: {package: patch}} of a package with a patch list, else None."""
    from rui_unpack import RpakView

    with path.open('rb') as stream:
        head = stream.read(128)
        if len(head) < 128 or head[:4] != b'RPak' or struct.unpack_from('<H', head, 6)[0] & 0x8300:
            return None  # compressed: a list on its own never is
        if head[4] == 7 and struct.unpack_from('<H', head, 62)[0] or head[4] == 8 and struct.unpack_from('<H', head, 80)[0]:
            return None  # a patch file
        with mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ) as data:
            pak = RpakView(data)
            for guid, asset in pak.assets.items():
                if asset['type'] != TYPE:
                    continue
                at = pak.asset_header(asset)
                count = pak.read('I', at + 4)[0]
                names = pak.resolve(at + 8, count * 8)[0] if count else 0
                numbers = pak.resolve(at + 16, count)[0] if count else 0
                entries = {pak.string(names + i * 8).lower(): pak.data[numbers + i] for i in range(count)}
                return {'guid': guid, 'created': struct.unpack_from('<Q', head, CREATED)[0], 'version': head[4], 'entries': entries}
            pak = None
    return None


def file_of(package, number):
    """The file with this patch of a package."""
    stem, dot, suffix = package.rpartition('.')
    return f'{stem}({number:02}){dot}{suffix}' if number else package


def combined(stock, lists, there):
    """The entries for all lists: the highest number that somebody gives and whose file is there."""
    out = {}
    for package in {*stock, *(name for row in lists for name in row)}:
        numbers = {row[package] for row in (stock, *lists) if package in row}
        found = [n for n in numbers if n and file_of(package, n) in there]
        if found:
            out[package] = max(found)
        elif package in stock:
            out[package] = stock[package]
    return out


def used(lists):
    """The list the game uses: the one that was made last."""
    return max(lists, key=lambda row: row['created'], default=None)


def plan(game, mods, rules):
    """What has to change for these mods.

    mods: [{root, platforms: {platform: [names in the preload list]}}], the enabled mods without the generated one.
    rules: profile "patch_lists". Returns {merged: {package: patch}, writes: {route: bytes | None}, build: [...]}.
    """
    game, root = Path(game), f"{rules['mods_dir']}/{rules['folder']}"
    wanted, build, merged = {}, [], {}
    for platform in sorted({p for mod in mods for p in mod['platforms']}):
        folder = f"{rules['paks_dir']}/{platform}"
        stock_file = game / folder / rules['stock']
        stock = read(stock_file) if stock_file.is_file() else None
        if not stock:
            continue
        lists = []
        for mod in mods:
            for name in mod['platforms'].get(platform, ()):
                path = packs.real(game, mod['root']) / folder / name
                if path.is_file() and (row := read(path)) and row['guid'] == stock['guid']:
                    lists.append(row)
        there = {p.name.lower() for place in (game / folder, *(packs.real(game, mod['root']) / folder for mod in mods)) if place.is_dir()
                 for p in place.iterdir()}
        entries = combined(stock['entries'], [row['entries'] for row in lists], there)
        if not lists or used([stock, *lists])['entries'] == entries:
            continue
        merged.update({k: v for k, v in entries.items() if stock['entries'].get(k) != v})
        own = packs.real(game, root) / folder / rules['package']
        old = read(own) if own.is_file() else None
        if not old or old['entries'] != entries or used([old, stock, *lists]) is not old:
            build.append({'route': f"{root}/{folder}/{rules['package']}", 'guid': stock['guid'], 'version': stock['version'],
                          'entries': entries, 'after': used([stock, *lists])['created']})
        wanted[f"{root}/{folder}/{rules['package']}"] = own.read_bytes() if old else b''
        wanted[f"{root}/{folder}/{rules['preload_list']}"] = f'{rules["preload_key"]}:\n[\n\t"{rules["package"]}"\n]\n'.encode()
    if merged:
        body = ''.join(f'\t"{key}"\t\t"{value}"\n' for key, value in rules['mod'].items())
        wanted[f"{root}/{rules['settings_file']}"] = f'"Mod"\n{{\n{body}}}\n'.encode()
    building = {row['route'] for row in build}
    wanted.update({r: None for p in packs.real(game, root).rglob('*') if p.is_file() and (r := f'{root}/{p.relative_to(packs.real(game, root)).as_posix()}') not in wanted})
    writes = {r: d for r, d in wanted.items() if r not in building and (d is None or not packs.real(game, r).is_file() or packs.real(game, r).read_bytes() != d)}
    return {'merged': merged, 'writes': writes, 'build': build}


def package(row, packer=None):
    """The bytes of a package with this list, made later than all the lists it replaces."""
    from manifest_core import resolve_repackage

    exe = packer or resolve_repackage({})
    with rut_scratch.TemporaryDirectory(prefix='patch-list-', dir=rut_paths.WORKSPACE) as folder:
        name = Path(row['route']).stem
        entries = [{'name': key, 'version': number} for key, number in sorted(row['entries'].items())]
        asset = {'_type': TYPE, '_path': 'patches.rpak', '$guid': f"0x{row['guid']:016X}", 'entries': entries}
        manifest = Path(folder) / 'list.json'
        manifest.write_text(json.dumps({'version': row['version'], 'name': name, 'assetsDir': '.', 'outputDir': '.', 'files': [asset]}), encoding='utf-8')
        done = subprocess.run([str(exe), str(manifest)], capture_output=True, text=True, errors='replace', creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
        made = Path(folder) / f'{name}.rpak'
        if done.returncode or not made.is_file():
            raise ValueError(f'The patch list of the mods could not be made: {(done.stderr or done.stdout).strip()}')
        if (read(made) or {}).get('entries') != row['entries']:
            raise ValueError('The patch list of the mods does not give its entries back')
        data = bytearray(made.read_bytes())
        if struct.unpack_from('<Q', data, CREATED)[0] <= row['after']:  # a mod from a computer whose clock is ahead
            struct.pack_into('<Q', data, CREATED, row['after'] + 1)
        return bytes(data)


def write(txn, value):
    """Write the changes of a plan in an open transaction."""
    for route, data in value['writes'].items():
        txn.change(route, data)
    for row in value['build']:
        txn.change(row['route'], package(row))
