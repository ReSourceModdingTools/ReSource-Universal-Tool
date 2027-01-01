"""Compile a relocation-closed Season 3 classic RUI project to an RPAK8.

The writer implements a bounded native round trip. Asset callbacks and atlas
ownership remain external to the package. No game-specific executable or
third-party implementation is embedded.
"""

from dataclasses import dataclass, replace
from hashlib import sha256
import json
import math
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)
import rut_pack_time  # noqa: E402

from rui_native_layout import (
    NUMBER_DEFAULTS,
    STRING_DEFAULTS,
    curve_payload,
    encode_default,
    encode_transform_program,
    job_stream,
    read_curve,
    transforms,
)

HEADER_SIZE = 128
# RPak header layouts and RUI native versions (formats/profiles/formats/rpak-repackage.json).
RPAK_PROFILE = json.loads(
    (Path(__file__).resolve().parents[3] / 'formats/profiles/formats/rpak-repackage.json').read_text(encoding='utf-8')
)['rpak']


def rui_version(native_version):
    """Container version and layout traits of a RUI native version."""
    row = RPAK_PROFILE['rui_native_versions'].get(str(native_version))
    _require(row is not None, f'Unsupported RUI native version {native_version}.')
    return row


ASSET_ENTRY_SIZE = 80
RUI_HEADER_SIZE = 104
RUI_TYPE = b'ui\0\0'
RUI_POINTER_FIELDS = (0, 8, 16, 40, 48, 56, 80, 88, 96)
# RPak page headers store page size and alignment as u32 fields.
MAX_SECTION_SIZE = 0xFFFFFFFF
MAX_ALIGNMENT = 0xFFFFFFFF


@dataclass(frozen=True)
class Section:
    page: int
    offset: int
    data: bytes


@dataclass
class OutputPage:
    source_id: int
    source_start: int
    prefix_size: int
    segment_flags: int
    segment_alignment: int
    page_alignment: int
    data: bytearray

    def translate(self, offset):
        return offset - self.source_start + self.prefix_size


def _require(condition, message):
    if not condition:
        raise ValueError(message)


def _unsigned(value, what, bits=32):
    _require(type(value) is int and 0 <= value < (1 << bits), f'Invalid {what}.')
    return value


def _alignment(value, what):
    _require(type(value) is int and 0 < value <= MAX_ALIGNMENT and not value & (value - 1), f'Invalid {what}.')
    return value


def _aligned(value, alignment):
    return (value + alignment - 1) & -alignment


def _local_section(directory, name):
    _require(
        isinstance(name, str)
        and bool(name)
        and Path(name).name == name
        and ':' not in name
        and name not in ('.', '..'),
        'Section file names must be local to the project directory.',
    )
    path = directory / name
    _require(path.resolve().parent == directory, 'Section resolves outside the project directory.')
    return path


def _sections(manifest, directory):
    locations = manifest['section_locations']
    entries = manifest['sections']
    _require(
        'header' in entries and set(entries) == set(locations) | {'header'}, 'Section table and locations disagree.'
    )
    result = {}
    for name, entry in entries.items():
        path = _local_section(directory, entry['file'])
        size = _unsigned(entry['size'], 'section size')
        _require(0 < size <= MAX_SECTION_SIZE, f'Invalid size for {name}.')
        with path.open('rb') as stream:
            data = stream.read(size + 1)
        _require(
            len(data) == size and sha256(data).hexdigest() == entry['sha256'],
            f'Section length or digest changed for {name}.',
        )
        location = manifest['header_location'] if name == 'header' else locations[name]
        result[name] = Section(
            _unsigned(location['page'], 'source page'), _unsigned(location['offset'], 'source page offset'), data
        )
    _require(len(result['header'].data) == RUI_HEADER_SIZE, 'Expected a 104-byte native RUI header.')
    _require(
        sum(len(s.data) for s in result.values()) <= MAX_SECTION_SIZE,
        'Combined section data exceeds the supported size.',
    )
    return result


def _native_metadata(manifest, guid, sections):
    metadata = manifest.get('native_package')
    if metadata is not None:
        original_entry = bytes.fromhex(metadata['asset_entry_hex'])
        descriptors = metadata['page_descriptors']
        return original_entry, descriptors

    raise ValueError('This project lacks native RPAK page and asset metadata; extract it again.')


