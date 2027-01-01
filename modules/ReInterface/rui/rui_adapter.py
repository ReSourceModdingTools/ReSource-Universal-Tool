"""One prebuilt adapter DLL for any set of converted Titanfall 2 widgets. No Visual Studio is needed.

How the game uses it: a widget pak <name>.rpak loads <name>.dll beside it and calls the export named like the widget.
ResourceRetailRui.dll beside this file (source: plugins/rui_retail_bridge) holds the code; write_adapter() copies it and adds the
exports of this set of widgets and their data (source program, job offsets, image names).

For recipes (convert_universal calls the functions below, a recipe does not have to):
    from rui_universal_port import convert_universal, widget_names
    report = convert_universal(pak, output, assets=[...] or all_widgets=True, name='resource_my_mod',
                               resources=[Titanfall 2 paks with the images], targets=[Season 3 paks with images])
  More inputs: layout_options (compatibility inputs per widget), also_named (more names of a widget, for mods made with
  another name of it), more_widgets and more_atlases (widgets and images made elsewhere, for the same packages).
  output/paks/Win64 then holds, ready for the mod folder:
    <name>_images_<n>.rpak   the images Season 3 lacks, in as few atlases as possible
    <name>_widgets.rpak      every widget, 1 pak
    <name>_widgets.dll       this adapter
    resource_retail_<hash>.dll   the user's own callback program, a plain copy
    preload.rson
  report['widgets'] has source_name, name and route ('ui/<name>'); report['image_aliases'] maps an image to its new name.
  A widget's name is <prefix>_<widget>_<8 hex digits of the pak's content>: the same on every PC with the same
  Titanfall 2 revision, whatever its install path. Still take names from the report, never write the digits in a file.
  widget_names(pak, assets, name) gives {widget: name} without converting, for a mod that names another mod's widgets.
  A mod that shows widgets of another bundled mod has to name that mod in "needs"; otherwise convert its own.

write_adapter(output, widgets): 1 DLL for all of them. Each widget is a dict:
    name             export and asset name
    source_name      export in retail_module
    retail_module    file name of the callback program beside the adapter
    source_profile   key of PROFILES
    job_offsets      [(source, target)] text job offsets
    image_aliases    {image the program asks for: image it gets}
    scalar_overrides {instance offset: float} written after the program ran
    lights           [(red, green, blue) instance offsets] colours that are light in the scene (rui_retail_bridge.scene_lights)
"""

import math
import struct
from pathlib import Path


ADAPTER = Path(__file__).with_name('ResourceRetailRui.dll')
ENTRY = 'ResourceRetailRuiEntry1'
NONE = 0xFFFFFFFF
MAX_SLOTS = 34  # maxSlots in rui_retail_bridge.cpp, the size of the Season 3 service table (r5apex.exe +1300AD0)

# slots: the Season 3 service each source service maps to. The others name the source services the adapter serves
# itself. Season 3 inserted localization, formatting, color and trigonometric services into the Titanfall 2 table.
PROFILES = {
    'classic-tf2-v30': dict(
        slots=(0, 1, 1, 3, 4, 5, 6, 8, 9, 10, 12, 0, 14, 15, 16, 18, 19, 20, 21, 22, 23), text=4, bounds=5, sine=11, image=15
    ),
    'classic-s3-v39': dict(slots=tuple(range(MAX_SLOTS)), text=4, bounds=None, sine=None, image=18),
}


