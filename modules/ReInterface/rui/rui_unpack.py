"""Decompiler for native classic RUI widgets, driven by each package's own asset catalog."""

import hashlib
import json
import mmap
import os
from bisect import bisect_left, bisect_right
from contextlib import contextmanager
from pathlib import Path
import struct
import subprocess
from rut_scratch import TemporaryDirectory

from rui_inspect import inspect_rsx_export, validate_job_stream
from rui_native_layout import describe_layout, job_stream


class RpakView:
    """Read normalized RPAK metadata and uncompressed retail rebuilds."""

    def __init__(self, data):
        if data[:6] == b'RPak\x07\x00':
            data = self._normalize_rebuild(data)
        self.data = data
        self.version, flags = self.read('HH', 4)
        require(data[:4] == b'RPak' and self.version == 8 and flags in (0, 1), 'Expected a decoded Season 3 RPAK v8.')
        require(
            self.read('Q', 24)[0] == self.read('Q', 48)[0] == len(data),
            'Package size metadata does not match the file.',
        )
        normal, optional, segments, pages, patches = self.read('5H', 72)
        require(patches == 0, 'Patched RPAKs are outside the verified profile.')
        pointers, assets, guids, relations, external, external_bytes = self.read('6I', 84)
        segment_table = 128 + normal + optional
        page_table = segment_table + segments * 16
        asset_table = page_table + pages * 12 + pointers * 8
        cursor = (
            asset_table
            + assets * 80
            + guids * 8
            + relations * 4
            + external * 4
            + external_bytes
            + sum(self.read('2I', 116))
        )
        require(cursor <= len(data), 'Package metadata exceeds file length.')
        self.pages = []
        self.page_descriptors = []
        segment_rows = list(struct.iter_unpack('<2I8x', data[segment_table:page_table]))
        length = len(data)
        for segment, alignment, size in struct.iter_unpack('<3I', data[page_table : page_table + pages * 12]):
            if segment >= segments or cursor + size > length:
                raise ValueError('Invalid package page.')
            segment_flags, segment_alignment = segment_rows[segment]
            self.pages.append((cursor, size))
            self.page_descriptors.append(
                dict(segment_flags=segment_flags, segment_alignment=segment_alignment, page_alignment=alignment)
            )
            cursor += size
        require(cursor == len(data), 'Package pages do not cover the file.')
        self.assets = {}
        rows = struct.iter_unpack('<Q60xIB3x4s', data[asset_table : asset_table + 80 * assets])
        for at, (guid, header_size, version, kind) in enumerate(rows):
            self.assets[guid] = dict(
                entry=asset_table + 80 * at, type=kind.decode('ascii', 'replace'), version=version, header_size=header_size,
            )
        require(len(self.assets) == assets, 'Duplicate asset GUID.')

    @staticmethod
    def _normalize_rebuild(data):
        require(len(data) >= 88, 'Truncated retail RPAK header.')
        flags = struct.unpack_from('<H', data, 6)[0]
        require(flags in (0, 1), 'Decode compressed retail packages with ReSource first.')
        require(
            struct.unpack_from('<Q', data, 24)[0] == struct.unpack_from('<Q', data, 40)[0] == len(data),
            'Retail RPAK size metadata does not match the file.',
        )
        paths, segments, pages, patches = struct.unpack_from('<4H', data, 56)
        require(not patches, 'Decode retail patch chains with ReSource first.')
        pointers, assets = struct.unpack_from('<2I', data, 64)
        asset_table = 88 + paths + segments * 16 + pages * 12 + pointers * 8
        end = asset_table + assets * 72
        require(end <= len(data), 'Retail metadata extends beyond the file.')
        normalized = bytearray(128)
        normalized[:24] = data[:24]
        struct.pack_into('<H', normalized, 4, 8)
        struct.pack_into('<4H', normalized, 72, paths, 0, segments, pages)
        normalized[84:108] = data[64:88]
        normalized.extend(data[88:asset_table])
        for at in range(asset_table, end, 72):
            normalized.extend(data[at : at + 40])
            normalized.extend(b'\xff' * 8)
            normalized.extend(data[at + 40 : at + 72])
        normalized.extend(data[end:])
        for offset in (24, 48):
            struct.pack_into('<Q', normalized, offset, len(normalized))
        return normalized

    def read(self, fmt, at):
        size = struct.calcsize('<' + fmt)
        require(0 <= at <= len(self.data) - size, 'Read extends beyond package.')
        return struct.unpack_from('<' + fmt, self.data, at)

    def resolve(self, pointer, length=1):
        page, offset = self.read('II', pointer)
        require(page < len(self.pages), 'Pointer references an invalid page.')
        begin, size = self.pages[page]
        require(offset + length <= size, 'Pointer extends beyond its page.')
        return begin + offset, begin + size

    def asset_header(self, asset):
        return self.resolve(asset['entry'] + 16, asset['header_size'])[0]

    def string(self, pointer):
        at, end = self.resolve(pointer)
        stop = self.data.find(b'\0', at, end)
        require(stop >= at, 'Unterminated package string.')
        return self.data[at:stop].decode('utf-8')


