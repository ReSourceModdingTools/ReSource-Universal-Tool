"""Settings assets (STGS) of the game: read them whole, and write changed or new ones as a small pak.

A changed asset keeps its name and GUID. When 2 loaded paks hold the same GUID the engine uses the pak with the newer
creation time, so the pak is written newer than the packages it changes and no stock package is touched.
"""

import csv
import json
import mmap
from pathlib import Path
import shutil
import struct
import subprocess

import package_listings
import rut_paths
import universal_tf2port as tf2port

PACKER = rut_paths.ROOT / 'modules/RePackage/repackage/bin/RePackage.exe'
PLAYER_LAYOUT = 'settings_layout/settings_player_layout.rpak'
KINDS = {
    'bool': 'bool', 'int32': 'int', 'float': 'float', 'float2': 'float2', 'float3': 'float3', 'string': 'string',
    'asset_path': 'asset', 'string7': 'asset_noprecache', 'fixed_array': 'array', 'dynamic_array': 'array_dynamic',
}
MOD_TYPES = ('int_add', 'int_multiply', 'float_add', 'float_multiply', 'bool', 'number', 'string')


def repackage(*args):
    done = subprocess.run([str(PACKER), *map(str, args)], capture_output=True, text=True, errors='replace')
    if done.returncode:
        raise RuntimeError('RePackage: ' + (done.stderr or done.stdout).strip()[-600:])


class Fields(list):
    """Ordered (name, value) pairs. Some layouts have 2 fields of the same name."""


def encode(value):
    if isinstance(value, Fields):
        return '{' + ','.join(json.dumps(k) + ':' + encode(v) for k, v in value) + '}'
    if isinstance(value, dict):
        return encode(Fields(value.items()))
    if isinstance(value, list):
        return '[' + ','.join(map(encode, value)) + ']'
    return json.dumps(value, ensure_ascii=False, allow_nan=False)


def write_json(path, value):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes((encode(value) + '\n').encode())


def export(tools, package, matches, folder):
    """{asset name: document} of the settings and layouts whose name holds one of the matches. package: 1, or a list of them."""
    folder = Path(folder)
    if not folder.exists():
        done = tf2port.export_data(tools, package, [a for m in matches for a in ('--match', m)], folder)
        if not done.get('passed'):
            name = ', '.join(Path(p).name for p in (package if isinstance(package, list) else [package]))
            raise ValueError(done.get('error') or f'{done.get("blocked", 0)} settings of {name} could not be exported')
    files = [json.loads(p.read_text(encoding='utf-8')) for p in sorted(folder.rglob('*.structured.json'))]
    return {d['name']: d for d in files if d.get('asset_type') in ('stgs', 'stlt')}


def value_of(document, name, default=None):
    return next((f['value'] for f in document['data']['fields'] if f['name'] == name), default)


def settings_object(fields, changes):
    """The settings of an exported asset as RePackage reads them, with changed values by field name."""
    out = Fields()
    for field in fields:
        value = field['value']
        if field['type'].endswith('_array'):
            value = [settings_object(row, {}) for row in value]
        out.append((field['name'], changes.get(field['name'], value)))
    return out


def write_layout(root, route, layout):
    """The layout as RePackage's sources: field list and nested layouts.

    The packer places the fields one after the other, so they are written in the order of their places. The list of a game can have another order.
    """
    children = []
    rows = []
    for field in sorted(layout['fields'], key=lambda f: f['offset']):
        at = 0
        if 'layout' in field:
            at = len(children)
            children.append(f'{route[:-5]}_array_{at}.rpak')
            write_layout(root, children[at], field['layout'])
        rows.append((field['name'], KINDS[field['type']], at, ''))
    about = {'extraDataSizeIndex': layout['extra_index']}
    if layout['array_count'] not in (-1, 0xFFFFFFFF):
        about['elementCount'] = layout['array_count']
    if children:
        about['subLayouts'] = children
    write_json((root / route).with_suffix('.json'), about)
    with (root / route).with_suffix('.csv').open('w', encoding='utf-8', newline='') as out:
        csv.writer(out, lineterminator='\n').writerows([('fieldName', 'dataType', 'layoutIndex', 'helpText'), *rows])


def field_types(layout, base=0):
    """{byte offset: type} of the fields a modifier can name."""
    out = {}
    for field in layout['fields']:
        at = base + field['offset']
        if field['type'] == 'fixed_array':
            for i in range(field['layout']['array_count']):
                out.update(field_types(field['layout'], at + i * field['layout']['stride']))
        elif field['type'] != 'dynamic_array':
            out[at] = field['type']
    return out