def _make_pages(sections, descriptors, retail=False):
    header_page = sections['header'].page
    page_ids = [header_page, *sorted({section.page for section in sections.values()} - {header_page})]
    # The RPak header stores the page count as u16 (_build_package).
    _require(1 <= len(page_ids) <= 0xFFFF, 'Unexpected number of source pages.')
    _require(set(descriptors) == {str(i) for i in page_ids}, 'Section pages and native page descriptors disagree.')
    pages = []
    for page_id in page_ids:
        group = sorted((s for s in sections.values() if s.page == page_id), key=lambda s: s.offset)
        descriptor = descriptors[str(page_id)]
        flags = _unsigned(descriptor['segment_flags'], 'segment flags')
        segment_alignment = _alignment(descriptor['segment_alignment'], 'segment alignment')
        alignment = _alignment(descriptor['page_alignment'], 'page alignment')
        _require(
            flags in ((0, 1, 64, 65, 193) if retail else (0, 1, 64, 65)),
            'Unsupported native RUI section segment class.',
        )
        _require(segment_alignment >= alignment, 'Page alignment exceeds segment alignment.')
        start = group[0].offset
        if flags & 3 == 0:
            _require(group == [sections['header']], 'Only the asset header is supported on its page.')
            prefix = 0
        else:
            prefix = start % segment_alignment
        data = bytearray(prefix)
        cursor = start
        for section in group:
            _require(section.offset == cursor, 'Project omits bytes or overlaps sections on a page.')
            data.extend(section.data)
            cursor += len(section.data)
        pages.append(OutputPage(page_id, start, prefix, flags, segment_alignment, alignment, data))
    return pages


def _rebase(pages, rows, header):
    ids = {page.source_id: i for i, page in enumerate(pages)}
    pointer_locations = set()
    for row in rows:
        src = (row['source_page'], row['source_offset'])
        dst = (row['target_page'], row['target_offset'])
        _require(src[0] in ids and dst[0] in ids, 'A relocation leaves the project pages.')
        i, j = ids[src[0]], ids[dst[0]]
        page, target = pages[i], pages[j]
        at = page.translate(_unsigned(src[1], 'relocation source'))
        dest = target.translate(_unsigned(dst[1], 'relocation target'))
        _require(
            page.prefix_size <= at <= len(page.data) - 8 and target.prefix_size <= dest < len(target.data),
            'A relocation leaves the project section data.',
        )
        _require((i, at) not in pointer_locations, 'Duplicate relocation source.')
        _require(
            struct.unpack_from('<II', page.data, at) == dst,
            'Relocation record disagrees with the stored pointer bytes.',
        )
        _require((j, dest) != (0, 0), 'A real pointer cannot encode the null PagePtr.')
        struct.pack_into('<II', page.data, at, j, dest)
        pointer_locations.add((i, at))
    header_index = ids[header.page]
    header_base = pages[header_index].translate(header.offset)
    expected = {
        (header_index, header_base + field)
        for field in RUI_POINTER_FIELDS
        if struct.unpack_from('<Q', header.data, field)[0] != 0
    }
    actual = {
        (page, at)
        for page, at in pointer_locations
        if page == header_index and header_base <= at < header_base + RUI_HEADER_SIZE
    }
    _require(actual == expected, 'The relocation table does not match the v39 header pointers.')
    return ids, sorted(pointer_locations)


def _asset_entry(raw, guid, location, pages, indexes, native_version=39):
    _require(len(raw) == ASSET_ENTRY_SIZE, 'Expected an 80-byte RPAK8 asset entry.')
    _require(
        struct.unpack_from('<Q', raw)[0] == guid and raw[76:] == RUI_TYPE and raw[72] == native_version,
        'Asset entry is not the requested native RUI version.',
    )
    _require(
        struct.unpack_from('<II', raw, 16) == (location.page, location.offset)
        and struct.unpack_from('<I', raw, 68)[0] == RUI_HEADER_SIZE,
        'Asset entry does not describe the supplied header.',
    )
    _require(
        struct.unpack_from('<iiqq', raw, 24) == (-1, 0, -1, -1),
        'Assets with CPU payloads or STARPAK streams cannot be rebuilt yet.',
    )
    remaining, dep_index, refs_index, dependents, refs = struct.unpack_from('<HIIIH', raw, 50)
    _require(
        remaining == 1 and not any((dep_index, refs_index, dependents, refs)),
        'Assets with explicit package dependencies cannot be rebuilt yet.',
    )
    page = indexes[location.page]
    _require(pages[page].segment_flags & 3 == 0, 'RUI header is outside a header segment.')
    entry = bytearray(raw)
    struct.pack_into('<II', entry, 16, page, pages[page].translate(location.offset))
    struct.pack_into('<H', entry, 48, len(pages))
    return entry