TYPE_NAMES = {4: 'int', 5: 'float'}
POINTERS = {
    0: 'name',
    8: 'defaults',
    16: 'transform_bytes',
    48: 'cluster',
    56: 'argument_slots',
    80: 'styles',
    88: 'render_jobs',
    96: 'mapping_and_padding',
}


def require(condition, message):
    if not condition:
        raise ValueError(message)


def native_catalog(pak):
    return {
        guid: pak.string(pak.asset_header(asset))
        for guid, asset in pak.assets.items()
        if asset['type'] == 'ui\0\0' and asset['version'] in (30, 39) and asset['header_size'] == 104
    }


def native_index(pak, catalog):
    boundaries = {}
    section_starts = {}
    for guid in catalog:
        header = pak.asset_header(pak.assets[guid])
        page, offset = pak.read('II', header)
        boundaries.setdefault(page, set()).add(offset)
        for field in (*POINTERS, 40):
            if pak.read('Q', header + field)[0]:
                page, offset = pak.read('II', header + field)
                section_starts.setdefault(page, set()).add(offset)
    for asset in pak.assets.values():
        head_page, head_offset, cpu_page, cpu_offset = pak.read('IIii', asset['entry'] + 16)
        for page, offset in ((head_page, head_offset), (cpu_page, cpu_offset)):
            boundaries.setdefault(page, set()).add(offset)
    normal, optional, segments, pages, _ = pak.read('5H', 72)
    table = 128 + normal + optional + 16 * segments + 12 * pages
    sources = sorted(pak.read('II', table + i * 8) for i in range(pak.read('I', 84)[0]))
    return (
        {page: sorted(offsets) for page, offsets in boundaries.items()},
        sources,
        {page: sorted(offsets) for page, offsets in section_starts.items()},
    )


