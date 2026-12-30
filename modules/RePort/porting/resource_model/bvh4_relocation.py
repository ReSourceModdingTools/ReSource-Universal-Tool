"""Original typed BVH4 reachability reader and bounded 12.1-to-S3 relocation."""

from dataclasses import dataclass
import math
import struct

from .binary import Reader, FormatError


def _decoded(value, scale, origin):
    try:
        product = struct.unpack('<f', struct.pack('<f', (value << 16) * scale))[0]
        result = struct.unpack('<f', struct.pack('<f', product + origin))[0]
    except (OverflowError, struct.error) as error:
        raise FormatError('BVH4 native float32 decode overflows') from error
    if not math.isfinite(result):
        raise FormatError('BVH4 native float32 decode is nonfinite')
    return result


@dataclass
class BVH4Read:
    offset: int
    extent: int
    groups: list
    surfaces: list
    contents: list
    report: dict
    second_surfaces: list  # (offset, record) of the polygon batches that use the second surface id of their record


def read_bvh4(data, *, offset, profile):
    if profile not in ('s3', 'apex12.1'):
        raise FormatError('Explicit shared BVH4 profile is required')
    r = Reader(data)
    r.range(offset, 16)
    masks, props, names, count = r.unpack('<4i', offset)
    if not 1 <= count <= 32767:
        raise FormatError('BVH4 group count exceeds admitted profile')
    stride = 32 if profile == 's3' else 40
    header = 16 + count * stride
    r.range(offset, header)
    extent = header
    geometry_phase = False
    geometry_spans = []

    def span(at, size):
        nonlocal extent
        if at < header:
            raise FormatError('BVH4 payload overlaps its group headers')
        r.range(offset + at, size)
        extent = max(extent, at + size)
        if geometry_phase and size:
            geometry_spans.append((at, at + size))
        if extent > 128 * 1024**2:
            raise FormatError('BVH4 reachable block exceeds its 128MiB budget')

    groups = []
    starts = {masks, props, names}
    used_surfaces = set()
    used_masks = set()
    primitive_counts = {}
    for i in range(count):
        p = offset + 16 + i * stride
        flags, node, vertex, leaf = r.unpack('<4i', p)
        surface_rows = None
        if profile == 'apex12.1':
            # A table of 4 bytes per surface (2 surface ids, flags) for every skin of the model.
            rows_at, variants, per_variant, reserved = r.unpack('<i2BH', p + 16)
            if reserved:
                raise FormatError('BVH4 group padding is nonzero')
            if variants and per_variant:
                if rows_at < header or rows_at % 4:
                    raise FormatError('BVH4 group surface table base is invalid')
                starts.add(rows_at)
                span(rows_at, variants * per_variant * 4)
                surface_rows = [
                    [r.unpack('<2BH', offset + rows_at + (v * per_variant + j) * 4) for j in range(per_variant)]
                    for v in range(variants)
                ]
        transform = r.unpack('<4f', p + (16 if stride == 32 else 24))
        if not all(math.isfinite(v) for v in transform) or transform[3] <= 0:
            raise FormatError('BVH4 group transform is nonfinite or nonpositive')
        if any(v < header or v % 4 for v in (node, vertex, leaf)) or vertex > leaf:
            raise FormatError('BVH4 group stream bases are invalid or noncanonical')
        if node % 16:
            raise FormatError('BVH4 native SIMD node base is not aligned to 16 bytes')
        if any(p in (masks, props, names) for p in (node, vertex, leaf)):
            raise FormatError('BVH4 geometry and metadata stream bases alias')
        starts.update((node, vertex, leaf))
        span(vertex, leaf - vertex)
        if leaf > vertex:
            geometry_spans.append((vertex, leaf))
        groups.append(
            {
                'flags': flags,
                'node': node,
                'vertex': vertex,
                'leaf': leaf,
                'surface_rows': surface_rows,
                'transform': transform,
                'raw_transform': r.slice(p + (16 if stride == 32 else 24), 16),
            }
        )
    for p in (masks, props, names):
        if p < header or p % 4:
            raise FormatError('BVH4 global table base is invalid')
    if len({masks, props, names}) != 3:
        raise FormatError('BVH4 metadata table bases alias')

    def table_end(start):
        following = [v for v in starts if v > start]
        if not following:
            raise FormatError('BVH4 global table extent is not owned by a following stream')
        return min(following)

    props_end = table_end(props)
    masks_end = table_end(masks)
    if (props_end - props) % 8 or (masks_end - masks) % 4:
        raise FormatError('BVH4 metadata table extents do not match record widths')
    if names < max(props_end, masks_end):
        raise FormatError('BVH4 surface names precede the metadata tables')
    surface_count = (props_end - props) // 8
    mask_count = (masks_end - masks) // 4
    if not 1 <= surface_count <= 4096 or not 1 <= mask_count <= 256:
        raise FormatError('BVH4 surface/contents table count exceeds admitted profile')
    span(props, surface_count * 8)
    span(masks, mask_count * 4)
    contents = list(r.unpack('<' + 'I' * mask_count, offset + masks))
    surfaces = []
    for i in range(surface_count):
        flags, identity, cm, delta = r.unpack('<hBBi', offset + props + i * 8)
        if cm >= mask_count:
            raise FormatError('BVH4 surface references a missing contents mask')
        if delta < 0:
            raise FormatError('Backward BVH4 surface names require unverified external ownership')
        at = names + delta
        if at < header:
            raise FormatError('BVH4 surface name is outside the owned collision block')
        name = r.cstring(offset + at, maximum=4096, encoding='ascii').encode('ascii')
        span(at, len(name) + 1)
        surfaces.append(
            {'flags': flags, 'surface_id': identity, 'contents_index': cm, 'name': name, 'record_offset': props + i * 8}
        )
    visited_nodes = 0
    visited_leaves = 0
    second_surfaces = []
    geometry_phase = True
    for group in groups:
        nodes = {}
        leaves = {}
        styles = set()
        vertices = 0

        def poly(at, quad=False, local_count=None):
            nonlocal vertices
            span(at, 4)
            word = r.u32(offset + at)
            surface = word & 4095
            if profile == 'apex12.1':  # 11 bits of record, 1 bit for which of its 2 surface ids
                if surface & 2048:
                    second_surfaces.append((at, surface & 2047))
                surface &= 2047
            if surface >= surface_count:
                raise FormatError('BVH4 primitive surface exceeds its table')
            used_surfaces.add(surface)
            n = ((word >> 12) & 15) + 1
            span(at + 4, n * 4)
            accumulator = (word >> 16) << 10
            for j in range(n):
                bits = r.u32(offset + at + 4 + j * 4)
                accumulator += bits & (1023 if quad else 2047)
                b = accumulator + 1 + ((bits >> (10 if quad else 11)) & 511)
                c = accumulator + 1 + ((bits >> (19 if quad else 20)) & 511)
                largest = max(accumulator, b, c)
                if local_count is not None:
                    if largest >= local_count:
                        raise FormatError('BVH4 hull primitive exceeds its local vertex table')
                else:
                    vertices = max(vertices, largest + 1)
            return at + 4 + n * 4

        def primitive(kind, index, depth=0):
            nonlocal visited_leaves
            if depth > 32:
                raise FormatError('BVH4 leaf array nesting exceeds its limit')
            key = (kind, index)
            if key in leaves:
                return leaves[key]
            leaves[key] = None
            visited_leaves += 1
            if visited_leaves > 1000000:
                raise FormatError('BVH4 reachable leaf count exceeds its limit')
            at = group['leaf'] + index * 4
            if kind in (4, 5, 6, 7):
                styles.add(12 if kind in (4, 6) else 6)
                end = poly(at, kind in (6, 7))
                primitive_counts[kind] = primitive_counts.get(kind, 0) + 1
                leaves[key] = end
                return end
            if kind == 8:
                span(at, 20)
                nv, nf, nt, nq = r.unpack('<4B', offset + at)
                if not 4 <= nv <= 255 or not 4 <= nf <= 255 or not nt + nq:
                    raise FormatError('BVH4 hull counts are outside the verified profile')
                transform = r.unpack('<4f', offset + at + 4)
                if not all(math.isfinite(v) for v in transform) or transform[3] <= 0:
                    raise FormatError('BVH4 hull transform is invalid')
                span(at + 20, nv * 6 + nf * 3)
                for j in range(nv):
                    point = r.unpack('<3h', offset + at + 20 + j * 6)
                    for axis, value in enumerate(point):
                        _decoded(value, transform[3], transform[axis])
                for j in range(nf):
                    face = r.unpack('<3B', offset + at + 20 + nv * 6 + j * 3)
                    if len(set(face)) != 3 or max(face) >= nv:
                        raise FormatError('BVH4 hull representative face is invalid')
                end = (at + 20 + nv * 6 + nf * 3 + 3) & ~3
                for j in range(nt + nq):
                    end = poly(end, j >= nt, local_count=nv)
                primitive_counts[8] = primitive_counts.get(8, 0) + 1
                leaves[key] = end
                return end
            if kind == 3:
                span(at, 4)
                n = r.i32(offset + at)
                if not 1 <= n <= 4096:
                    raise FormatError('BVH4 leaf array count exceeds its limit')
                span(at + 4, n * 4)
                cursor = index + n + 1
                for j in range(n):
                    cm, typ, length = r.unpack('<BBH', offset + at + 4 + j * 4)
                    if cm >= mask_count or not length or typ not in (4, 5, 6, 7, 8):
                        raise FormatError('BVH4 leaf array descriptor requires an unsupported query schema')
                    used_masks.add(cm)
                    span(group['leaf'] + cursor * 4, length * 4)
                    end = primitive(typ, cursor, depth + 1)
                    if end is not None and end > group['leaf'] + (cursor + length) * 4:
                        raise FormatError('BVH4 subleaf exceeds its declared DWORD extent')
                    cursor += length
                end = group['leaf'] + cursor * 4
                leaves[key] = end
                return end
            raise FormatError('Unsupported BVH4 primitive type ' + str(kind))

        stack = [(0, False)]
        while stack:
            index, leaving = stack.pop()
            if leaving:
                nodes[index] = 2
                continue
            if nodes.get(index) == 1:
                raise FormatError('BVH4 node graph contains a cycle')
            if nodes.get(index) == 2:
                continue
            nodes[index] = 1
            visited_nodes += 1
            if visited_nodes > 1000000:
                raise FormatError('BVH4 reachable node count exceeds its limit')
            at = group['node'] + index * 64
            span(at, 64)
            w0, w1, w2, w3 = r.unpack('<4I', offset + at + 48)
            cm = w0 & 255
            if cm >= mask_count:
                raise FormatError('BVH4 node references missing contents')
            used_masks.add(cm)
            indices = (w0 >> 8, w1 >> 8, w2 >> 8, w3 >> 8)
            kinds = (w2 & 15, (w2 >> 4) & 15, w3 & 15, (w3 >> 4) & 15)
            stack.append((index, True))
            for slot in reversed(range(4)):
                child, kind = indices[slot], kinds[slot]
                if kind == 1:
                    continue
                for axis in range(3):
                    lo = r.i16(offset + at + axis * 16 + slot * 2)
                    hi = r.i16(offset + at + axis * 16 + 8 + slot * 2)
                    if lo > hi:
                        raise FormatError('BVH4 active child has reversed node bounds')
                    _decoded(lo, group['transform'][3], group['transform'][axis])
                    _decoded(hi, group['transform'][3], group['transform'][axis])
                if kind == 0:
                    stack.append((child, False))
                else:
                    primitive(kind, child)
        if len(styles) > 1:
            raise FormatError('Mixed packed/float BVH4 global vertex interpretation is not admitted')
        if styles:
            width = next(iter(styles))
            if vertices * width > group['leaf'] - group['vertex']:
                raise FormatError('BVH4 primitive vertex index exceeds its global vertex buffer')
            if width == 12:
                for i in range(vertices):
                    if not all(math.isfinite(v) for v in r.unpack('<3f', offset + group['vertex'] + i * 12)):
                        raise FormatError('Nonfinite BVH4 float vertex')
            else:
                for i in range(vertices):
                    point = r.unpack('<3h', offset + group['vertex'] + i * 6)
                    for axis, value in enumerate(point):
                        _decoded(value, group['transform'][3], group['transform'][axis])
        group['reachable_nodes'] = len(nodes)
        group['reachable_leaves'] = len(leaves)
    if any(start < props_end and props < end for start, end in geometry_spans):
        raise FormatError('BVH4 mutable surface records overlap native query geometry')
    return BVH4Read(
        offset,
        extent,
        groups,
        surfaces,
        contents,
        {
            'profile': profile,
            'groups': count,
            'reachable_nodes': visited_nodes,
            'reachable_leaves': visited_leaves,
            'primitive_counts': primitive_counts,
            'source_extent': extent,
            'surface_records': surface_count,
            'contents_records': mask_count,
            'surface_indices_used': sorted(used_surfaces),
        },
        second_surfaces,
    )