def _build_package(pages, locations, asset_entry, *, with_module=False, package_version=8):
    segments = {}
    page_headers = bytearray()
    for page in pages:
        key = (page.segment_flags, page.segment_alignment)
        index, capacity = segments.setdefault(key, (len(segments), 0))
        capacity = _aligned(capacity, page.page_alignment) + len(page.data)
        segments[key] = (index, capacity)
        page_headers.extend(struct.pack('<III', index, page.page_alignment, len(page.data)))
    segment_headers = b''.join(
        struct.pack('<IIQ', flags, align, capacity) for (flags, align), (_, capacity) in segments.items()
    )
    relocations = b''.join(struct.pack('<II', *location) for location in locations)
    # ReSource's package reader normalizes the legacy entry by inserting an
    # optional STARPAK field. Remove that field for the retail v7 container.
    layout = RPAK_PROFILE['header_layouts'][str(package_version)]
    if layout['asset_entry_dropped_range']:
        first, end = layout['asset_entry_dropped_range']
        asset_entry = asset_entry[:first] + asset_entry[end:]
    body = b''.join((segment_headers, page_headers, relocations, asset_entry, *(page.data for page in pages)))
    header = bytearray(layout['size'])
    struct.pack_into('<4sHH', header, 0, b'RPak', package_version, int(with_module))
    rut_pack_time.renew(header)
    size = len(header) + len(body)
    struct.pack_into('<Q', header, 16, int.from_bytes(sha256(body).digest()[:8], 'little'))
    struct.pack_into('<Q', header, 24, size)
    struct.pack_into('<Q', header, layout['decompressed_size_offset'], size)
    struct.pack_into('<HH', header, layout['counts_offset'], len(segments), len(pages))
    struct.pack_into('<II', header, layout['relocations_offset'], len(locations), 1)
    return bytes(header) + body


def _compile_native_layout(manifest, sections):
    header = sections['header']
    retail = rui_version(manifest.get('native_version'))['legacy_widget']
    original_size = struct.unpack_from('<2f', header.data, 24)
    layout = manifest['layout']
    size = (layout['width'], layout['height'])
    if size != original_size:
        _require(
            all(
                type(value) in (int, float) and math.isfinite(value) and 0 < value <= 3.4028234663852886e38
                for value in size
            ),
            'Widget dimensions must be positive finite values.',
        )
        data = bytearray(header.data)
        struct.pack_into('<2f', data, 24, *size)
        # The engine scales with the reciprocals that the header keeps beside the size.
        if struct.unpack_from('<2f', data, 32) == struct.unpack('<2f', struct.pack('<2f', *(1 / side for side in original_size))):
            struct.pack_into('<2f', data, 32, *(1 / side for side in size))
        sections['header'] = replace(header, data=bytes(data))
    for name, encoded in manifest.get('section_edits', {}).items():
        _require(name in sections and name != 'header', f'Cannot edit section {name!r}.')
        section = sections[name]
        _require(isinstance(encoded, str) and len(encoded) <= len(section.data) * 3, f'Invalid hex source for {name}.')
        data = bytes.fromhex(encoded)
        _require(len(data) == len(section.data), f'Edited {name} must preserve its native length.')
        sections[name] = replace(section, data=data)
    if 'style_words' in layout and 'styles' in sections:
        section = sections['styles']
        _require(
            'styles' not in manifest.get('section_edits', {}),
            'Edit either layout.style_words or the raw styles section.',
        )
        rows = layout['style_words']
        expected = struct.unpack_from('<H', header.data, 72)[0]
        style_size = rui_version(manifest.get('native_version'))['style_record_size']
        words = style_size // 2
        _require(
            expected * style_size <= len(section.data)
            and len(rows) == expected
            and all(len(row) == words for row in rows),
            'The source must preserve the stock number and width of style rows.',
        )
        data = b''.join(struct.pack(f'<{words}H', *row) for row in rows)
        sections['styles'] = replace(section, data=data + section.data[len(data) :])
    if 'job_records' in layout and 'render_jobs' in sections:
        _require(
            'render_jobs' not in manifest.get('section_edits', {}),
            'Edit either layout.job_records or the raw render-jobs section.',
        )
        section = sections['render_jobs']
        expected = struct.unpack_from('<H', header.data, 76)[0]
        baseline = job_stream(section.data, expected, retail)
        records = [bytes.fromhex(record) for record in layout['job_records']]
        _require(
            baseline['valid']
            and len(records) == expected
            and all(
                len(record) == job['size'] and struct.unpack_from('<H', record)[0] == job['type']
                for record, job in zip(records, baseline['jobs'])
            ),
            'The source must preserve each render job’s type and size.',
        )
        sections['render_jobs'] = replace(section, data=b''.join(records) + section.data[baseline['bytes_consumed'] :])
    if manifest.get('transform_edits'):
        _require(
            'transform_bytes' not in manifest.get('section_edits', {}),
            'Edit either transform operands or the raw transform section.',
        )
        section = sections['transform_bytes']
        data = bytearray(section.data)
        rows = {str(row['offset']): row['words'] for row in transforms(data, retail)[0] if row['words']}
        for offset, values in manifest['transform_edits'].items():
            _require(
                offset in rows
                and len(values) == len(rows[offset])
                and all(type(v) is int and 0 <= v <= 65535 for v in values),
                'Transform edits must preserve the decoded operand count and width.',
            )
            struct.pack_into(f'<{len(values)}H', data, int(offset), *values)
        sections['transform_bytes'] = replace(section, data=bytes(data))
    count = struct.unpack_from('<H', header.data, 76)[0]
    jobs = sections.get('render_jobs')
    report = job_stream(jobs.data if jobs else b'', count, retail)
    _require(report['valid'], 'Invalid render-job stream: ' + ' '.join(report['errors']))