class RawPackage:
    """Where the header of every asset of 1 type is in a package; a compressed one is unpacked in the work folder."""

    def __init__(self, package, work, kind):
        package = Path(package)
        with package.open('rb') as file:
            head = file.read(128)
        if head[:6] != b'RPak\x08\x00':
            raise ValueError(f'{package.name} is not a Season 3 package')
        if struct.unpack_from('<Q', head, 24)[0] != struct.unpack_from('<Q', head, 48)[0]:
            flat = Path(work) / 'flat' / package.name
            flat.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(package, flat)
            repackage('-decompress', flat)
            package = flat
        self.file = package.open('rb')
        self.data = mmap.mmap(self.file.fileno(), 0, access=mmap.ACCESS_READ)
        names, streams, segments, pages, _ = self._at('<5H', 72)
        pointers, assets, refs, dependencies, externals, extern_bytes = self._at('<6I', 84)
        page_table = 128 + names + streams + segments * 16
        asset_table = page_table + pages * 12 + pointers * 8
        start = asset_table + assets * 80 + refs * 8 + dependencies * 4 + externals * 4 + extern_bytes
        self.pages = []
        for i in range(pages):
            self.pages.append(start)
            start += self._at('<I', page_table + i * 12 + 8)[0]
        if start != len(self.data):
            raise ValueError(f'{package.name} could not be read: its pages do not end with the file')
        self.headers = {}
        for i in range(assets):
            entry = asset_table + i * 80
            if self._at('<4s', entry + 76)[0].rstrip(b'\0') == kind:
                self.headers[self._at('<Q', entry)[0]] = self._pointer(entry + 16)

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.data.close()
        self.file.close()

    def _at(self, layout, offset):
        return struct.unpack_from(layout, self.data, offset)

    def _pointer(self, address):
        page, offset = self._at('<II', address)
        return self.pages[page] + offset

    def _string(self, offset):
        return self.data[offset : self.data.find(b'\0', offset)].decode('utf-8')


class RawSettings(RawPackage):
    """The modifier records and unique ids of a package; the structured export only counts the records."""

    def __init__(self, package, work):
        super().__init__(package, work, b'stgs')
        self.unique_ids = {self._at('<I', h + 32)[0] for h in self.headers.values()}

    def modifiers(self, document):
        header = self.headers[int(document['guid'], 16)]
        flags, names, count = self._at('<III', header + 60)
        out = {'$modFlags': flags}
        if not names and not count:
            return out
        types = field_types(document['data']['layout'])
        table, values, strings = self._pointer(header + 40), self._pointer(header + 48), self._pointer(header + 24)
        rows = []
        for i in range(count):
            name, kind, offset, bits = self._at('<HHII', values + i * 12)
            if kind == 6:
                value = self._string(strings + bits)
            elif kind == 4:
                value = bool(bits)
            else:
                real = kind in (2, 3) or (kind == 5 and types[offset] == 'float')
                value = struct.unpack('<f' if real else '<i', struct.pack('<I', bits))[0]
            rows.append({'index': name, 'type': MOD_TYPES[kind], 'offset': offset, 'value': value})
        return {**out, '$modNames': [self._string(self._pointer(table + i * 8)) for i in range(names)], '$modValues': rows}


class StockSettings:
    """The settings of a game in its common packages of 1 platform.

    Games of Season 3 spread them in different ways: settings can be in several packages, and their layout in another one.
    Of settings that are in 2 packages the newer one counts, as in the engine.
    """

    def __init__(self, tools, folder, work):
        self.tools, self.work, self.raw = tools, Path(work), {}
        packages = package_listings.opened(folder, 'common*.rpak')
        rows = [r for r in tools.listed(list(map(str, packages))) if r['type'] in ('stgs', 'stlt')]
        used = {Path(r['package']).name.casefold() for r in rows}
        self.packages = sorted((p for p in packages if p.name.casefold() in used), key=self._created)
        places = {p.name.casefold(): p for p in self.packages}
        order = {p: i for i, p in enumerate(self.packages)}
        self.places = {}
        for row in rows:
            place, guid = places[Path(row['package']).name.casefold()], int(row['guid'], 16)
            if row['type'] == 'stgs' and order[place] >= order.get(self.places.get(guid), -1):
                self.places[guid] = place

    @staticmethod
    def _created(package):
        with package.open('rb') as file:
            return struct.unpack('<Q', file.read(24)[16:])[0]

    def __enter__(self):
        return self

    def __exit__(self, *_):
        for raw in self.raw.values():
            raw.__exit__()

    def export(self, matches, folder):
        """export() of every package that has settings, each name once."""
        return export(self.tools, self.packages, matches, folder)

    def _raw(self, package):
        if package not in self.raw:
            self.raw[package] = RawSettings(package, self.work)
        return self.raw[package]

    def modifiers(self, document):
        return self._raw(self.places[int(document['guid'], 16)]).modifiers(document)

    @property
    def unique_ids(self):
        return set().union(*(self._raw(p).unique_ids for p in dict.fromkeys(self.places.values())))


def pack(name, assets, layouts, work, newer_than):
    """1 pak. assets: {route: {'layoutAsset', 'uniqueId', 'settings', modifiers}}; layouts: {route: layout}."""
    work = Path(work)
    root = work / 'assets'
    for route, layout in layouts.items():
        write_layout(root, route, layout)
    for route, value in assets.items():
        write_json((root / route).with_suffix('.json'), value)
    build = work / 'build.json'
    write_json(build, {
        'version': 8, 'name': name, 'assetsDir': 'assets', 'createdTime': {'newerThan': [str(p) for p in newer_than]},
        'files': [{'_type': 'stgs', '_path': route} for route in assets],
    })
    repackage(build, '--output', work / 'packed')
    return work / 'packed' / f'{name}.rpak'