def extract_native(pak, selector, catalog=None, index=None):
    """Extract one native layout and the exact page pointers it owns."""
    catalog = native_catalog(pak) if catalog is None else catalog
    if type(selector) is int:
        matches = [selector] if selector in catalog else []
    else:
        selector = str(selector).casefold()
        matches = [
            guid
            for guid, name in catalog.items()
            if selector in (name.casefold(), f'0x{guid:016x}', f'{guid:016x}', f'ui/{name.casefold()}.rpak')
        ]
    require(len(matches) == 1, f'Expected one native RUI match for {selector!r}.')
    guid = matches[0]
    asset = pak.assets[guid]
    retail = asset['version'] == 30
    header_at = pak.asset_header(asset)
    header_page, header_offset = pak.read('II', asset['entry'] + 16)
    pointers = {**POINTERS, 40: 'argument_names'}
    addresses = {field: pak.read('II', header_at + field) for field in pointers if pak.read('Q', header_at + field)[0]}
    require(0 in addresses, 'The native RUI has no name pointer.')
    grouped = {}
    for field, (page, offset) in addresses.items():
        require(
            0 <= page < len(pak.pages) and page != header_page,
            'A native data pointer references an unsupported header or invalid page.',
        )
        grouped.setdefault(page, {}).setdefault(offset, []).append(pointers[field])
    page_boundaries, sources, section_starts = native_index(pak, catalog) if index is None else index
    sections = {'header': bytes(pak.data[header_at : header_at + 104])}
    locations = {}
    spans = {}
    for page, by_offset in grouped.items():
        base, size = pak.pages[page]
        boundaries = sorted(by_offset)
        start, last = boundaries[0], boundaries[-1]
        anchors = page_boundaries.get(page, [])
        after = bisect_right(anchors, start)
        end = anchors[after] if after < len(anchors) else size
        if len(grouped) > 1:
            starts = section_starts.get(page, [])
            next_section = bisect_right(starts, last)
            if next_section < len(starts):
                end = min(end, starts[next_section])
        require(0 <= start <= last < end <= size, 'Native data pointers are outside the layout block.')
        spans[page] = (start, end)
        for left, right in zip(boundaries, [*boundaries[1:], end]):
            name = by_offset[left][0]
            sections[name] = bytes(pak.data[base + left : base + right])
            locations[name] = dict(page=page, offset=left)

    def field_data(field):
        if field not in addresses:
            return b''
        page, offset = addresses[field]
        return sections[grouped[page][offset][0]]

    relocations = []
    for page, start, stop in (
        (header_page, header_offset, header_offset + 104),
        *((page, start, stop) for page, (start, stop) in spans.items()),
    ):
        first = bisect_left(sources, (page, start))
        last = bisect_left(sources, (page, stop))
        for source_page, source_offset in sources[first:last]:
            ptr = pak.pages[source_page][0] + source_offset
            target_page, target_offset = pak.read('II', ptr)
            require(
                target_page in spans and spans[target_page][0] <= target_offset < spans[target_page][1],
                'A native relocation points outside this asset block.',
            )
            relocations.append(
                dict(
                    source_page=source_page,
                    source_offset=source_offset,
                    target_page=target_page,
                    target_offset=target_offset,
                )
            )
    header_relocations = {
        row['source_offset'] - header_offset for row in relocations if row['source_page'] == header_page
    }
    require(header_relocations == set(addresses), 'Native header relocation coverage differs.')
    argument_count, _, instance_size, defaults_size, styles, _, jobs, clusters = pak.read('8H', header_at + 64)
    job_data = field_data(88)
    job_report = job_stream(job_data, jobs, retail)
    width, height = pak.read('2f', header_at + 24)
    arguments = []
    argument_data = field_data(56)
    if argument_count * 8 <= len(argument_data):
        for slot, (kind, flags, offset, name_offset, short_hash) in enumerate(
            struct.iter_unpack('<BBHHH', argument_data[: argument_count * 8])
        ):
            arguments.append(
                dict(
                    slot=slot, kind=kind, flags=flags, offset=offset, name_offset=name_offset, hash=f'{short_hash:04x}'
                )
            )
    layout = dict(width=width, height=height)
    style_data = field_data(80)
    style_size = 52 if retail else 68
    if styles and styles * style_size <= len(style_data):
        layout['style_words'] = [
            list(words) for words in struct.iter_unpack(f'<{style_size // 2}H', style_data[: styles * style_size])
        ]
    if job_report['valid']:
        layout['job_records'] = [
            job_data[record['offset'] : record['offset'] + record['size']].hex() for record in job_report['jobs']
        ]
    report = dict(
        guid=f'0x{guid:016X}',
        name=catalog[guid],
        native_version=asset['version'],
        package_version=7 if retail else 8,
        project_format='classic-rui-v30' if retail else 'classic-rui-v39',
        header_location=dict(page=header_page, offset=header_offset),
        section_locations=locations,
        relocations=relocations,
        layout=layout,
        argument_descriptors=arguments,
        fields={pointers[field]: dict(page=page, offset=offset) for field, (page, offset) in addresses.items()},
        counts=dict(
            arguments=argument_count,
            instance_bytes=instance_size,
            defaults_bytes=defaults_size,
            styles=styles,
            jobs=jobs,
            clusters=clusters,
        ),
        render_jobs=job_report,
        native_package=dict(
            asset_entry_hex=bytes(pak.data[asset['entry'] : asset['entry'] + 80]).hex(),
            page_descriptors={str(i): pak.page_descriptors[i] for i in {header_page, *grouped}},
        ),
        limits=['External callbacks and dynamically referenced images remain runtime dependencies.'],
    )
    return sections, describe_layout(sections, report)