def _compile_argument_defaults(sections, relocations, descriptors, edits, image_edits):
    """Apply typed value edits and relocate any changed literal strings."""
    _require(
        isinstance(edits, dict) and isinstance(image_edits, dict),
        'Argument defaults must be objects keyed by value offset.',
    )
    header, defaults, slots = (sections[name] for name in ('header', 'defaults', 'argument_slots'))
    slot_count = struct.unpack_from('<H', header.data, 64)[0]
    value_size = struct.unpack_from('<H', header.data, 70)[0]
    _require(
        slot_count * 8 <= len(slots.data) and value_size <= len(defaults.data),
        'The argument table or defaults block is truncated.',
    )
    kinds = {}
    for kind, _, offset, _, _ in struct.iter_unpack('<BBHHH', slots.data[: slot_count * 8]):
        if kind:
            kinds.setdefault(offset, set()).add(kind)
    pool = bytearray()
    links = {int(row['source_offset']): row for row in relocations if row['source_page'] == defaults.page}
    updates = {}
    cutoff = defaults.offset + len(defaults.data)
    data = bytearray(defaults.data)
    intervals = []
    for key, value in (edits | image_edits).items():
        _require(
            isinstance(key, str) and key.isascii() and key.isdecimal() and len(key) <= 5,
            'A default edit must use the argument value offset.',
        )
        offset = int(key)
        types = kinds.get(offset, set())
        _require(len(types) == 1, f'No unambiguous default argument at offset {offset}.')
        kind = next(iter(types))
        _require(
            key not in image_edits or kind == 12, f'Image edit at offset {offset} requires a native Image argument.'
        )
        _require(
            kind in NUMBER_DEFAULTS or kind in STRING_DEFAULTS, f'Argument type {kind} has no supported default writer.'
        )
        numeric = encode_default(kind, value) if kind in NUMBER_DEFAULTS else None
        width = len(numeric) if numeric is not None else 8
        _require(
            offset + width <= value_size
            and not any(start < offset + width and offset < stop for start, stop in intervals),
            'Default edits overlap or exceed the native defaults block.',
        )
        intervals.append((offset, offset + width))
        source = defaults.offset + offset
        if numeric is not None:
            _require(
                not any(at < source + width and source < at + 8 for at in links),
                'A numeric default overlaps a relocation.',
            )
            data[offset : offset + width] = numeric
            continue
        _require(
            isinstance(value, str) and '\0' not in value and len(value.encode('utf-8')) <= 4096,
            'Text defaults must be at most 4096 UTF-8 bytes with no NUL.',
        )
        if kind == 12 and value:
            _require(
                all(ch.isascii() and (ch.isalnum() or ch in '_-./') for ch in value)
                and all(part not in ('', '.', '..') for part in value.split('/')),
                'Use an extensionless atlas image path such as rui/example/icon.',
            )
        previous = links.get(source)
        _require(
            previous is not None or defaults.data[offset : offset + 8] == bytes(8),
            'The old literal has no registered relocation.',
        )
        updates[source] = cutoff + len(pool)
        pool.extend(value.encode('utf-8') + bytes(1))

    # Grow only at the end of defaults, preserving alignment of all following sections.
    alignment = descriptors[str(defaults.page)]['segment_alignment']
    padding = (-len(pool)) % _alignment(alignment, 'defaults segment alignment')
    pool.extend(bytes(padding))
    growth = len(pool)
    _require(
        sum(len(section.data) for section in sections.values()) + growth <= MAX_SECTION_SIZE,
        'Edited defaults exceed the native project size limit.',
    )
    for name, section in list(sections.items()):
        if section == defaults:
            sections[name] = replace(section, data=bytes(data + pool))
        elif section.page == defaults.page and section.offset >= cutoff:
            sections[name] = replace(section, offset=section.offset + growth)

    def shift(page, offset):
        return offset + growth if page == defaults.page and offset >= cutoff else offset

    new_links = []
    for row in relocations:
        source_page, source = row['source_page'], row['source_offset']
        if source_page == defaults.page and source in updates:
            continue
        target_page, target = row['target_page'], row['target_offset']
        new_links.append(
            dict(
                source_page=source_page,
                source_offset=shift(source_page, source),
                target_page=target_page,
                target_offset=shift(target_page, target),
            )
        )
    new_links.extend(
        dict(source_page=defaults.page, source_offset=source, target_page=defaults.page, target_offset=target)
        for source, target in updates.items()
    )

    for name, section in sections.items():
        data = bytearray(section.data)
        for link in new_links:
            at = link['source_offset'] - section.offset
            if link['source_page'] == section.page and 0 <= at <= len(data) - 8:
                struct.pack_into('<II', data, at, link['target_page'], link['target_offset'])
        sections[name] = replace(section, data=bytes(data))
    return new_links