def image_key(name):
    """imageKey() of rui_retail_bridge.cpp: FNV-1a 64 of the name in lower case with '/'."""
    key = 14695981039346656037
    for byte in name.replace('\\', '/').encode():
        key = ((key ^ (byte + 32 if 65 <= byte <= 90 else byte)) * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return key


class _Blob:
    """Section bytes with shared constants."""

    def __init__(self, rva):
        self.data, self.rva, self.shared = bytearray(), rva, {}

    def add(self, data, alignment=1):
        self.data.extend(bytes(-len(self.data) % alignment))
        self.data.extend(data)
        return self.rva + len(self.data) - len(data)

    def share(self, data, alignment=1):
        key = bytes(data), alignment
        if key not in self.shared:
            self.shared[key] = self.add(data, alignment)
        return self.shared[key]


def _aliases(blob, aliases):
    """(rows, RVA) of the sorted table; its targets count from the table, so every record can use it."""
    rows = {}
    for source, target in aliases.items():
        if '\0' in source or '\0' in target:
            raise ValueError('An image name cannot contain NUL.')
        row = source.replace('\\', '/').lower(), target
        if rows.setdefault(image_key(source), row) != row:
            raise ValueError(f'{source} and {rows[image_key(source)][0]} cannot both be translated.')
    names = {key: blob.share(target.encode() + b'\0') for key, (_, target) in rows.items()}
    size = struct.calcsize('<QII')
    table = blob.add(bytes(size * len(rows)), 16)
    for index, key in enumerate(sorted(rows)):
        struct.pack_into('<QII', blob.data, table - blob.rva + size * index, key, (names[key] - table) & NONE, 0)
    return len(rows), table


def _record(blob, widget, export, cache, tables):
    profile = PROFILES.get(widget['source_profile'])
    if profile is None:
        raise ValueError(f'Unsupported callback program: {widget["source_profile"]}')
    slots = profile['slots']
    if len(slots) > MAX_SLOTS:
        raise ValueError('The callback program uses more services than Season 3 has.')
    scalars = sorted((widget.get('scalar_overrides') or {}).items())
    if any(offset < 0 or offset % 4 or not math.isfinite(value) for offset, value in scalars):
        raise ValueError('A scalar override needs an aligned offset and a finite value.')
    aliases = widget.get('image_aliases') or {}
    table = tuple(sorted(aliases.items()))
    if table not in tables:
        tables[table] = _aliases(blob, aliases)
    alias_count, alias_table = tables[table]
    module = blob.share(widget['retail_module'].encode('utf-16-le') + b'\0\0', 2)
    name = blob.share(export.encode() + b'\0')
    slot_table = blob.share(struct.pack(f'<{len(slots)}I', *slots), 4)
    jobs = blob.share(b''.join(struct.pack('<2I', *job) for job in widget['job_offsets']), 4)
    scalar_table = blob.share(b''.join(struct.pack('<If', *row) for row in scalars), 4)
    lights = sorted(set(widget.get('lights') or ()))
    if any(offset < 0 or offset % 4 for light in lights for offset in light):
        raise ValueError('A colour needs an aligned offset.')
    light_table = blob.share(b''.join(struct.pack('<3I', *light) for light in lights), 4)
    record = blob.add(bytes(68), 16)

    def offset(rva):
        return (rva - record) & NONE

    served = [NONE if profile[k] is None else profile[k] for k in ('text', 'bounds', 'sine', 'image')]
    struct.pack_into(
        '<17I', blob.data, record - blob.rva, offset(cache), offset(module), offset(name), len(slots), offset(slot_table),
        *served, len(widget['job_offsets']), offset(jobs), alias_count, offset(alias_table), len(scalars), offset(scalar_table),
        len(lights), offset(light_table),
    )
    return record


def _rva_to_file(data, sections, rva):
    for virtual_size, virtual, raw_size, raw in sections:
        if virtual <= rva < virtual + max(virtual_size, raw_size):
            return raw + rva - virtual
    raise ValueError('The adapter file is damaged.')


def _own_exports(data, sections, directory):
    """Name and address of each export of the prebuilt DLL."""
    at = _rva_to_file(data, sections, directory)
    names, functions, name_table, ordinals = *struct.unpack_from('<I', data, at + 24), *struct.unpack_from('<3I', data, at + 28)
    found = {}
    for index in range(names):
        name = _rva_to_file(data, sections, struct.unpack_from('<I', data, _rva_to_file(data, sections, name_table) + 4 * index)[0])
        ordinal = struct.unpack_from('<H', data, _rva_to_file(data, sections, ordinals) + 2 * index)[0]
        address = struct.unpack_from('<I', data, _rva_to_file(data, sections, functions) + 4 * ordinal)[0]
        found[data[name : data.index(0, name)].decode('ascii')] = address
    if ENTRY not in found:
        raise ValueError(f'{ADAPTER.name} does not match this version of ReInterface.')
    return found


def write_adapter(output, widgets):
    """Write 1 adapter DLL for these widgets. See the module text for the keys of a widget."""
    output = Path(output)
    data = bytearray(ADAPTER.read_bytes())
    pe = struct.unpack_from('<I', data, 60)[0]
    count, optional = struct.unpack_from('<H', data, pe + 6)[0], struct.unpack_from('<H', data, pe + 20)[0]
    header = pe + 24
    section_alignment, file_alignment = struct.unpack_from('<2I', data, header + 32)
    headers_end = struct.unpack_from('<I', data, header + 60)[0]
    table = header + optional
    sections = [struct.unpack_from('<4I', data, table + 40 * i + 8) for i in range(count)]
    if table + 40 * (count + 2) > headers_end:
        raise ValueError(f'{ADAPTER.name} has no room for 2 more sections.')

    def align(value, alignment):
        return (value + alignment - 1) // alignment * alignment

    exports = {}
    for widget in widgets:
        for suffix in ('', '__hidden'):
            name = widget['name'] + suffix
            if name in exports:
                raise ValueError(f'2 widgets have the name {name}.')
            if not name.isascii() or not name.replace('_', '').isalnum():
                raise ValueError(f'{name} is not a name an export can have.')
            exports[name] = widget, widget['source_name'] + suffix
    if not exports:
        raise ValueError('Name at least 1 widget.')
    own = _own_exports(data, sections, struct.unpack_from('<I', data, header + 112)[0])
    entry = own.pop(ENTRY)
    if taken := own.keys() & exports.keys():
        raise ValueError(f'{min(taken)} is a name the adapter needs itself. Rename the widget.')
    # Section 1: 1 pointer per export, filled when it is first called. Section 2: thunks, records, export table.
    cache = align(max(v + max(s, r) for s, v, r, _ in sections), section_alignment)
    cache_size = 8 * len(exports)
    blob = _Blob(align(cache + cache_size, section_alignment))
    tables, functions = {}, dict(own)  # the others stay, such as the one that plugin_state asks
    for index, name in enumerate(sorted(exports)):
        record = _record(blob, *exports[name], cache + 8 * index, tables)
        thunk = blob.add(bytes(12), 16)
        struct.pack_into(
            '<3si', blob.data, thunk - blob.rva, b'\x4c\x8d\x15', record - thunk - 7
        )  # lea r10, [rip + record]
        struct.pack_into('<Bi', blob.data, thunk - blob.rva + 7, 0xE9, entry - thunk - 12)  # jmp entry
        functions[name] = thunk
    names = [blob.share(name.encode() + b'\0') for name in sorted(functions)]
    total = len(functions)
    if total > 65535:
        raise ValueError('An adapter holds at most 65535 exports. Split the widgets over 2 packages.')
    function_table = blob.add(struct.pack(f'<{total}I', *(functions[name] for name in sorted(functions))), 4)
    name_table = blob.add(struct.pack(f'<{total}I', *names), 4)
    ordinals = blob.add(struct.pack(f'<{total}H', *range(total)), 4)
    module_name = blob.add(output.name.encode() + b'\0')
    directory = blob.add(
        struct.pack('<IIHHIIIIIII', 0, 0, 0, 0, module_name, 1, total, total, function_table, name_table, ordinals), 4
    )
    end = blob.rva + len(blob.data)
    raw = align(len(data), file_alignment)
    data.extend(bytes(raw - len(data)))
    data.extend(blob.data)
    data.extend(bytes(-len(data) % file_alignment))
    struct.pack_into('<8s6I2HI', data, table + 40 * count, b'.widget', cache_size, cache, 0, 0, 0, 0, 0, 0, 0xC0000080)
    struct.pack_into(
        '<8s6I2HI', data, table + 40 * (count + 1), b'.export', len(blob.data), blob.rva, len(data) - raw, raw, 0, 0, 0, 0, 0x60000060
    )
    struct.pack_into('<H', data, pe + 6, count + 2)
    struct.pack_into('<I', data, header + 56, align(end, section_alignment))
    struct.pack_into('<2I', data, header + 112, directory, 40)
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_bytes(data)
    return dict(adapter=output.name, widgets=len(widgets), exports=len(exports))
