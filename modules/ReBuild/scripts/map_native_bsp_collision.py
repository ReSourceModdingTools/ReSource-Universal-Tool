"""Original bounded TF2 world-collision inventory and lossless neutral IR.

Used only through Universal Tool native-analysis. Targets remain inert data.
Raw source masks, property words, bevels and primitive records are preserved;
ambiguous field semantics never grant target compilation admission.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import rut_paths
from pathlib import Path
from collections import Counter
import argparse
import hashlib
import json
import math
import struct
import mmap


def mapped_input(path):
    """Keep immutable collision transports file-backed during validation."""
    with path.open('rb') as stream:
        return mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ) if path.stat().st_size else b''


# TF|2 source header layout (lump table offset/entry size/lump count) from the BSP37 profile.
FORMAT = json.loads(
    (Path(__file__).resolve().parents[3] / 'formats/profiles/formats/bsp37.json').read_text(encoding='utf-8')
)
LUMP_COUNT = FORMAT['header']['lump_count']
HEADER = FORMAT['header']['lump_table_offset'] + LUMP_COUNT * FORMAT['header']['lump_entry_size']
# BSP lump offsets/lengths are signed 32-bit fields: the format's file extent.
MAX_FILE = 0x7FFFFFFF
MAX_SELECTED = 0x7FFFFFFF
# RSCMIR1 stores the metadata length in a u32 field.
MAX_METADATA = 0xFFFFFFFF
STRIDES = {
    1: 16,
    2: 36,
    3: 12,
    14: 32,
    43: 1,
    44: 4,
    0x42: 4,
    0x44: 16,
    0x45: 44,
    0x55: 28,
    0x56: 4,
    0x57: 8,
    0x58: 16,
    0x59: 4,
    0x5A: 16,
    0x5B: 4,
    0x5C: 32,
    0x5D: 2,
    0x5E: 2,
    0x5F: 32,
    0x60: 2,
    0x61: 4,
}


def _json_bytes(value):
    return json.dumps(value, ensure_ascii=True, separators=(',', ':'), allow_nan=False).encode('ascii')


def _exclusive(path, payload):
    path = Path(path)
    with path.open('xb') as stream:
        stream.write(payload)


def recover_brush_planes(tables, max_rows=64, max_plane_samples=16):
    """Native source brush halfspaces and raw material/flag identities only."""
    planes = list(struct.iter_unpack('<4f', tables[1]))
    properties = [v[0] for v in struct.iter_unpack('<H', tables[0x5E])]
    offsets = [v[0] for v in struct.iter_unpack('<H', tables[0x5D])]
    grid = struct.unpack('<f6i', tables[0x55]) if tables[0x55] else (0, 0, 0, 0, 0, 0, 0)
    texture_count = len(tables[2]) // 36
    samples = []
    recovered = property_misses = 0
    for ordinal, row in enumerate(struct.iter_unpack('<3fBBH3fI', tables[0x5C])):
        origin, extent = row[:3], row[6:9]
        count, index, first = row[4], row[5], row[9]
        property_first = index * 6 + first
        if (
            first > len(offsets)
            or count > len(offsets) - first
            or property_first > len(properties)
            or count + 6 > len(properties) - property_first
        ):
            raise ValueError('Native brush plane/property interval exceeds source tables')
        output = []
        for side in range(count + 6):
            if side < 6:
                axis, sign = side // 2, (-1 if side % 2 == 0 else 1)
                normal = [0.0, 0.0, 0.0]
                normal[axis] = float(sign)
                distance = extent[axis] + sign * origin[axis]
                plane_index = None
            else:
                i = side - 6
                plane_index = grid[6] + first + i - offsets[first + i]
                if not 0 <= plane_index < len(planes):
                    raise ValueError('Native backward-relative brush plane exceeds plane table')
                normal, distance = list(planes[plane_index][:3]), planes[plane_index][3]
            word = properties[property_first + side]
            material = word & 0x3FFF
            property_misses += material >= texture_count
            recovered += 1
            if ordinal < max_rows and side < max_plane_samples:
                output.append(
                    dict(
                        normal=normal,
                        distance=distance,
                        source_plane=plane_index,
                        source_property=property_first + side,
                        raw_property=word,
                        source_material_index=material,
                        raw_bit14=(word >> 14) & 1,
                        raw_bit15=word >> 15,
                        material_in_texture_table=material < texture_count,
                    )
                )
        if ordinal < max_rows:
            samples.append(
                dict(
                    brush=ordinal,
                    source_index=index,
                    plane_count=count + 6,
                    planes=output,
                    omitted_plane_samples=max(0, count + 6 - len(output)),
                )
            )
    return dict(
        brushes=len(tables[0x5C]) // 32,
        recovered_plane_sides=recovered,
        source_material_out_of_table=property_misses,
        samples=samples,
        native_functions=['0x180128920', '0x18014bb40'],
    )


def recover_tricoll_triangles(tables, max_rows=64):
    """Native source physical triangle indexing, without target contact policy."""
    vertices = tables[3]
    triangle_words = tables[0x42]
    starts = tables[0x60]
    nodes = tables[0x44]
    bevels = tables[0x61]
    vertex_count, triangle_count = len(vertices) // 12, len(triangle_words) // 4
    samples = []
    flags = Counter()
    total = degenerate = 0
    for header, row in enumerate(struct.iter_unpack('<6H4I4f', tables[0x45])):
        count_vertices, count_triangles, count_bevels = row[3:6]
        first_vertex, first_triangle, first_node, first_bevel = row[6:10]
        node_count = (
            0 if count_triangles < 4 else (((count_triangles - (count_triangles + 3) % 6 + 5) // 2) * 4 - 4) // 3
        )
        bevel_bytes = ((count_bevels * 11 + 31) >> 3) & ~3
        if (
            first_vertex > vertex_count
            or count_vertices > vertex_count - first_vertex
            or first_triangle > triangle_count
            or count_triangles > triangle_count - first_triangle
        ):
            raise ValueError('Native tricoll vertex/triangle interval exceeds source tables')
        if (
            first_node > len(nodes) // 16
            or node_count > len(nodes) // 16 - first_node
            or first_triangle * 2 + count_triangles * 2 > len(starts)
            or first_bevel * 4 > len(bevels)
            or bevel_bytes > len(bevels) - first_bevel * 4
        ):
            raise ValueError('Native tricoll node/bevel interval exceeds source tables')
        total += count_triangles
        words = struct.unpack_from(f'<{count_triangles}I', triangle_words, first_triangle * 4)
        for i, raw in enumerate(words):
            a = raw & 1023
            b = a + ((raw >> 10) & 127)
            c = a + ((raw >> 17) & 127)
            if max(a, b, c) >= count_vertices:
                raise ValueError('Native tricoll local vertex index exceeds header range')
            flags[raw >> 24] += 1
            degenerate += a == b or b == c or c == a
            if len(samples) < max_rows:
                indices = [first_vertex + a, first_vertex + b, first_vertex + c]
                samples.append(
                    dict(
                        header=header,
                        triangle=first_triangle + i,
                        raw_word=raw,
                        raw_contact_flags=raw >> 24,
                        source_vertices=indices,
                        positions=[list(struct.unpack_from('<3f', vertices, v * 12)) for v in indices],
                        raw_bevel_start=struct.unpack_from('<H', starts, (first_triangle + i) * 2)[0],
                    )
                )
    return dict(
        header_count=len(tables[0x45]) // 44,
        decoded_triangles=total,
        repeated_vertex_triangles=degenerate,
        raw_contact_flag_histogram=[dict(value=k, count=v) for k, v in sorted(flags.items())],
        coordinate_contract='Direct source world float3[firstVertex+localIndex]; origin/scale retained for separate '
                            'node/query semantics.',
        native_functions=['0x180127ce0', '0x1801d51a0'],
        samples=samples,
    )


def inspect_collision(path, max_rows=64):
    path = Path(path).resolve()
    if max_rows < 1:
        raise ValueError('Collision sample count must be positive')
    size = path.stat().st_size
    if not HEADER <= size <= MAX_FILE:
        raise ValueError(f'Collision inspection requires {HEADER}B..INT32_MAX source')
    with path.open('rb') as stream:
        header = stream.read(HEADER)
        if (
            struct.unpack_from('<4s3I', header)[:2] != (FORMAT['magic'].encode(), FORMAT['version'])
            or struct.unpack_from('<I', header, 12)[0] != LUMP_COUNT - 1
        ):
            raise ValueError('Collision inspection requires decoded internal TF|2 rBSP37')
        descriptors = [
            struct.unpack_from(
                FORMAT['header']['lump_entry_format'],
                header,
                FORMAT['header']['lump_table_offset'] + i * FORMAT['header']['lump_entry_size'],
            )
            for i in range(LUMP_COUNT)
        ]
        intervals = []
        for start, length, version, compressed in descriptors:
            if length:
                if start < HEADER or start % 4 or start > size or length > size - start:
                    raise ValueError('Source BSP descriptor exceeds internal file bounds/alignment')
                intervals.append((start, start + length))
        intervals.sort()
        if any(a[1] > b[0] for a, b in zip(intervals, intervals[1:])):
            raise ValueError('Source BSP lumps overlap')
        selected = sum(descriptors[i][1] for i in STRIDES)
        if selected > MAX_SELECTED:
            raise ValueError('Selected collision evidence exceeds signed BSP extent')
        tables = {}
        for i, stride in STRIDES.items():
            start, length, version, compressed = descriptors[i]
            expected_version = {1: 1, 2: 1, 0x42: 2, 0x44: 1, 0x45: 1}.get(i, 0)
            if compressed or (length and version != expected_version):
                raise ValueError(f'Collision table {i:#x} requires explicit decoded version {expected_version} bytes')
            if length % stride:
                raise ValueError(f'Collision table {i:#x} has invalid stride/count')
            stream.seek(start)
            payload = stream.read(length)
            if len(payload) != length:
                raise ValueError('Source collision table changed during read')
            tables[i] = payload
        start, length, version, compressed = descriptors[0x7B]
        if compressed or length % 4:
            raise ValueError('Source LevelInfo evidence requires decoded DWORDs')
        stream.seek(start)
        level_info = stream.read(length)
        if len(level_info) != length:
            raise ValueError('Source LevelInfo changed during read')
        render_ranges = dict(
            level_info_lump=0x7B,
            source_offset=start,
            bytes=length,
            version=version,
            sha256=hashlib.sha256(level_info).hexdigest(),
            raw_hex=level_info.hex(),
            raw_dwords=[v[0] for v in struct.iter_unpack('<I', level_info)],
            world_model_first_mesh=struct.unpack_from('<I', tables[14], 24)[0] if tables[14] else None,
            world_model_mesh_count=struct.unpack_from('<I', tables[14], 28)[0] if tables[14] else None,
        )
    with path.open('rb') as stream:
        source_hash = hashlib.file_digest(stream, 'sha256').hexdigest()
    evidence = [
        dict(
            lump=i,
            source_offset=descriptors[i][0],
            bytes=len(b),
            stride=STRIDES[i],
            version=descriptors[i][2],
            records=len(b) // STRIDES[i],
            sha256=hashlib.sha256(b).hexdigest(),
        )
        for i, b in tables.items()
    ]
    # Validate numerical bytes only where the raw layout is corroborated by the
    # schema and the model reader; no target flags map.
    # Both tables are whole float32 records (stride-checked above): decode once.
    for i in (1, 3):
        if not all(map(math.isfinite, struct.unpack(f'<{len(tables[i]) // 4}f', tables[i]))):
            raise ValueError('Nonfinite source plane/vertex')
    contents = [v[0] for v in struct.iter_unpack('<I', tables[0x5B])]
    if len(contents) > 256:
        raise ValueError('Unique-contents table exceeds 8-bit candidate index domain')
    brushes = []
    for index, row in enumerate(struct.iter_unpack('<3fBBH3fI', tables[0x5C])):
        origin, extents = list(row[:3]), list(row[6:9])
        if not all(math.isfinite(v) and abs(v) <= 1e7 for v in origin + extents) or min(extents) < 0:
            raise ValueError('Invalid source brush center/extents')
        if index < max_rows:
            brushes.append(
                dict(
                    index=index,
                    origin=origin,
                    extents=extents,
                    raw_byte12=row[3],
                    nonaxial_plane_count=row[4],
                    raw_index_at14=row[5],
                    raw_side_offset_at28=row[9],
                    raw_hex=tables[0x5C][index * 32 : (index + 1) * 32].hex(),
                )
            )
    headers = []
    for index, row in enumerate(struct.iter_unpack('<6h4i4f', tables[0x45])):
        if not all(math.isfinite(v) for v in row[10:]):
            raise ValueError('Nonfinite source tricoll origin/scale')
        if index < max_rows:
            headers.append(
                dict(
                    index=index,
                    raw_i16=list(row[:6]),
                    raw_i32=list(row[6:10]),
                    origin=list(row[10:13]),
                    scale=row[13],
                    raw_hex=tables[0x45][index * 44 : (index + 1) * 44].hex(),
                )
            )
    grid = None
    if tables[0x55]:
        if len(tables[0x55]) != 28:
            raise ValueError('CM grid requires exactly one 28-byte source record')
        values = struct.unpack('<f6i', tables[0x55])
        if not math.isfinite(values[0]) or values[0] <= 0 or min(values[3:5]) < 0:
            raise ValueError('Invalid source collision grid metadata')
        if values[3] * values[4] > len(tables[0x56]) // 4:
            raise ValueError('World collision grid exceeds cell table')
        grid = dict(scale=values[0], raw_i32=list(values[1:]))
    cells = list(struct.iter_unpack('<2H', tables[0x56]))
    geos = list(struct.iter_unpack('<2HI', tables[0x57]))
    for first, count in cells:
        if first > len(geos) or count > len(geos) - first:
            raise ValueError('CM grid-cell geoset range exceeds source table')
    primitives = [v[0] for v in struct.iter_unpack('<I', tables[0x59])]
    for group, count, raw in geos:
        if count > 1:
            first = (raw >> 8) & 0x1FFFFF
            if first > len(primitives) or count > len(primitives) - first:
                raise ValueError('CM geoset primitive range exceeds source table')
    # Candidate consistency helps direct native investigation. It is not a
    # format selector: two retained public declarations disagree on byte order.
    all_words = primitives + [raw for _, count, raw in geos if count == 1]
    interpretations = []
    counts = {0: len(tables[0x5C]) // 32, 0x40: len(tables[0x45]) // 44}
    for label, contents_shift, type_shift in (('contents-low', 0, 24), ('type-low', 24, 0)):
        kinds = Counter()
        valid = invalid = 0
        for raw in all_words:
            kind, identifier, content = (raw >> type_shift) & 255, (raw >> 8) & 65535, (raw >> contents_shift) & 255
            kinds[kind] += 1
            ok = content < len(contents) and (kind == 0x60 or kind in counts and identifier < counts[kind])
            valid += bool(ok)
            invalid += not ok
        interpretations.append(
            dict(
                layout=label,
                consistent_records=valid,
                inconsistent_records=invalid,
                raw_type_histogram=[dict(value=k, count=v) for k, v in sorted(kinds.items())],
            )
        )
    # The 21-bit index and low 8-bit contents cache.
    # Reachability uses the actual world grid, not every stored shape record.
    native_layout = dict(
        contents_bits=[0, 7],
        index_bits=[8, 28],
        type_bits=[29, 31],
        native_function='0x180126a30',
        binary_sha256='58eb1a1b44b30275bdd21368de264d856bc310d37d93a0f76f111f0026913487',
    )
    world_cells = grid['raw_i32'][2] * grid['raw_i32'][3] if grid else 0
    reachable_sets = set()
    for first, count in cells[:world_cells]:
        reachable_sets.update(range(first, first + count))
    world_bindings = set()
    brush_bindings = {}
    shape_histogram = Counter()
    for geoset in sorted(reachable_sets):
        _, count, raw = geos[geoset]
        words = [raw] if count == 1 else primitives[(raw >> 8) & 0x1FFFFF : ((raw >> 8) & 0x1FFFFF) + count]
        for word in words:
            kind, index, content = word >> 29, (word >> 8) & 0x1FFFFF, word & 255
            if content >= len(contents):
                raise ValueError('Native primitive contents reference exceeds source table')
            if kind == 0 and index >= len(tables[0x5C]) // 32:
                raise ValueError('Native world brush index exceeds source table')
            if kind == 2 and index >= len(tables[0x45]) // 44:
                raise ValueError('Native world tricoll index exceeds source table')
            world_bindings.add((kind, index, content))
            if kind == 0:
                brush_bindings.setdefault(index, set()).add(content)
    for kind, index, content in world_bindings:
        shape_histogram[kind] += 1
    model_count = len(tables[14]) // 32
    if model_count == 1:
        model_zero_sets = len(geos)
    elif model_count > 1:
        if world_cells + 1 >= len(cells):
            raise ValueError('Native model 1 cell boundary absent from collision grid')
        model_zero_sets = cells[world_cells + 1][0]
    else:
        model_zero_sets = 0
    model_zero_bindings = set()
    for _, count, raw in geos[:model_zero_sets]:
        words = [raw] if count == 1 else primitives[(raw >> 8) & 0x1FFFFF : ((raw >> 8) & 0x1FFFFF) + count]
        for word in words:
            kind, index, content = word >> 29, (word >> 8) & 0x1FFFFF, word & 255
            if content >= len(contents):
                raise ValueError('Model-zero primitive contents exceeds table')
            model_zero_bindings.add((kind, index, content))
    model_zero_histogram = Counter(kind for kind, _, _ in model_zero_bindings)
    binding_samples = [
        dict(raw_type_bits=kind, index=index, contents_index=content, raw_contents=contents[content])
        for kind, index, content in sorted(world_bindings)[:max_rows]
    ]
    brush_binding_samples = [
        dict(brush=index, contents_indices=sorted(values), raw_contents=[contents[v] for v in sorted(values)])
        for index, values in sorted(brush_bindings.items())[:max_rows]
    ]
    brush_planes = recover_brush_planes(tables, max_rows)
    physical_triangles = recover_tricoll_triangles(tables, max_rows)
    from map_collision_contents_policy import translate_tf2_contents_to_s3

    translated_contents = []
    for mask in contents:
        try:
            translated_contents.append(translate_tf2_contents_to_s3(mask))
        except ValueError as exc:
            translated_contents.append(dict(source_mask=mask, target_mask=None, blocker=str(exc)))
    report = dict(
        schema='resource-source-world-collision-v1',
        source=str(path),
        source_sha256=source_hash,
        source_bytes=size,
        source_version=37,
        source_revision=struct.unpack_from('<I', header, 8)[0],
        selected_bytes=selected,
        resolved_for_target=False,
        evidence=evidence,
        grid=grid,
        unique_contents=contents,
        named_target_contents=translated_contents,
        native_primitive_layout=native_layout,
        source_model_zero=dict(
            models=model_count,
            geoset_prefix=model_zero_sets,
            unique_shape_bindings=len(model_zero_bindings),
            raw_shape_type_histogram=[dict(value=k, count=v) for k, v in sorted(model_zero_histogram.items())],
            native_function='0x180124870',
        ),
        world_collision_graph=dict(
            grid_cells=world_cells,
            reachable_geosets=len(reachable_sets),
            unique_shape_bindings=len(world_bindings),
            raw_shape_type_histogram=[dict(value=k, count=v) for k, v in sorted(shape_histogram.items())],
            referenced_brushes=len(brush_bindings),
            shape_binding_samples=binding_samples,
            brush_contents_samples=brush_binding_samples,
        ),
        brush_samples=brushes,
        recovered_brush_planes=brush_planes,
        recovered_tricoll_triangles=physical_triangles,
        tricoll_header_samples=headers,
        grid_cell_samples=[list(v) for v in cells[:max_rows]],
        geoset_samples=[list(v) for v in geos[:max_rows]],
        primitive_word_samples=primitives[:max_rows],
        primitive_candidate_consistency=interpretations,
        raw_side_property_histogram=[
            dict(value=k, count=v)
            for k, v in Counter(v[0] for v in struct.iter_unpack('<H', tables[0x5E])).most_common(max_rows)
        ],
        limits=dict(sample_rows=max_rows, selected_bytes=MAX_SELECTED, source_bytes=MAX_FILE),
        unresolved=[
            'Native TF2 source primitive packing is verified; shape query categories and target contents equivalence '
            'remain separate.',
            'Native physical triangle indexing/world coordinates are recovered; bevel/contact flag meaning and '
            'query-node semantics remain unresolved.',
            'Native brush material-low 14/flag14/flag15 and backward-relative nonaxial planes are recovered; target '
            'surface/flag equivalence remains unresolved.',
            'S3 target contents, surface/contact policy and convex/triangle routing are separate from source recovery.',
            'Static-prop collision needs the actual model collision and transform/provider binding; source solidity is '
            'preserved.',
        ],
    )
    report['source_render_ranges'] = render_ranges
    return report, tables


def encode_ir(report, tables):
    """Lossless neutral source-table bundle; no target-native collision claim."""
    offsets = []
    cursor = 0
    for i, payload in tables.items():
        offsets.append(
            dict(
                lump=i,
                offset=cursor,
                bytes=len(payload),
                stride=STRIDES[i],
                version=next(row['version'] for row in report['evidence'] if row['lump'] == i),
                sha256=hashlib.sha256(payload).hexdigest(),
            )
        )
        cursor += len(payload)
    metadata = _json_bytes(
        dict(
            schema='resource-neutral-world-collision-ir-v1',
            source_sha256=report['source_sha256'],
            source_profile='tf2-bsp37',
            native_primitive_layout=report['native_primitive_layout'],
            resolved_for_target=False,
            payload_bytes=cursor,
            tables=offsets,
            unresolved=report['unresolved'],
        )
    )
    if len(metadata) > MAX_METADATA or cursor > MAX_SELECTED:
        raise ValueError('Neutral collision IR exceeds bounded metadata/payload profile')
    return b'RSCMIR1\0' + struct.pack('<I', len(metadata)) + metadata + b''.join(tables.values())


def decode_ir(data):
    """Independent neutral-bundle identity/range/hash validation for reuse."""
    if len(data) < 12 or len(data) > MAX_SELECTED + MAX_METADATA + 12 or data[:8] != b'RSCMIR1\0':
        raise ValueError('Invalid neutral collision IR header/size')
    size = struct.unpack_from('<I', data, 8)[0]
    if not 1 <= size <= MAX_METADATA or size > len(data) - 12:
        raise ValueError('Invalid neutral collision IR metadata length')
    metadata = json.loads(data[12 : 12 + size])
    if (
        metadata.get('schema') != 'resource-neutral-world-collision-ir-v1'
        or metadata.get('resolved_for_target') is not False
    ):
        raise ValueError('Unsupported neutral collision IR schema/readiness')
    payload = memoryview(data)[12 + size :]
    if (
        metadata.get('payload_bytes') != len(payload)
        or not isinstance(metadata.get('tables'), list)
        or len(metadata['tables']) != len(STRIDES)
    ):
        raise ValueError('Neutral collision IR extent/table count mismatch')
    output = {}
    next_offset = 0
    for row in metadata['tables']:
        i, at, n, stride = (row.get(k) for k in ('lump', 'offset', 'bytes', 'stride'))
        if (
            any(type(x) is not int for x in (i, at, n, stride))
            or i not in STRIDES
            or i in output
            or stride != STRIDES[i]
            or at != next_offset
            or n < 0
            or n % stride
            or n > len(payload) - at
        ):
            raise ValueError('Neutral collision IR table identity/range/stride invalid')
        table = bytes(payload[at : at + n])
        if hashlib.sha256(table).hexdigest() != row.get('sha256'):
            raise ValueError('Neutral collision IR table hash mismatch')
        output[i] = table
        next_offset += n
    if next_offset != len(payload):
        raise ValueError('Neutral collision IR trailing payload')
    return metadata, output


def main(argv=None, *, prepare_mapping=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--input')
    parser.add_argument(
        '--world-light-inventory',
        action='store_true',
        help='Inspect source112B world-light types and actual lookup/probe referents only',
    )
    parser.add_argument(
        '--native-world-folder', help='Inspect an exported S3 split collision lump family without game execution'
    )
    parser.add_argument(
        '--scene-from-ir', help='Load an existing neutral collision artifact into the typed source Scene API'
    )
    parser.add_argument('--expected-source-sha256')
    parser.add_argument('--expected-ir-sha256')
    parser.add_argument(
        '--source-surface-names-output',
        help='Fresh JSON source-indexed physical material names for explicit world binding',
    )
    parser.add_argument(
        '--experimental-target-components',
        help='Fresh experimental native component transport, not a complete BSP collider',
    )
    parser.add_argument(
        '--validate-target-components',
        help='Independently validate persisted experimental components against pinned source Scene',
    )
    parser.add_argument(
        '--extract-component-mapping',
        help='Recover exact retained surface mapping from a separately hash-pinned authored component artifact',
    )
    parser.add_argument(
        '--expected-components-sha256', help='Independent SHA256 required for retained mapping recovery'
    )
    parser.add_argument(
        '--surface-mapping', help='Explicit target catalog-pinned physical surface JSON for experimental components'
    )
    parser.add_argument(
        '--surface-export-manifest',
        help='Native MATL JSON provider manifest; derives physical names without filename guesses',
    )
    parser.add_argument('--target-surface-catalog', help='Portable Apex Season 3 physical surface cache')
    parser.add_argument(
        '--target-surface-flags',
        type=int,
        help='Explicit experimental native-query surface flags; never inferred from source side flags',
    )
    parser.add_argument(
        '--convex-position-tolerance',
        type=float,
        help='Explicit 0..1 source-unit total reconstruction/quantization cap for experimental brush components',
    )
    parser.add_argument(
        '--brush-analysis',
        action='store_true',
        help='Analyze every physical brush without rebuilding source tricoll components',
    )
    parser.add_argument(
        '--brush-index',
        type=int,
        action='append',
        help='Select an existing source brush index for capability analysis; repeat up to 128',
    )
    parser.add_argument(
        '--convex-edge-cleanup',
        action='store_true',
        help='Explicitly remove bounded redundant degree2 edge vertices during native brush reconstruction',
    )
    parser.add_argument(
        '--convex-edge-fallback',
        action='store_true',
        help='Try bounded edge cleanup only after existing native brush policies refuse',
    )
    parser.add_argument(
        '--brush-plane-policy',
        choices=('all-query-planes', 'native-ray-volume'),
        help='Explicit source brush volume/query plane interpretation',
    )
    parser.add_argument(
        '--partition-internal-source-surface',
        type=int,
        help='Explicit source-surface provider for analysis-only internal convex split faces',
    )
    parser.add_argument(
        '--experimental-brush-components', help='Fresh source-bound native solid brush piece transport; analysis-only'
    )
    parser.add_argument('--validate-brush-components', help='Independently read back persisted native brush pieces')
    parser.add_argument(
        '--experimental-world-packet', help='Fresh measured S3 world-stream packet; not a publishable map'
    )
    parser.add_argument(
        '--validate-world-packet',
        help='Persisted world-stream packet to independently validate against source Scene and base BSP',
    )
    parser.add_argument('--world-binding-base', help='Internal S3 BSP47 render base for exact stream identity pins')
    parser.add_argument('--world-binding-name-map', help='JSON source-surface-indexed target material-name offsets')
    parser.add_argument(
        '--world-brush-components',
        help='Persisted verified native brush-piece transport to relocate into world streams',
    )
    parser.add_argument(
        '--batch-world-triangles',
        action='store_true',
        help='Opt-in deterministic spatial type4 batches with up to 16 triangles per native leaf',
    )
    parser.add_argument(
        '--triangle-batch-analysis',
        action='store_true',
        help='Measure actual source component batching without emitting another BSP',
    )
    parser.add_argument(
        '--allow-partial-world-analysis',
        action='store_true',
        help='Explicitly permit an inert partial packet; never grants BSP publication',
    )
    parser.add_argument(
        '--contiguous-world-floats',
        action='store_true',
        help='Rebase native leaf float blocks exactly to eliminate component alignment padding',
    )
    parser.add_argument('--instance-serialization', help='Actual source-to-target sprp serialization description')
    parser.add_argument('--instance-model-bindings', help='Exact native converter provider binding report')
    parser.add_argument('--canonical-sprp', help='Actual serialized canonical sprp.bin, not an ordinal witness')
    parser.add_argument(
        '--allow-unverified-instance-bounds',
        action='store_true',
        help='Explicit analysis-only use of authored bounds; nativeEA8 parity remains unverified',
    )
    parser.add_argument('--out', required=True)
    parser.add_argument('--max-rows', type=int, default=64)
    parser.add_argument('--ir-output', help='Fresh lossless neutral .rscm file; not a target physics conversion')
    parser.add_argument(
        '--scene-output',
        help='Fresh typed physical-scene manifest; requires --ir-output and never implies target readiness',
    )
    args = parser.parse_args(argv)
    if args.world_light_inventory:
        path = Path(args.input).resolve(strict=True)
        if not HEADER <= path.stat().st_size <= MAX_FILE:
            raise ValueError('World-light source exceeds BSP budget')
        digest = hashlib.sha256()
        with path.open('rb') as stream:
            while block := stream.read(1024 * 1024):
                digest.update(block)
            stream.seek(0)
            header = stream.read(HEADER)
            if header[:4] != FORMAT['magic'].encode() or struct.unpack_from('<I', header, 4)[0] != FORMAT['version']:
                raise ValueError('World-light inventory requires TF|2 BSP37')
            tables = {}
            for index in (0x36, 0x65, 0x7A):
                offset, size, version, compressed = struct.unpack_from(
                    FORMAT['header']['lump_entry_format'],
                    header,
                    FORMAT['header']['lump_table_offset'] + index * FORMAT['header']['lump_entry_size'],
                )
                if (
                    size > 0x7FFFFFFF
                    or offset > path.stat().st_size
                    or size > path.stat().st_size - offset
                    or compressed
                ):
                    raise ValueError('World-light table outside bounded source')
                if index == 0x36 and version != 3:
                    raise ValueError('World-light inventory requires measured diskv3')
                stream.seek(offset)
                tables[index] = stream.read(size)
        if len(tables[0x36]) % 112 or len(tables[0x65]) % 48 or len(tables[0x7A]) % 126:
            raise ValueError('Invalid native world-light/probe/lookup stride')
        lights = tables[0x36]
        types = [struct.unpack_from('<I', lights, p + 52)[0] for p in range(0, len(lights), 112)]
        table_ids = Counter(x[0] for x in struct.iter_unpack('<H', tables[0x7A]) if x[0] != 65535)
        probe_ids = Counter()
        for p in range(0, len(tables[0x65]), 48):
            for lane in range(4):
                if tables[0x65][p + 32 + lane]:
                    probe_ids[struct.unpack_from('<H', tables[0x65], p + 36 + lane * 2)[0]] += 1

        def summarize(ids):
            if any(i >= len(types) for i in ids):
                raise ValueError('World-light referent outside actual records')
            return dict(
                unique_ids=len(ids),
                type_histogram=dict(sorted(Counter(types[i] for i in ids).items())),
                ids=[dict(id=i, type=types[i], references=n) for i, n in sorted(ids.items())],
            )

        report = dict(
            schema='resource-native-world-light-inventory-v1',
            source=str(path),
            source_sha256=digest.hexdigest(),
            world_lights=len(types),
            disk_type_offset=52,
            type_histogram=dict(sorted(Counter(types).items())),
            lookup=summarize(table_ids),
            weighted_probes=summarize(probe_ids),
            special_records=[
                dict(id=i, type=t, record_hex=lights[i * 112 : (i + 1) * 112].hex())
                for i, t in enumerate(types)
                if t in (3, 5)
            ],
            limitations=[
                'Disk 112B source fields are distinct from source GPU 112B and target GPU 128B layouts. Raw record '
                'offset 104 is not asserted to be GPU isSun.'
            ],
        )
        _exclusive(args.out, _json_bytes(report))
        print(json.dumps(report, allow_nan=False))
        return 0
    if args.extract_component_mapping:
        allowed = {
            'extract_component_mapping',
            'expected_components_sha256',
            'expected_source_sha256',
            'out',
            'max_rows',
        }
        if any(value is not None and value is not False for key, value in vars(args).items() if key not in allowed):
            raise ValueError('Retained mapping extraction is separate from conversion/inspection modes')
        from map_world_collision_target import MAX_BYTES, MAX_METADATA, PROFILE

        source = Path(args.extract_component_mapping)
        pin = args.expected_components_sha256
        if not isinstance(pin, str) or len(pin) != 64 or any(c not in '0123456789abcdef' for c in pin):
            raise ValueError('Independent component SHA256 required')
        if not source.is_file() or not 12 <= source.stat().st_size <= MAX_BYTES + MAX_METADATA + 12:
            raise ValueError('Retained component extent exceeds budget')
        digest = hashlib.sha256()
        with source.open('rb') as stream:
            header = stream.read(12)
            digest.update(header)
            if header[:8] != b'RSWCT01\0':
                raise ValueError('Invalid retained component header')
            size = struct.unpack_from('<I', header, 8)[0]
            if not 1 <= size <= MAX_METADATA or size > source.stat().st_size - 12:
                raise ValueError('Invalid retained component metadata extent')
            metadata = stream.read(size)
            digest.update(metadata)
            while block := stream.read(1024 * 1024):
                digest.update(block)
        if digest.hexdigest() != pin:
            raise ValueError('Retained component differs from independently pinned artifact')
        manifest = json.loads(metadata)
        if (
            manifest.get('schema') != 'resource-world-collision-components-v1'
            or manifest.get('profile') != PROFILE
            or not isinstance(manifest.get('mapping'), dict)
        ):
            raise ValueError('Retained component metadata profile invalid')
        if args.expected_source_sha256 and manifest.get('source_sha256') != args.expected_source_sha256:
            raise ValueError('Retained component source identity differs from expected map')
        _exclusive(args.out, _json_bytes(manifest['mapping']))
        print(
            json.dumps(
                dict(
                    passed=True,
                    mapping=str(Path(args.out).resolve()),
                    component_sha256=pin,
                    source_sha256=manifest.get('source_sha256'),
                    mapped_surfaces=len(manifest['mapping'].get('surfaces', [])),
                    scope='Exact retained metadata only; full source/native component validation remains required',
                )
            )
        )
        return 0
    if not args.scene_from_ir and (
        args.brush_analysis
        or args.partition_internal_source_surface is not None
        or args.experimental_brush_components
        or args.validate_brush_components
        or args.world_brush_components
        or args.brush_index
        or args.convex_edge_cleanup
        or args.convex_edge_fallback
        or args.brush_plane_policy
        or args.batch_world_triangles
        or args.triangle_batch_analysis
    ):
        raise ValueError('Brush analysis requires independently pinned source Scene input')
    if args.native_world_folder:
        if any(
            value is not None and value is not False
            for key, value in vars(args).items()
            if key not in ('native_world_folder', 'max_rows', 'out')
        ):
            raise ValueError(
                'Choose source recovery or target native world inspection, not conflicting output/identity policies'
            )
        from map_native_world_collision_inspect import inspect_world_folder

        report = inspect_world_folder(args.native_world_folder, args.max_rows)
        _exclusive(args.out, _json_bytes(report))
        print(
            json.dumps(
                dict(
                    passed=True,
                    report=str(Path(args.out).resolve()),
                    instance_leaf_count=report['instance_leaf_count'],
                    engine_ready=False,
                )
            )
        )
        return 0
    if args.scene_from_ir:
        if (
            args.input
            or args.ir_output
            or args.scene_output
            or not args.expected_source_sha256
            or not args.expected_ir_sha256
        ):
            raise ValueError('Scene-from-IR requires both independent SHA pins and no second input/output mode')
        from map_world_collision_scene import load_source_scene_ir

        scene = load_source_scene_ir(args.scene_from_ir, args.expected_source_sha256, args.expected_ir_sha256)
        if prepare_mapping is not None:
            prepare_mapping(scene)
        manifest = scene.summary()
        manifest['source_ir'] = dict(path=str(Path(args.scene_from_ir).resolve()), sha256=args.expected_ir_sha256)
        resolved_instances = None
        instance_options = bool(
            args.instance_serialization
            or args.instance_model_bindings
            or args.canonical_sprp
            or args.allow_unverified_instance_bounds
        )
        if instance_options:
            if not args.instance_serialization or not args.instance_model_bindings or not args.canonical_sprp:
                raise ValueError(
                    'Instance resolution requires serialization, converter bindings and actual canonical sprp bytes'
                )
            from map_world_collision_props import resolve_instance_bindings
            from dataclasses import asdict

            path = Path(args.canonical_sprp)
            if path.stat().st_size > 0x7FFFFFFF:
                raise ValueError('Canonical static-prop byte budget exceeded')
            resolved_instances = resolve_instance_bindings(
                scene,
                args.instance_serialization,
                args.instance_model_bindings,
                path.read_bytes(),
                allow_unverified_bounds=args.allow_unverified_instance_bounds,
            )
            manifest['resolved_instance_bindings'] = asdict(resolved_instances)
        if args.source_surface_names_output:
            names_path = Path(args.source_surface_names_output).resolve()
            if names_path == Path(args.out).resolve() or names_path.exists() or Path(args.out).exists():
                raise ValueError('Surface names/report must be distinct fresh artifacts')
            _exclusive(names_path, _json_bytes([surface.material_name for surface in scene.surfaces]))
        deriving = bool(
            args.surface_export_manifest or args.target_surface_catalog or args.target_surface_flags is not None
        )
        if deriving and (
            args.surface_mapping
            or not args.surface_export_manifest
            or not args.target_surface_catalog
            or args.target_surface_flags is None
        ):
            raise ValueError('Choose supplied mapping or native export/catalog/explicit flags derivation')
        if args.experimental_target_components and args.validate_target_components:
            raise ValueError('Choose component emission or persisted validation')
        target_path = args.experimental_target_components or args.validate_target_components
        brush_path = args.experimental_brush_components or args.validate_brush_components
        if args.experimental_brush_components and args.validate_brush_components:
            raise ValueError('Choose brush component encoding or persisted validation')
        world_path = args.experimental_world_packet or args.validate_world_packet
        if args.experimental_world_packet and args.validate_world_packet:
            raise ValueError('Choose world packet emission or persisted validation')
        if args.world_brush_components and not world_path:
            raise ValueError('World brush components require an explicit world packet route')
        if args.batch_world_triangles and not world_path:
            raise ValueError('Native world batching requires a world packet route')
        if args.triangle_batch_analysis and (not target_path or world_path):
            raise ValueError('Triangle batch measurement requires source components and no world packet')
        world_options = bool(
            world_path
            or args.world_binding_base
            or args.world_binding_name_map
            or args.allow_partial_world_analysis
            or args.contiguous_world_floats
        )
        if world_options and (
            not world_path or not args.world_binding_base or not args.world_binding_name_map or not target_path
        ):
            raise ValueError('World packet requires components, actual BSP base and explicit material-name offset map')
        if args.brush_analysis and (target_path or world_options):
            raise ValueError('Brush analysis is separate from component/packet publication')
        if brush_path and (target_path or world_options or args.brush_analysis):
            raise ValueError('Brush component route is separate from triangle/instance packets and capability reports')
        if args.brush_index and not args.brush_analysis:
            raise ValueError('Source brush selection requires capability analysis')
        if args.convex_edge_cleanup and not (args.brush_analysis or brush_path):
            raise ValueError('Explicit edge cleanup requires a brush component/analysis route')
        if args.convex_edge_fallback and not brush_path:
            raise ValueError('Edge-cleanup fallback requires a native brush component route')
        if args.brush_plane_policy and not (args.brush_analysis or brush_path):
            raise ValueError('Source brush plane policy requires an explicit brush route')
        if args.partition_internal_source_surface is not None and not (args.brush_analysis or brush_path):
            raise ValueError('Convex partition requires explicit brush component/analysis route')
        if args.convex_position_tolerance is not None and not (target_path or args.brush_analysis or brush_path):
            raise ValueError('Convex tolerance applies only to explicit experimental native components')
        if bool(target_path or args.brush_analysis or brush_path) != bool(args.surface_mapping or deriving):
            raise ValueError('Experimental components require explicit or derived native surface mapping')
        if target_path or args.brush_analysis or brush_path:
            from map_world_collision_target import (
                encode_components,
                validate_components,
                derive_surface_mapping,
                MAX_BYTES,
                MAX_METADATA,
            )

            if deriving:
                mapping = derive_surface_mapping(
                    scene, args.surface_export_manifest, args.target_surface_catalog, args.target_surface_flags
                )
            else:
                mapping_path = Path(args.surface_mapping)
                if mapping_path.stat().st_size > MAX_METADATA:
                    raise ValueError('Physical surface mapping exceeds byte budget')
                mapping = json.loads(mapping_path.read_text(encoding='utf8'))
            if args.convex_position_tolerance is not None:
                value = args.convex_position_tolerance
                if not math.isfinite(value) or not 0 <= value <= 1:
                    raise ValueError('Convex position tolerance must be within 0..1 source units')
                mapping['convex_position_tolerance'] = value
            if args.partition_internal_source_surface is not None:
                mapping['convex_partition_internal_source_surface'] = args.partition_internal_source_surface
            if args.convex_edge_cleanup:
                mapping['convex_edge_cleanup'] = True
            if args.convex_edge_fallback:
                mapping['convex_edge_cleanup_fallback'] = True
            if args.brush_plane_policy:
                mapping['source_brush_plane_policy'] = args.brush_plane_policy
            if brush_path:
                from map_world_collision_brushes import (
                    encode_brush_components,
                    validate_brush_components,
                    MAX_PAYLOAD,
                    MAX_METADATA,
                )

                destination = Path(brush_path).resolve()
                if (
                    destination == Path(args.out).resolve()
                    or Path(args.out).exists()
                    or (args.experimental_brush_components and destination.exists())
                ):
                    raise ValueError('Brush component/report destinations must be distinct fresh files')
                if args.validate_brush_components:
                    if destination.stat().st_size > MAX_PAYLOAD + MAX_METADATA + 12:
                        raise ValueError('Native brush component byte budget exceeded')
                    encoded = mapped_input(destination)
                else:
                    encoded = encode_brush_components(scene, mapping)
                result = validate_brush_components(encoded, scene, mapping)
                if args.experimental_brush_components:
                    _exclusive(destination, encoded)
                manifest['experimental_brush_components'] = dict(
                    path=str(destination),
                    sha256=hashlib.sha256(encoded).hexdigest(),
                    native_brush_bindings=len(result['components']),
                    native_pieces=sum(len(row['pieces']) for row in result['components']),
                    blocked_brush_bindings=len(result['blocked_bindings']),
                    independently_validated=True,
                    engine_ready=False,
                )
                _exclusive(args.out, _json_bytes(manifest))
                print(json.dumps(dict(passed=True, brush_components=str(destination), engine_ready=False)))
                return 0
            if args.brush_analysis:
                from map_world_collision_target import analyze_brush_components

                manifest['brush_analysis'] = analyze_brush_components(scene, mapping, args.brush_index)
                _exclusive(args.out, _json_bytes(manifest))
                print(json.dumps(dict(passed=True, brush_analysis=str(Path(args.out).resolve()), engine_ready=False)))
                return 0
            paths = [Path(args.out).resolve(), Path(target_path).resolve()]
            if len(set(paths)) != 2 or paths[0].exists() or (args.experimental_target_components and paths[1].exists()):
                raise ValueError('Component/report destinations must be distinct fresh files')
            if args.validate_target_components:
                if paths[1].stat().st_size > MAX_BYTES + MAX_METADATA + 12:
                    raise ValueError('Persisted component byte budget exceeded')
                encoded = mapped_input(paths[1])
            else:
                encoded = encode_components(scene, mapping)
            # World encoding independently validates all components and returns
            # that exact receipt. Standalone and persisted inputs still validate here.
            receipt = {} if args.experimental_world_packet else validate_components(encoded, scene, mapping)
            if args.triangle_batch_analysis:
                from map_world_collision_batch import measure_batching

                manifest['triangle_batch_analysis'] = measure_batching(scene, encoded, receipt)
            if world_path:
                from map_world_collision_bsp import (
                    load_binding_base,
                    encode_world_collision_packet,
                    validate_world_collision_packet,
                )

                packet_path = Path(world_path).resolve()
                if (args.experimental_world_packet and packet_path.exists()) or packet_path in paths:
                    raise ValueError('World packet must be a distinct fresh artifact')
                base = load_binding_base(args.world_binding_base, args.world_binding_name_map)
                world_brushes = None
                if args.world_brush_components:
                    from map_world_collision_brushes import (
                        MAX_PAYLOAD as BRUSH_MAX_PAYLOAD,
                        MAX_METADATA as BRUSH_MAX_METADATA,
                    )

                    brush_source = Path(args.world_brush_components)
                    if brush_source.stat().st_size > BRUSH_MAX_PAYLOAD + BRUSH_MAX_METADATA + 12:
                        raise ValueError('World brush source component byte budget exceeded')
                    world_brushes = mapped_input(brush_source)
                if args.validate_world_packet:
                    if packet_path.stat().st_size > MAX_BYTES + MAX_METADATA + 12:
                        raise ValueError('Persisted world packet exceeds byte budget')
                    packet = mapped_input(packet_path)
                else:
                    packet = encode_world_collision_packet(
                        encoded,
                        scene,
                        mapping,
                        **base,
                        validated_receipt_out=receipt,
                        allow_partial=args.allow_partial_world_analysis,
                        compact_float_vertices=args.contiguous_world_floats,
                        instance_bindings=resolved_instances,
                        brush_components=world_brushes,
                        batch_triangles=args.batch_world_triangles,
                    )
                world_receipt = validate_world_collision_packet(
                    packet,
                    scene,
                    mapping,
                    **base,
                    component_bytes=encoded,
                    instance_bindings=resolved_instances,
                    brush_components=world_brushes,
                )
                if world_receipt['blocked_bindings'] and not args.allow_partial_world_analysis:
                    raise ValueError('Partial world packet is analysis-only; explicit policy required')
                if args.experimental_world_packet:
                    _exclusive(packet_path, packet)
                manifest['experimental_world_packet'] = dict(
                    path=str(packet_path),
                    sha256=hashlib.sha256(packet).hexdigest(),
                    native_bindings=len(world_receipt['binding_receipts']),
                    native_instances=len(world_receipt.get('instance_receipts', [])),
                    native_convex_pieces=len(world_receipt.get('brush_receipts', [])),
                    blocked_bindings=len(world_receipt['blocked_bindings']),
                    sections=world_receipt['sections'],
                    model_patch=world_receipt['model_patch'],
                    independently_validated=True,
                    engine_ready=False,
                )
            if args.experimental_target_components:
                _exclusive(args.experimental_target_components, encoded)
            manifest['experimental_target_components'] = dict(
                path=str(paths[1]),
                sha256=hashlib.sha256(encoded).hexdigest(),
                native_components=len(receipt['components']),
                physical_triangles=sum(r['triangles'] for r in receipt['components']),
                blocked_bindings=len(receipt['blocked_bindings']),
                blocked_by_kind={str(k): sum(r['kind'] == k for r in receipt['blocked_bindings']) for k in (0, 2, 3)},
                blocked_reasons={
                    reason: sum(r['reason'] == reason for r in receipt['blocked_bindings'])
                    for reason in sorted({r['reason'] for r in receipt['blocked_bindings']})
                },
                mapped_surfaces=len(mapping['surfaces']),
                unresolved_surfaces=mapping.get('unresolved_surfaces', []),
                independently_validated=True,
                engine_ready=False,
            )
        _exclusive(args.out, _json_bytes(manifest))
        print(
            json.dumps(
                dict(
                    passed=True,
                    physical_scene=str(Path(args.out).resolve()),
                    source_shape_bindings=len(scene.bindings),
                    engine_ready=False,
                )
            )
        )
        return 0
    if (
        not args.input
        or args.expected_source_sha256
        or args.expected_ir_sha256
        or args.source_surface_names_output
        or args.experimental_target_components
        or args.validate_target_components
        or args.surface_mapping
        or args.surface_export_manifest
        or args.target_surface_catalog
        or args.target_surface_flags is not None
        or args.convex_position_tolerance is not None
        or args.experimental_world_packet
        or args.validate_world_packet
        or args.world_binding_base
        or args.world_binding_name_map
        or args.allow_partial_world_analysis
        or args.contiguous_world_floats
        or args.instance_serialization
        or args.instance_model_bindings
        or args.canonical_sprp
        or args.allow_unverified_instance_bounds
    ):
        raise ValueError('Choose --input BSP or --scene-from-ir with independent hashes')
    if args.scene_output and not args.ir_output:
        raise ValueError('Typed physical-scene manifest requires a pinned neutral IR artifact')
    paths = [Path(args.out).resolve()]
    if args.ir_output:
        paths.append(Path(args.ir_output).resolve())
    if args.scene_output:
        paths.append(Path(args.scene_output).resolve())
    if len(set(paths)) != len(paths) or any(p.exists() for p in paths):
        raise ValueError('Evidence/neutral IR destinations must be distinct fresh files')
    report, tables = inspect_collision(args.input, args.max_rows)
    if args.ir_output:
        data = encode_ir(report, tables)
        _, readback = decode_ir(data)
        if readback != tables:
            raise ValueError('Neutral collision IR did not preserve source tables')
        _exclusive(args.ir_output, data)
        report['neutral_ir'] = dict(
            path=str(Path(args.ir_output).resolve()), bytes=len(data), sha256=hashlib.sha256(data).hexdigest()
        )
    if args.scene_output:
        from map_world_collision_scene import build_source_scene

        scene = build_source_scene(report['source_sha256'], tables).summary()
        scene['source_ir'] = report['neutral_ir']
        _exclusive(args.scene_output, _json_bytes(scene))
        report['physical_scene'] = dict(
            path=str(Path(args.scene_output).resolve()),
            engine_ready=False,
            source_shape_bindings=scene['source_shape_bindings'],
        )
    _exclusive(args.out, _json_bytes(report))
    print(
        json.dumps(
            dict(
                passed=True,
                report=str(Path(args.out).resolve()),
                source_sha256=report['source_sha256'],
                resolved_for_target=False,
                neutral_ir=report.get('neutral_ir'),
            )
        )
    )
    return 0