def _rename_widget(sections, relocations, descriptors, name):
    import re
    from rui_image_layer import asset_path_guid

    _require(
        re.fullmatch(r'[A-Za-z_][A-Za-z0-9_]{0,62}', name) is not None, 'Use an identifier for the private widget name.'
    )
    old = sections['name']
    identity, marker, padding = old.data.partition(b'\0')
    _require(marker and identity and not any(padding), 'The native name section contains additional data.')
    encoded = name.encode('ascii') + b'\0'
    alignment = descriptors[str(old.page)]['segment_alignment']
    growth = _aligned(max(0, len(encoded) - len(old.data)), alignment)
    cutoff = old.offset + len(old.data)
    sections['name'] = replace(old, data=encoded.ljust(len(old.data) + growth, b'\0'))
    for key, section in list(sections.items()):
        if section.page == old.page and section.offset >= cutoff:
            sections[key] = replace(section, offset=section.offset + growth)
    updated = []
    for row in relocations:
        item = row.copy()
        for side in ('source', 'target'):
            if item[f'{side}_page'] != old.page:
                continue
            at = item[f'{side}_offset']
            if old.offset <= at < cutoff:
                _require(
                    side == 'target' and at == old.offset, 'The native name section has internal pointer references.'
                )
            elif at >= cutoff:
                item[f'{side}_offset'] = at + growth
        updated.append(item)
    # Project relocation records and the serialized page pointers must agree.
    for key, section in sections.items():
        data = bytearray(section.data)
        for row in updated:
            local = row['source_offset'] - section.offset
            if row['source_page'] == section.page and 0 <= local <= len(data) - 8:
                struct.pack_into('<II', data, local, row['target_page'], row['target_offset'])
        sections[key] = replace(section, data=bytes(data))
    return asset_path_guid(f'ui/{name}.rpak'), updated