def _surface_ids(parsed):
    """(both surface ids and the flags of every record, what S3 has no place for) from the tables of the groups.

    The byte a S3 record holds its surface id in is the row of the record in those tables."""
    tables = [group['surface_rows'] for group in parsed.groups if group['surface_rows']]
    if any(table != tables[0] for table in tables):
        raise FormatError('BVH4 groups have different surface tables; S3 has 1 table for all groups')
    if not tables:
        return [(0, 0, surface['flags']) for surface in parsed.surfaces], {'variants': 0, 'variants_left_out': 0}
    first = tables[0][0]
    if any(surface['surface_id'] >= len(first) for surface in parsed.surfaces):
        raise FormatError('BVH4 surface record exceeds the surface table of its group')
    return [first[surface['surface_id']] for surface in parsed.surfaces], {
        'variants': len(tables[0]),
        'variants_left_out': sum(variant != first for variant in tables[0][1:]),
    }


def relocate_bvh4_121(data, *, surface_mapping=None):
    """Return S3 block, selectors, target bone-group integers and evidence report."""
    r = Reader(data)
    r.range(0, 520)
    if r.slice(0, 4) != b'IDST' or r.i32(4) != 54:
        raise FormatError('Explicit 12.1 studio input required')
    length = r.i32(80)
    if not 520 <= length <= r.size:
        raise FormatError('12.1 model length is outside input')
    owner = r.data[:length]
    r = Reader(owner)
    base = r.i32(504)
    if base <= 0:
        raise FormatError('12.1 model has no active BVH4 block')
    parsed = read_bvh4(owner, offset=base, profile='apex12.1')
    count = len(parsed.groups)
    selectors = r.unpack('<2h', 508)
    if any(value < -1 or value >= count for value in selectors):
        raise FormatError('BVH4 selector exceeds its group table')
    n, bones = r.unpack('<2i', 160)
    if not 0 <= n <= 256:
        raise FormatError('12.1 source bone count exceeds its profile')
    r.range(bones, n * 180)
    bindings = []
    for i in range(n):
        at = bones + i * 180
        value = r.i32(at + 176)
        value = -1 if value == 255 else value  # a file may set only the first byte
        if not -1 <= value < count:
            raise FormatError('12.1 bone collision index exceeds BVH4 groups')
        bindings.append(value)
    if surface_mapping is not None and not isinstance(surface_mapping, dict):
        raise FormatError('Explicit target BVH4 surface metadata mapping required')
    out = bytearray(r.slice(base, parsed.extent))
    out[16 : 16 + 40 * count] = bytes(40 * count)
    for i, group in enumerate(parsed.groups):
        at = 16 + i * 32
        struct.pack_into('<4i', out, at, group['flags'], group['node'], group['vertex'], group['leaf'])
        out[at + 16 : at + 32] = group['raw_transform']
    surface_ids, tables = _surface_ids(parsed)
    if surface_mapping is not None:
        names = {surface['name'].decode('ascii') for surface in parsed.surfaces}
        if set(surface_mapping) != names:
            raise FormatError('Missing, unused or excess BVH4 surface mappings')
        surface_ids = []
        for surface in parsed.surfaces:
            policy = surface_mapping[surface['name'].decode('ascii')]
            if not isinstance(policy, dict) or set(policy) != {'surface_id', 'flags'}:
                raise FormatError('Missing explicit target BVH4 surface mapping: ' + surface['name'].decode('ascii'))
            identity, flags = policy['surface_id'], policy['flags']
            if type(identity) is not int or not 0 <= identity < 128 or type(flags) is not int:
                raise FormatError('BVH4 target surface ID/flags is outside the preserving profile')
            if flags != surface['flags']:
                raise FormatError('BVH4 target surface ID/flags is outside the preserving profile')
            surface_ids.append((identity, identity, flags))
    # S3 has 1 id in a record, so a record whose polygons also use its second id becomes 2 records. The tables that
    # grow go behind the trees, which stay where they are.
    records = [(first, flags, surface) for (first, _, flags), surface in zip(surface_ids, parsed.surfaces)]
    second = {}
    for at, index in parsed.second_surfaces:
        first, other, flags = surface_ids[index]
        if index not in second:
            second[index] = index
            if other != first:
                second[index] = len(records)
                records.append((other, flags, parsed.surfaces[index]))
        word = struct.unpack_from('<I', out, at)[0]
        struct.pack_into('<I', out, at, word & ~4095 | second[index])
    if len(records) > 4096:
        raise FormatError('BVH4 surface records exceed the 12 bits a polygon has for them')
    out += bytes(-len(out) % 16)
    texts = bytearray()
    places = {}
    props = len(out)
    for identity, flags, surface in records:
        if surface['name'] not in places:
            places[surface['name']] = len(texts)
            texts += surface['name'] + b'\0'
        out += struct.pack('<HBBi', flags & 0xFFFF, identity, surface['contents_index'], places[surface['name']])
    masks = len(out)
    out += struct.pack(f'<{len(parsed.contents)}I', *parsed.contents)
    struct.pack_into('<3i', out, 0, masks, props, len(out))
    out += texts
    checked = read_bvh4(out, offset=0, profile='s3')
    if checked.report['primitive_counts'] != parsed.report['primitive_counts']:
        raise FormatError('BVH4 relocation changed reachable primitive ownership')
    report = {
        **parsed.report,
        'target_profile': 'S3 BVH4',
        'target_extent': len(out),
        'group_headers': '40 to 32 bytes; freed bytes retained as padding to preserve stream alignment',
        'primitive_payloads_preserved': True,
        'target_surface_mapping': surface_mapping,
        'surface_tables': tables,
        'source_bvh_offset': base,
        'selectors': list(selectors),
        'bone_group_indices': bindings,
        'required_output_alignment': 64,
        'native_layout_validation': 'independent bounded reader reparse',
        'runtime_validation': 'not performed',
    }
    return bytes(out), selectors, tuple(bindings), report