@contextmanager
def open_native_package(source, decoder=None):
    with source.open('rb') as stream:
        header = stream.read(128)
    require(
        len(header) == 128 and header[:6] in (b'RPak\x07\x00', b'RPak\x08\x00'),
        'Expected a retail Titanfall 2 or Apex Season 3 RPAK.',
    )
    flags = struct.unpack_from('<H', header, 6)[0]
    if flags & 0x8300 or (header[4] == 7 and struct.unpack_from('<H', header, 62)[0]):
        require(decoder is not None, 'This input requires the ReSource package decoder.')
        with TemporaryDirectory(prefix='rui-decoded-') as folder:
            decoded = Path(folder) / 'inspection.rpak'
            try:
                result = subprocess.run(
                    [str(Path(decoder).resolve()), str(source), str(decoded)],
                    env={**os.environ, 'RUT_RUI_DECODE': '1'},
                    capture_output=True,
                    text=True,
                    errors='replace',
                    timeout=120,
                )
            except subprocess.TimeoutExpired as error:
                raise ValueError('The RTech decoder timed out after 120 seconds.') from error
            require(
                result.returncode == 0 and decoded.is_file(),
                f'Decoder failed ({result.returncode}). {result.stderr.strip()}',
            )
            with decoded.open('rb') as stream, mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ) as data:
                yield RpakView(data), flags
    else:
        with source.open('rb') as stream, mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ) as data:
            yield RpakView(data), flags


def write_native_project(output, sections, report):
    output.mkdir(parents=True, exist_ok=True)
    require(not any(output.iterdir()), 'Choose an empty output folder or enter a new folder name.')
    created = []
    report['sections'] = {}
    manifest = output / 'control.json'
    try:
        for name, data in sections.items():
            file = output / (name + '.bin')
            with file.open('xb') as stream:
                created.append(file)
                stream.write(data)
            report['sections'][name] = dict(file=file.name, size=len(data), sha256=hashlib.sha256(data).hexdigest())
        with manifest.open('x', encoding='utf-8') as stream:
            created.append(manifest)
            stream.write(json.dumps(report, indent=2) + '\n')
    except Exception:
        for file in reversed(created):
            file.unlink(missing_ok=True)
        raise
    return dict(project=str(manifest), **report)


def compare_reference_arguments(rsx_path, sections, report):
    """Compare the extracted argument table with an independent RSX layout text export."""
    rsx = inspect_rsx_export(rsx_path)
    require(rsx['format'] == 'rsx-ui-text', 'Reference validation requires the RSX .txt export with defaults.')
    defaults = sections.get('defaults', b'')
    defaults = getattr(defaults, 'data', defaults)
    rows = []
    for row in report['argument_descriptors']:
        kind = TYPE_NAMES.get(row['kind'])
        value = None
        if kind and row['offset'] + 4 <= len(defaults):
            value = struct.unpack_from('<i' if kind == 'int' else '<f', defaults, row['offset'])[0]
        rows.append((kind, int(row['hash'], 16), row['offset'], value))
    reference = [(r['type'], int(str(r['hash']), 16), r['offset'], r.get('default')) for r in rsx['arguments']]
    require(rows == reference, 'Native argument rows disagree with reference layout text.')
    report['rsx_export'] = str(Path(rsx_path).resolve())


def decompile_project(source, output, *, rsx_text=None, decoder=None, asset=None):
    """Save a native layout and its relocation manifest."""
    source, output = Path(source).resolve(), Path(output).resolve()
    rsx_path = Path(rsx_text) if rsx_text is not None else None
    with open_native_package(source, decoder) as (pak, flags):
        catalog = native_catalog(pak)
        require(catalog, 'Package has no native RUI widget.')
        sections, report = extract_native(pak, next(iter(catalog)) if asset is None else asset, catalog)
        if rsx_path is not None:
            compare_reference_arguments(rsx_path, sections, report)
        report.update(source=str(source), source_flags=flags, decoded_sha256=hashlib.sha256(pak.data).hexdigest())
    if 'counts' in report and 'name' in report:
        try:
            from rui_preview_bindings import collect_preview_bindings

            report['preview_bindings'] = collect_preview_bindings(source, sections, report)
        except Exception as error:
            # Keep the raw decompile even if optional callback analysis unexpectedly fails.
            report['preview_binding_error'] = str(error)
    return write_native_project(output, sections, report)


def list_native_widgets(source, decoder=None):
    with open_native_package(Path(source).resolve(strict=True), decoder) as (pak, _):
        return [
            {'name': name, 'guid': f'0x{guid:016X}'}
            for guid, name in sorted(native_catalog(pak).items(), key=lambda item: (item[1].casefold(), item[0]))
        ]