def _replace_data(sections, relocations, descriptors, key, offset, length, payload):
    """Resize one relocation-closed payload and preserve the original alignment of its neighbors."""
    section = sections[key]
    _require(0 <= offset <= len(section.data) - length and length > 0, 'Invalid native payload range.')
    align = _alignment(descriptors[str(section.page)]['segment_alignment'], 'payload segment alignment')
    growth = _aligned(max(0, len(payload) - length), align)
    start = section.offset + offset
    cutoff = start + length
    for row in relocations:
        if row['source_page'] == section.page:
            source = row['source_offset']
            _require(source >= cutoff or source + 8 <= start, 'A relocation overlaps the edited native payload.')
        if row['target_page'] == section.page:
            _require(not start < row['target_offset'] < cutoff, 'A relocation points inside the edited native payload.')
    if not growth:
        sections[key] = replace(
            section, data=section.data[:offset] + payload.ljust(length, b'\0') + section.data[offset + length :]
        )
        return relocations
    _require(
        sum(len(blob.data) for blob in sections.values()) + growth <= MAX_SECTION_SIZE,
        'Native payload exceeds the project size limit.',
    )
    sections[key] = replace(
        section, data=section.data[:offset] + payload.ljust(length + growth, b'\0') + section.data[offset + length :]
    )
    for name, blob in list(sections.items()):
        if name != key and blob.page == section.page and blob.offset >= cutoff:
            sections[name] = replace(blob, offset=blob.offset + growth)
    updated = []
    for row in relocations:
        item = row.copy()
        if item['source_page'] == section.page:
            if item['source_offset'] >= cutoff:
                item['source_offset'] += growth
        if item['target_page'] == section.page:
            if item['target_offset'] >= cutoff:
                item['target_offset'] += growth
        updated.append(item)
    for name, blob in list(sections.items()):
        data = bytearray(blob.data)
        for row in updated:
            relative = row['source_offset'] - blob.offset
            if row['source_page'] == blob.page and 0 <= relative <= len(data) - 8:
                struct.pack_into('<II', data, relative, row['target_page'], row['target_offset'])
        sections[name] = replace(blob, data=bytes(data))
    return updated


def _compile_curves(sections, relocations, descriptors, edits):
    _require(isinstance(edits, dict), 'Curve edits must be indexed by mapping descriptor byte offset.')
    for raw, keys in edits.items():
        mapping = sections['mapping_and_padding']
        offset = int(raw)
        _require(
            0 <= offset <= len(mapping.data) - 16 and offset % 16 == 0, 'Curve edit does not name a mapping descriptor.'
        )
        count, channels, cubic = struct.unpack_from('<IHH', mapping.data, offset)
        link = next(
            (
                row
                for row in relocations
                if row['source_page'] == mapping.page and row['source_offset'] == mapping.offset + offset + 8
            ),
            None,
        )
        _require(link is not None, 'The mapping descriptor has no relocated payload.')
        page, at = link['target_page'], link['target_offset']
        _require(
            sum(row['target_page'] == page and row['target_offset'] == at for row in relocations) == 1,
            'This mapping curve is shared by multiple pointer records.',
        )
        payload = curve_payload(keys, channels, bool(cubic))
        stock_length = count * (1 + channels * (2 if cubic else 1)) * 4
        for name, blob in sections.items():
            relative = at - blob.offset
            if blob.page == page and 0 <= relative <= len(blob.data) - stock_length:
                break
        else:
            raise ValueError('The original curve payload is outside the native layout.')
        _require(
            read_curve(blob.data[relative:], count, channels, bool(cubic)) is not None,
            'The original mapping payload is not a decoded float curve.',
        )
        if name == 'mapping_and_padding':
            descriptor_end = max(
                (
                    row['source_offset'] + 8
                    for row in relocations
                    if row['source_page'] == mapping.page and mapping.offset <= row['source_offset'] < at
                ),
                default=mapping.offset + 16,
            )
            _require(
                at >= descriptor_end and at >= mapping.offset + offset + 16, 'The curve data overlaps mapping metadata.'
            )
        relocations = _replace_data(sections, relocations, descriptors, name, relative, stock_length, payload)
        mapping = sections['mapping_and_padding']
        data = bytearray(mapping.data)
        struct.pack_into('<I', data, offset, len(keys))
        sections['mapping_and_padding'] = replace(mapping, data=bytes(data))
    return relocations


def _append_section(sections, name, data, header_offset, alignment):
    """Append a linked section while retaining the offsets of existing payloads."""
    header = sections['header']
    page = sections['name'].page
    end = max(blob.offset + len(blob.data) for blob in sections.values() if blob.page == page)
    offset = _aligned(end, alignment)
    if offset != end:
        sections[name + '_alignment'] = Section(page, end, bytes(offset - end))
    header_bytes = bytearray(header.data)
    struct.pack_into('<II', header_bytes, header_offset, page, offset)
    sections['header'] = replace(header, data=bytes(header_bytes))
    sections[name] = Section(page, offset, bytes(data))
    return dict(
        source_page=header.page, source_offset=header.offset + header_offset, target_page=page, target_offset=offset
    )


def _add_curves(sections, relocations, definitions):
    """Append a mapping table with the original indices and new float curves."""
    _require(isinstance(definitions, list) and 1 <= len(definitions) <= 256, 'Add 1–256 mapping curves.')
    old = sections.get('mapping_and_padding')
    header = sections['header']
    header_pointer = (header.page, header.offset + 96)
    links = {(row['source_page'], row['source_offset']): row for row in relocations}
    prior = []
    replaced_sources = {header_pointer}
    if old:
        for relative in range(0, len(old.data) - 15, 16):
            source = (old.page, old.offset + relative + 8)
            row = links.get(source)
            if row is None:
                break
            count, channels, cubic = struct.unpack_from('<IHH', old.data, relative)
            _require(
                count >= 2
                and 1 <= channels <= 64
                and (row['target_page'] != old.page or row['target_offset'] >= old.offset + relative + 16),
                'The original mapping table has an unsupported descriptor.',
            )
            prior.append((old.data[relative : relative + 8], row))
            replaced_sources.add(source)
        _require(prior, 'The original mapping table has no contiguous descriptors.')
        boundary = old.offset + len(prior) * 16
        _require(
            all(row['target_page'] != old.page or row['target_offset'] >= boundary for _, row in prior),
            'Original mapping targets overlap the descriptor table.',
        )
        # The replacement table becomes the only active owner of the existing payloads.
        sections['mapping_and_padding'] = replace(old, data=bytes(len(prior) * 16) + old.data[len(prior) * 16 :])

    descriptor_count = len(prior) + len(definitions)
    data = bytearray(descriptor_count * 16)
    payloads = []
    for row in definitions:
        channels = row['channels']
        cubic = row['interpolation'] == 'Hermite'
        _require(
            type(channels) is int and row['interpolation'] in ('Linear', 'Hermite'), 'Invalid native curve format.'
        )
        payloads.append(
            (struct.pack('<IHH', len(row['keys']), channels, int(cubic)), curve_payload(row['keys'], channels, cubic))
        )
    _require(
        sum(len(blob.data) for blob in sections.values()) + len(data) + sum(len(payload) for _, payload in payloads)
        <= MAX_SECTION_SIZE,
        'Mapping curves exceed the native project size limit.',
    )
    links = [row for row in relocations if (row['source_page'], row['source_offset']) not in replaced_sources]
    table_key = 'authored_mappings' if old else 'mapping_and_padding'
    links.append(_append_section(sections, table_key, data, 96, 8))
    table = sections[table_key]
    for index, (descriptor, row) in enumerate(prior):
        at = index * 16
        data[at : at + 8] = descriptor
        struct.pack_into('<II', data, at + 8, row['target_page'], row['target_offset'])
        links.append(dict(row, source_page=table.page, source_offset=table.offset + at + 8))
    for index, (descriptor, payload) in enumerate(payloads, len(prior)):
        target = table.offset + len(data)
        at = index * 16
        data[at : at + 8] = descriptor
        struct.pack_into('<II', data, at + 8, table.page, target)
        data.extend(payload)
        links.append(
            dict(
                source_page=table.page,
                source_offset=table.offset + at + 8,
                target_page=table.page,
                target_offset=target,
            )
        )
    sections[table_key] = replace(table, data=bytes(data))
    return links


def _compile_render_targets(sections, relocations, edits):
    _require(isinstance(edits, dict), 'Render targets must be indexed by widget data offset.')
    jobs = sections['render_jobs'].data
    defaults = sections['defaults']
    default_count, _, _, job_count = struct.unpack_from('<4H', sections['header'].data, 70)
    stream = job_stream(jobs, job_count)
    _require(stream['valid'], 'Render targets require a decoded v39 job stream.')
    selectors = {row['words'][3] for row in stream['jobs'] if row['type'] in (3, 4)}
    data = bytearray(defaults.data)
    for key, target in edits.items():
        offset = int(key)
        _require(
            offset in selectors and offset + 4 <= default_count and offset + 4 <= len(data),
            'The render-target selector must address a 32-bit value in authored defaults.',
        )
        _require(type(target) is int and 0 <= target < 10, 'Choose native render target 0–9.')
        source = defaults.offset + offset
        _require(
            not any(
                row['source_page'] == defaults.page
                and row['source_offset'] < source + 4
                and source < row['source_offset'] + 8
                for row in relocations
            ),
            'The render-target selector overlaps a relocation.',
        )
        struct.pack_into('<I', data, offset, target)
    sections['defaults'] = replace(defaults, data=bytes(data))


def build_native_package(
    manifest, sections, *, with_module=False, image_layer=None, private_name=None, authored_callback=False
):
    profile = (manifest['native_version'], manifest['package_version'])
    _require(
        rui_version(profile[0])['package_version'] == profile[1],
        'RUI native version and RPak container version do not match the format profile.',
    )
    retail = rui_version(profile[0])['legacy_widget']
    if retail:
        _require(
            not (image_layer is not None or manifest.get('render_target_edits')),
            'S3-only image-layer and render-target edits do not apply to retail widget jobs.',
        )
    guid = _unsigned(int(manifest['guid'], 16), 'asset GUID', 64)
    _require(guid != 0, 'The asset GUID cannot be zero.')
    original, descriptors = _native_metadata(manifest, guid, sections)
    source_guid = guid
    if manifest.get('project_format') in ('classic-rui-v30', 'classic-rui-v39'):
        _compile_native_layout(manifest, sections)
    relocations = manifest['relocations']
    if manifest.get('default_edits') or manifest.get('image_defaults'):
        relocations = _compile_argument_defaults(
            sections, relocations, descriptors, manifest.get('default_edits', {}), manifest.get('image_defaults', {})
        )
    if manifest.get('render_target_edits'):
        _compile_render_targets(sections, relocations, manifest['render_target_edits'])
    if manifest.get('mapping_edits'):
        relocations = _compile_curves(sections, relocations, descriptors, manifest['mapping_edits'])
    if manifest.get('new_mapping_curves'):
        _require(authored_callback and with_module, 'New mapping curves require an authored callback.')
        relocations = _add_curves(sections, relocations, manifest['new_mapping_curves'])
    if manifest.get('transform_program'):
        _require(
            authored_callback and with_module,
            'A rebuilt transform program needs an authored callback that uses its new byte boundaries.',
        )
        _require(not manifest.get('transform_edits'), 'Use the transform program or individual operand edits.')
        program = encode_transform_program(manifest['transform_program'], retail)
        if 'transform_bytes' in sections:
            relocations = _replace_data(
                sections, relocations, descriptors, 'transform_bytes', 0, len(sections['transform_bytes'].data), program
            )
        else:
            relocations = [*relocations, _append_section(sections, 'transform_bytes', program, 16, 2)]
    if private_name:
        _require(
            image_layer is None, 'Private cloning and a structural image-layer build use separate asset identities.'
        )
        guid, relocations = _rename_widget(sections, relocations, descriptors, private_name)
    if image_layer is not None:
        from rui_image_layer import append_layer

        guid, relocations = append_layer(manifest, sections, guid, relocations, image_layer)
        with_module = True
    pages = _make_pages(sections, descriptors, retail)
    indexes, locations = _rebase(pages, relocations, sections['header'])
    entry = _asset_entry(original, source_guid, sections['header'], pages, indexes, profile[0])
    if guid != source_guid:
        struct.pack_into('<Q', entry, 0, guid)
    package = _build_package(pages, locations, entry, with_module=with_module or retail, package_version=profile[1])
    return package, guid, locations


def recompile_project(
    control_manifest,
    output,
    *,
    image_defaults=None,
    with_module=False,
    image_layer=None,
    private_name=None,
    authored_callback=False,
):
    """Write a verified-layout RPAK8 from a relocation-closed extraction project."""
    project = Path(control_manifest).resolve(strict=True)
    try:
        manifest = json.loads(project.read_text(encoding='utf-8-sig'))
        if image_defaults is not None:
            _require(isinstance(image_defaults, dict), 'Image defaults must be a JSON object.')
            manifest['image_defaults'] = image_defaults
        sections = _sections(manifest, project.parent)
        package, guid, locations = build_native_package(
            manifest,
            sections,
            with_module=with_module,
            image_layer=image_layer,
            private_name=private_name,
            authored_callback=authored_callback,
        )
    except (KeyError, TypeError, AttributeError, struct.error) as exc:
        raise ValueError(f'Invalid native extraction metadata: {exc}') from exc

    output = Path(output).absolute()
    _require(output.suffix.lower() == '.rpak', 'Output must have the .rpak extension.')
    with output.open('xb') as stream:
        stream.write(package)
    transform = sections.get('transform_bytes')
    retail = rui_version(manifest['native_version'])['legacy_widget']
    program_bytes = (
        len(encode_transform_program(manifest['transform_program'], retail))
        if manifest.get('transform_program')
        else (len(transform.data) if transform and transforms(transform.data, retail)[1] is None else 0)
    )
    return {
        'output': str(output),
        'guid': f'0x{guid:016X}',
        'bytes': len(package),
        'sha256': sha256(package).hexdigest(),
        'relocations': len(locations),
        'validation': 'Offline package reconstruction only',
        'transform_program_bytes': program_bytes,
        'runtime_dependencies': 'Native callback ownership and referenced atlases must be available.',
    }
