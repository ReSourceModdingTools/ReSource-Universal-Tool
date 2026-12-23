"""Original independent S3 world type4 collision stream binder.

Unwraps validated native components into the measured BSP-owned streams. It
does not install a model BVH table as a world lump. Partial packets are inert
analysis artifacts; complete publication remains blocked by missing bindings.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import rut_paths
import hashlib
import json
import math
import struct
import mmap
import sys
from pathlib import Path

from map_world_collision_target import validate_components, MAX_BYTES, MAX_METADATA

SCHEMA = 'resource-s3-world-collision-packet-v1'
PROFILE = 's3-bsp47-independent-type4-experimental-v1'
INSTANCE_PROFILE = 's3-bsp47-independent-type4-instances-experimental-v1'
BRUSH_PROFILE = 's3-bsp47-independent-type4-convex-instances-experimental-v1'
BATCH_PROFILE = 's3-bsp47-independent-batched-convex-instances-experimental-v1'


def _packet_sections():
    # Owned lump streams, their order and operations come from the rBSP format
    # profile (formats/profiles/formats/rbsp47.json: world_collision_packet).
    profile = json.loads(
        (Path(__file__).resolve().parents[3] / 'formats/profiles/formats/rbsp47.json').read_text(encoding='utf-8')
    )
    packet = profile['world_collision_packet']
    return {
        row['lump']: packet['section_id_format'].format(
            id=profile['lumps'][row['lump']]['id'], operation=row['operation']
        )
        for row in packet['sections']
    }


SECTION = _packet_sections()
IDS = tuple(SECTION.values())
# BVH child/node addresses are stored in the upper 24 bits of a u32 lane.
NODE_ADDRESS_LIMIT = 1 << 24


def prop_leaf(ordinal, solid):
    """Kind 9 leaf word of a static prop, or None for a prop the S3 loader keeps as not solid.

    Bit 31 marks solid 7, which always traces the high detail shape.
    """
    if not 0 <= ordinal < 1 << 24:
        raise ValueError('Static prop index exceeds the 24 bits of a collision leaf')
    if solid not in (1, 2, 6, 7, 8):
        return None
    return struct.pack('<I', ordinal | (solid == 7) << 31)


def _sha(data):
    return hashlib.sha256(data).hexdigest()


def _u32(data, at):
    return struct.unpack_from('<I', data, at)[0]


def _kinds(data, at):
    c, d = struct.unpack_from('<2I', data, at + 56)
    return c & 15, (c >> 4) & 15, d & 15, (d >> 4) & 15


def _union(boxes):
    if len(boxes) == 1:
        return boxes[0]
    (x0, x1), (y0, y1), (z0, z1) = boxes[0]
    for (a, b), (c, d), (e, f) in boxes[1:]:
        if a < x0:
            x0 = a
        if b > x1:
            x1 = b
        if c < y0:
            y0 = c
        if d > y1:
            y1 = d
        if e < z0:
            z0 = e
        if f > z1:
            z1 = f
    return ((x0, x1), (y0, y1), (z0, z1))


def _bound(data, at, lane, scale):
    return tuple(
        (
            struct.unpack_from('<h', data, at + a * 16 + lane * 2)[0] * 65536 * scale,
            struct.unpack_from('<h', data, at + a * 16 + 8 + lane * 2)[0] * 65536 * scale,
        )
        for a in range(3)
    )


def _brush_sources(data, scene, mapping):
    from map_world_collision_brushes import validate_brush_components, MAX_METADATA, MAX_PAYLOAD, MAGIC
    from map_rebuild_collision_provider import decode_convex_leaf

    if (
        not isinstance(data, (bytes, mmap.mmap))
        or not 12 <= len(data) <= 12 + MAX_METADATA + MAX_PAYLOAD
        or data[:8] != MAGIC
    ):
        raise ValueError('World brush component identity/budget invalid')
    size = _u32(data, 8)
    if not 1 <= size <= MAX_METADATA or size > len(data) - 12:
        raise ValueError('World brush mapping extent invalid')
    brush_mapping = json.loads(data[12 : 12 + size]).get('mapping')
    allowed = {
        'convex_position_tolerance',
        'convex_partition_internal_source_surface',
        'convex_edge_cleanup',
        'convex_edge_cleanup_fallback',
        'source_brush_plane_policy',
    }
    if not isinstance(brush_mapping, dict) or {k: v for k, v in brush_mapping.items() if k not in allowed} != {
        k: v for k, v in mapping.items() if k not in allowed
    }:
        raise ValueError('World brush and triangle physical provider policies differ')
    manifest = validate_brush_components(data, scene, brush_mapping)
    size = _u32(data, 8)
    payload = memoryview(data)[12 + size :]
    pieces = {}
    for row in manifest['components']:
        for part_index, piece in enumerate(row['pieces']):
            native = payload[piece['offset'] : piece['offset'] + piece['bytes']]
            _, node, _, leaf, _, _, _, scale = struct.unpack_from('<4i4f', native, 16)
            decoded = decode_convex_leaf(native, leaf)
            pieces[(row['source_index'], row['contents_index'], part_index)] = dict(
                source=row,
                piece=piece,
                native=native,
                leaf=native[leaf : leaf + decoded['bytes']],
                box=_bound(native, node, 0, scale),
                decoded=decoded,
            )
    return manifest, pieces


def _rebase_convex_leaf(data, property_indices):
    from map_rebuild_collision_provider import decode_convex_leaf

    decoded = decode_convex_leaf(data)
    count, faces, batches, quads = struct.unpack_from('<4B', data)
    at = (20 + count * 6 + faces * 3 + 3) // 4 * 4
    output = bytearray(data)
    # Triangle batches, then parallelogram batches: same header, 1 word per face.
    for _ in range(batches + quads):
        header = _u32(data, at)
        local = header & 4095
        if local >= len(property_indices):
            raise ValueError('World convex local physical property invalid')
        struct.pack_into('<I', output, at, (header & ~4095) | property_indices[local])
        at += 4 + 4 * (((header >> 12) & 15) + 1)
    if at != len(data):
        raise ValueError('World convex inline leaf has unowned tail')
    actual = decode_convex_leaf(output)
    surfaces = ('surface_indices', 'parallelogram_surface_indices')
    if actual.keys() != decoded.keys() or any(
        actual[k] != (tuple(property_indices[i] for i in decoded[k]) if k in surfaces else decoded[k]) for k in decoded
    ):
        raise ValueError('World convex relocation changed inline geometry')
    return bytes(output)


_NODE = struct.Struct('<24h4I')
_TRIANGLE = struct.Struct('<9f')


def _relocate_chunk(items):
    """Rebase independent, validated native node blocks without sharing mutable output."""
    result = []
    for raw, ratio, content, first_node, first_leaf in items:
        block = bytearray(len(raw))
        for index, words in enumerate(_NODE.iter_unpack(raw)):
            a, b, c, d = words[24:]
            kinds = (c & 15, (c >> 4) & 15, d & 15, (d >> 4) & 15)
            meta = [content, 0, c & 255, d & 255]
            bounds = [0] * 24
            for lane, kind in enumerate(kinds):
                address = words[24 + lane] >> 8
                if kind == 0:
                    address += first_node
                elif kind == 4:
                    address += first_leaf
                elif kind != 1:
                    raise ValueError('Unsupported world component primitive kind')
                if address >= NODE_ADDRESS_LIMIT:
                    raise ValueError('World child address exceeds its 24-bit field')
                meta[lane] |= address << 8
                if kind == 1:
                    bounds[lane] = bounds[lane + 8] = bounds[lane + 16] = 1
                    bounds[lane + 4] = bounds[lane + 12] = bounds[lane + 20] = -1
                else:
                    for low in (lane, lane + 8, lane + 16):
                        bounds[low] = math.floor(words[low] * ratio)
                        bounds[low + 4] = math.ceil(words[low + 4] * ratio)
            try:
                _NODE.pack_into(block, index * 64, *bounds, *meta)
            except struct.error as exc:
                raise ValueError('World quantized child bounds overflow') from exc
        result.append((first_node, block))
    return result


def _relocate_components(infos, nodes, quantum):
    # All source and target scales are powers of two. Use the same outward
    # floor/ceil convention as top-level, brush and instance nodes.
    import os
    from universal_resources import pool_workers

    total = sum(info['node_count'] for info in infos if 'nodes' in info)

    def chunks():
        batch = []
        size = 0
        for info in infos:
            if 'nodes' not in info:
                continue
            batch.append(
                (
                    bytes(info['nodes']),
                    info['scale'] * 65536 / quantum,
                    info['content'],
                    info['node_first'],
                    info['leaf_dword_first'],
                )
            )
            size += info['node_count']
            if size >= 8192:
                yield batch
                batch = []
                size = 0
        if batch:
            yield batch

    def write(blocks):
        for start, block in blocks:
            offset = start * 64
            nodes[offset : offset + len(block)] = block

    # Small and standalone calls avoid launching processes. The RUT lease
    # supplies the complete worker budget on large conversions.
    workers = (
        pool_workers(None, (total + 8191) // 8192, worker_mib=96)
        if total >= 65536 and 'RESOURCE_UNIVERSAL_CPU_LIMIT' in os.environ
        else 1
    )
    if workers < 2:
        for chunk in chunks():
            write(_relocate_chunk(chunk))
        return
    from concurrent.futures import ProcessPoolExecutor
    from collections import deque

    if os.name == 'nt':
        workers = min(workers, 61)  # Windows ProcessPoolExecutor limit.
    print(f'[RUT] BSP collision node relocation: {workers} workers, {total} nodes', file=sys.stderr, flush=True)
    with ProcessPoolExecutor(max_workers=workers) as pool:
        pending = deque()
        for chunk in chunks():
            pending.append(pool.submit(_relocate_chunk, chunk))
            if len(pending) >= workers * 2:
                write(pending.popleft().result())
        for future in pending:
            write(future.result())


def encode_world_collision_packet(
    component_bytes,
    scene,
    mapping,
    *,
    render_positions,
    render_properties,
    material_names,
    target_material_name_offsets,
    allow_partial=False,
    compact_float_vertices=False,
    instance_bindings=None,
    static_props=None,
    canonical_static_props=None,
    brush_components=None,
    batch_triangles=False,
    validated_receipt_out=None,
):
    manifest = validate_components(component_bytes, scene, mapping)
    if validated_receipt_out is not None:
        validated_receipt_out.update(manifest)
    if type(allow_partial) is not bool or type(compact_float_vertices) is not bool or type(batch_triangles) is not bool:
        raise ValueError('Explicit boolean partial-analysis/packing policy required')
    blocked = list(manifest['blocked_bindings'])
    instance_map = {}
    brush_manifest = None
    brush_parts = {}
    if brush_components is not None:
        if not allow_partial:
            raise ValueError('Native brush contact/seam parity remains unverified; analysis-only assembly required')
        brush_manifest, brush_parts = _brush_sources(brush_components, scene, mapping)
        blocked = [row for row in blocked if row['kind'] != 0]
        blocked.extend(dict(kind=0, **row) for row in brush_manifest['blocked_bindings'])
    if instance_bindings is not None:
        from map_world_collision_props import WorldInstanceBindings

        if (
            not isinstance(instance_bindings, WorldInstanceBindings)
            or instance_bindings.source_sha256 != scene.source_sha256
            or type(static_props) is not bytes
            or type(canonical_static_props) is not bytes
            or _sha(canonical_static_props) != instance_bindings.canonical_payload_sha256
        ):
            raise ValueError('World instance source/actual sprp payload identity mismatch')
        if not allow_partial:
            raise ValueError('Native EA8/query bounds parity remains unverified; instance packets are analysis-only')
        for instance in instance_bindings.instances:
            if (
                instance.source_ordinal in instance_map
                or not 0 <= instance.target_ordinal < 1 << 24
                or not 0 <= instance.solid <= 255
            ):
                raise ValueError('Ambiguous/unrepresentable native kind9 binding')
            if prop_leaf(instance.target_ordinal, instance.solid) is None:
                continue  # Not solid in S3: stays listed as a source binding without a leaf.
            instance_map[instance.source_ordinal] = instance
        blocked = [row for row in blocked if row['kind'] != 3 or row['source_index'] not in instance_map]
    admitted = []
    size = _u32(component_bytes, 8)
    component_payload = memoryview(component_bytes)[12 + size :]
    for row in manifest['components']:
        if row['kind'] != 2:
            if not (row['kind'] == 0 and brush_components is not None):
                blocked.append(
                    dict(
                        kind=row['kind'],
                        source_index=row['source_index'],
                        contents_index=row['contents_index'],
                        reason='World type8 callback admission is separate from model components',
                    )
                )
        else:
            admitted.append(row)
    if blocked and not allow_partial:
        raise ValueError('Complete world collision assembly requires every source brush/prop/provider binding')
    if not admitted and not instance_map and not brush_parts:
        raise ValueError('No verified physical components/instances for world binding')
    if (
        type(render_positions) is not bytes
        or type(render_properties) is not bytes
        or type(material_names) is not bytes
        or len(render_positions) % 12
        or len(render_properties) % 8
        or len(render_properties) // 8 > 4096
        or len(render_positions) > 0x7FFFFFFF
        or len(material_names) > 0x7FFFFFFF
        or len(target_material_name_offsets) != len(scene.surfaces)
    ):
        raise ValueError('World binding base stream count/type/budget invalid')
    for at in target_material_name_offsets:
        if (
            type(at) is not int
            or not 0 <= at < len(material_names)
            or (at and material_names[at - 1])
            or material_names.find(b'\0', at, min(at + 4097, len(material_names))) <= at
        ):
            raise ValueError('Explicit world physical material name offset invalid')
    bindings = {(b.kind, b.source_index, b.contents_index): b for b in scene.bindings}
    masks = list(getattr(scene, "base_masks", ()))
    mask_slots = {}
    for slot, mask in enumerate(masks):
        mask_slots.setdefault(mask, slot)

    def intern(mask):
        slot = mask_slots.get(mask)
        if slot is None:
            if len(masks) >= 256:
                raise ValueError('World contents unions exceed native byte table')
            slot = mask_slots[mask] = len(masks)
            masks.append(mask)
        return slot

    vertices = bytearray()
    leaves = bytearray()
    properties = bytearray()
    infos = []
    property_rows = {}
    radius = 1.0
    for row in admitted:
        native = component_payload[row['offset'] : row['offset'] + row['bytes']]
        batches = None
        if batch_triangles:
            from map_world_collision_batch import encode_batched_triangle_tree, encode_batched_table

            physical = tuple(scene.tricoll_triangles(row['source_index']))
            tree, _, batches = encode_batched_triangle_tree(
                tuple(tri.positions for tri in physical), edge_masks=[7] * len(physical)
            )
            old_surface = struct.unpack_from('<i', native, 4)[0]
            flags, surface_id = struct.unpack_from('<hB', native, old_surface)
            native = encode_batched_table(
                tree,
                bindings[(row['kind'], row['source_index'], row['contents_index'])].mapped_contents,
                (flags, surface_id),
            )
        _, sa, _, _ = struct.unpack_from('<4i', native)
        _, na, va, la, _, _, _, scale = struct.unpack_from('<4i4f', native, 16)
        binding = bindings[(row['kind'], row['source_index'], row['contents_index'])]
        mask = binding.mapped_contents
        content = intern(mask)
        flags, surface_id = struct.unpack_from('<hB', native, sa)
        material = row['source_material']
        name = target_material_name_offsets[material]
        key = flags, surface_id, content, name
        if key not in property_rows:
            index = (len(render_properties) + len(properties)) // 8
            if index >= 4096:
                raise ValueError('World collision surface table exceeds 12-bit routes')
            property_rows[key] = index
            properties.extend(struct.pack('<hBBI', flags, surface_id, content, name))
        prop = property_rows[key]
        # Header float base uses 1024-vertex blocks. Padding is unused and never
        # referenced by a polygon, but makes relocation exact for every tree.
        if not compact_float_vertices:
            vertices.extend(bytes((-len(vertices)) % (1024 * 12)))
        first_vertex = len(vertices) // 12
        count = row['triangles']
        vertices.extend(native[va : va + count * 36])
        first_leaf = len(leaves) // 4
        leaf_cursor = la
        triangle_cursor = 0
        batch_count = 0
        while triangle_cursor < count:
            header = _u32(native, leaf_cursor)
            leaf_cursor += 4
            n = ((header >> 12) & 15) + 1
            if not batch_triangles and n != 1:
                raise ValueError('Unbatched component header count changed')
            if compact_float_vertices:
                block, remainder = divmod(first_vertex + triangle_cursor * 3, 1024)
            else:
                block = (header >> 16) + first_vertex // 1024
            if block > 65535:
                raise ValueError('World collision float block exceeds 16-bit header')
            leaves.extend(struct.pack('<I', prop | (header & 0xF000) | block << 16))
            for within in range(n):
                word = _u32(native, leaf_cursor)
                leaf_cursor += 4
                if compact_float_vertices and within == 0:
                    word = (word & ~2047) | remainder
                leaves.extend(struct.pack('<I', word))
            triangle_cursor += n
            batch_count += 1
        if triangle_cursor != count:
            raise ValueError('Native component triangle batch exceeds source count')
        node_data = native[na:]
        node_count = len(node_data) // 64
        # Component validation already proved all descendants fit their
        # parent bounds. Root lanes therefore contain the extrema of the tree.
        boxes = [_bound(node_data, 0, lane, scale) for lane, kind in enumerate(_kinds(node_data, 0)) if kind != 1]
        radius = max(radius, *(abs(x) for box in boxes for pair in box for x in pair))
        infos.append(
            dict(
                row=row,
                nodes=node_data,
                scale=scale,
                mask=mask,
                content=content,
                box=_union(boxes),
                float_vertex_first=first_vertex,
                float_vertex_count=count * 3,
                leaf_dword_first=first_leaf,
                leaf_dword_count=count + batch_count,
                property_index=prop,
                node_count=node_count,
                leaf_batch_count=batch_count,
            )
        )
        if len(vertices) + len(leaves) + len(properties) > MAX_BYTES:
            raise ValueError('World collision stream aggregate byte budget exceeded')
    from dataclasses import asdict

    for binding in scene.bindings:
        if binding.kind != 3 or binding.source_index not in instance_map:
            continue
        instance = instance_map[binding.source_index]
        if binding.mapped_contents is None:
            raise ValueError('Native instance world contents policy unresolved')
        box = instance.bounds
        if len(box) != 3 or any(
            len(pair) != 2 or not all(math.isfinite(x) for x in pair) or pair[0] > pair[1] for pair in box
        ):
            raise ValueError('Native instance analysis bounds invalid')
        radius = max(radius, *(abs(x) for pair in box for x in pair))
        first_leaf = len(leaves) // 4
        leaves.extend(prop_leaf(instance.target_ordinal, instance.solid))
        infos.append(
            dict(
                row=dict(kind=3, source_index=binding.source_index, contents_index=binding.contents_index),
                instance=instance,
                mask=binding.mapped_contents,
                content=intern(binding.mapped_contents),
                box=box,
                leaf_dword_first=first_leaf,
                leaf_dword_count=1,
                node_count=1,
            )
        )
    from map_world_collision_target import surface_mapping

    mapped_surfaces = surface_mapping(scene, mapping)
    for (source_index, contents_index, part_index), part in brush_parts.items():
        binding = bindings[(0, source_index, contents_index)]
        content = intern(binding.mapped_contents)
        indices = []
        materials = part['piece']['source_material_indices']
        for material in materials:
            flags, surface_id = mapped_surfaces[material]
            name = target_material_name_offsets[material]
            key = flags, surface_id, content, name
            if key not in property_rows:
                index = (len(render_properties) + len(properties)) // 8
                if index >= 4096:
                    raise ValueError('World convex physical property table exceeds 12-bit routes')
                property_rows[key] = index
                properties.extend(struct.pack('<hBBI', flags, surface_id, content, name))
            indices.append(property_rows[key])
        leaf = _rebase_convex_leaf(part['leaf'], indices)
        first_leaf = len(leaves) // 4
        leaves.extend(leaf)
        leaves.extend(bytes((-len(leaves)) % 4))
        box = part['box']
        radius = max(radius, *(abs(x) for pair in box for x in pair))
        infos.append(
            dict(
                row=dict(kind=0, source_index=source_index, contents_index=contents_index, part_index=part_index),
                brush=part,
                property_indices=indices,
                source_material_indices=materials,
                mask=binding.mapped_contents,
                content=content,
                box=box,
                leaf_dword_first=first_leaf,
                leaf_dword_count=(len(leaf) + 3) // 4,
                node_count=1,
            )
        )
    quantum = 1.0
    while radius > quantum * 32000:
        quantum *= 2
    scale = quantum / 65536
    tops = []

    def build(ids):
        number = len(tops)
        tops.append(None)
        box = _union([infos[i]['box'] for i in ids])
        mask = 0
        for i in ids:
            mask |= infos[i]['mask']
        content = intern(mask)
        if len(ids) <= 4:
            children = [('component', i, infos[i]['box']) for i in ids]
        else:
            axis = max(range(3), key=lambda a: box[a][1] - box[a][0])
            ordered = sorted(ids, key=lambda i: (sum(infos[i]['box'][axis]), i))
            chunks = [ordered[len(ids) * j // 4 : len(ids) * (j + 1) // 4] for j in range(4)]
            children = [('top', *build(part)) for part in chunks]
        tops[number] = (content, children)
        return number, box

    build(list(range(len(infos))))
    cursor = len(tops)
    for info in infos:
        info['node_first'] = cursor
        cursor += info['node_count']
    if cursor > NODE_ADDRESS_LIMIT or len(leaves) // 4 > NODE_ADDRESS_LIMIT:
        raise ValueError('World collision node/leaf address budget exceeded')
    nodes = bytearray(cursor * 64)

    def write_node(index, content, children):
        at = index * 64
        kinds = []
        addresses = []
        for lane in range(4):
            kind, address, box = children[lane] if lane < len(children) else (1, 0, ((1.0, -1.0),) * 3)
            if address >= NODE_ADDRESS_LIMIT:
                raise ValueError('World child address exceeds its 24-bit field')
            kinds.append(kind)
            addresses.append(address)
            for a, (lo, hi) in enumerate(box):
                low = math.floor(lo / quantum)
                high = math.ceil(hi / quantum)
                if kind == 1:
                    low, high = 1, -1
                if not -32768 <= low <= 32767 or not -32768 <= high <= 32767:
                    raise ValueError('World quantized child bounds overflow')
                struct.pack_into('<h', nodes, at + a * 16 + lane * 2, low)
                struct.pack_into('<h', nodes, at + a * 16 + 8 + lane * 2, high)
        struct.pack_into(
            '<4I',
            nodes,
            at + 48,
            content | addresses[0] << 8,
            addresses[1] << 8,
            kinds[0] | kinds[1] << 4 | addresses[2] << 8,
            kinds[2] | kinds[3] << 4 | addresses[3] << 8,
        )

    for index, (content, children) in enumerate(tops):
        write_node(
            index,
            content,
            [(0, infos[i]['node_first'] if kind == 'component' else i, box) for kind, i, box in children],
        )
    _relocate_components(infos, nodes, quantum)
    receipts = []
    instance_receipts = []
    brush_receipts = []
    for info in infos:
        if 'brush' in info:
            write_node(info['node_first'], info['content'], [(8, info['leaf_dword_first'], info['box'])])
            row = dict(info['row'])
            row.update(
                **{
                    key: info[key]
                    for key in (
                        'node_first',
                        'node_count',
                        'leaf_dword_first',
                        'leaf_dword_count',
                        'property_indices',
                        'source_material_indices',
                    )
                }
            )
            row['native_leaf_sha256'] = _sha(
                leaves[info['leaf_dword_first'] * 4 : (info['leaf_dword_first'] + info['leaf_dword_count']) * 4]
            )
            brush_receipts.append(row)
            continue
        if 'instance' in info:
            write_node(info['node_first'], info['content'], [(9, info['leaf_dword_first'], info['box'])])
            row = asdict(info['instance'])
            row.update(info['row'])
            row.update(
                node_first=info['node_first'],
                node_count=1,
                leaf_dword_first=info['leaf_dword_first'],
                leaf_dword_count=1,
                contents_mask=info['mask'],
            )
            instance_receipts.append(row)
            continue
        receipt = dict(
            kind=2,
            source_index=info['row']['source_index'],
            contents_index=info['row']['contents_index'],
            **{
                key: info[key]
                for key in (
                    'node_first',
                    'node_count',
                    'leaf_dword_first',
                    'leaf_dword_count',
                    'float_vertex_first',
                    'float_vertex_count',
                    'property_index',
                )
            },
        )
        if batch_triangles:
            receipt['leaf_batch_count'] = info['leaf_batch_count']
        receipts.append(receipt)
    sections = {
        SECTION['vertices']: bytes(12) + vertices,
        SECTION['contents_masks']: struct.pack('<' + 'I' * len(masks), *masks),
        SECTION['surface_properties']: bytes(properties),
        SECTION['bvh_nodes']: bytes(nodes),
        SECTION['bvh_leaf_data']: bytes(leaves),
    }
    payload = bytearray()
    descriptors = []
    for key in IDS:
        data = sections[key]
        descriptors.append(dict(id=key, offset=len(payload), bytes=len(data), sha256=_sha(data)))
        payload.extend(data)
    if len(payload) > MAX_BYTES:
        raise ValueError('World collision packet byte budget exceeded')
    bounds = _union([i['box'] for i in infos])
    metadata = dict(
        schema=SCHEMA,
        profile=(
            BATCH_PROFILE
            if batch_triangles
            else BRUSH_PROFILE if brush_receipts else INSTANCE_PROFILE if instance_receipts else PROFILE
        ),
        source_sha256=scene.source_sha256,
        source_table_sha256=manifest['source_table_sha256'],
        component_sha256=_sha(component_bytes),
        base=dict(
            positions_sha256=_sha(render_positions),
            properties_sha256=_sha(render_properties),
            names_sha256=_sha(material_names),
            position_count=len(render_positions) // 12,
            property_count=len(render_properties) // 8,
        ),
        model_patch=dict(
            bvh_root=0,
            leaf_dword_base=0,
            vertex_flags=0,
            collision_float_base=len(render_positions) // 12 + 1,
            origin=[0.0, 0.0, 0.0],
            scale=scale,
        ),
        sections=descriptors,
        binding_receipts=receipts,
        blocked_bindings=blocked,
        complete=False,
        engine_ready=False,
        analysis_only=True,
        float_vertex_packing='contiguous-leaf-rebase' if compact_float_vertices else 'aligned-component-blocks',
        world_bounds=dict(minimum=[v[0] for v in bounds], maximum=[v[1] for v in bounds]),
    )
    if instance_receipts:
        metadata['base'].update(
            static_props_sha256=_sha(static_props), canonical_sprp_sha256=_sha(canonical_static_props)
        )
        metadata['instance_receipts'] = instance_receipts
        metadata['instance_binding_provenance'] = dict(
            serialization_sha256=instance_bindings.serialization_sha256,
            model_bindings_sha256=instance_bindings.model_bindings_sha256,
            canonical_payload_sha256=instance_bindings.canonical_payload_sha256,
            bounds_verified=False,
            bounds_policy='authored analysis bounds; native EA8/query parity unverified',
        )
    if brush_receipts:
        metadata.update(
            brush_component_sha256=_sha(brush_components), brush_receipts=brush_receipts, brush_contact_verified=False
        )
    if batch_triangles:
        metadata['triangle_leaf_packing'] = 'spatial-batches16-v1'
    text = json.dumps(metadata, separators=(',', ':'), sort_keys=True).encode()
    if len(text) > MAX_METADATA:
        raise ValueError('World collision packet metadata budget exceeded')
    return b'RSCWBP1\0' + struct.pack('<I', len(text)) + text + payload


def decode_world_collision_packet(data):
    if len(data) < 12 or len(data) > MAX_BYTES + MAX_METADATA + 12 or data[:8] != b'RSCWBP1\0':
        raise ValueError('Invalid world packet header/budget')
    size = _u32(data, 8)
    if not 1 <= size <= MAX_METADATA or size > len(data) - 12:
        raise ValueError('Invalid world packet metadata extent')
    metadata = json.loads(data[12 : 12 + size])
    payload = memoryview(data)[12 + size :]
    if (
        metadata.get('schema') != SCHEMA
        or metadata.get('profile') not in (PROFILE, INSTANCE_PROFILE, BRUSH_PROFILE, BATCH_PROFILE)
        or any(
            metadata.get(k) is not value
            for k, value in [('complete', False), ('engine_ready', False), ('analysis_only', True)]
        )
    ):
        raise ValueError('Unsupported world collision packet readiness/profile')
    rows = metadata.get('sections')
    if not isinstance(rows, list) or len(rows) != len(IDS):
        raise ValueError('World packet requires exactly the profile-owned stream operations')
    output = {}
    cursor = 0
    for key, row in zip(IDS, rows):
        n = row.get('bytes')
        if (
            row.get('id') != key
            or row.get('offset') != cursor
            or type(n) is not int
            or n < 0
            or n > len(payload) - cursor
        ):
            raise ValueError('World packet section range invalid')
        value = bytes(payload[cursor : cursor + n])
        cursor += n
        if _sha(value) != row.get('sha256'):
            raise ValueError('World packet section hash mismatch')
        output[key] = value
    if cursor != len(payload):
        raise ValueError('World packet trailing data')
    return metadata, output


def validate_world_collision_packet(
    data,
    scene,
    mapping,
    *,
    render_positions,
    render_properties,
    material_names,
    target_material_name_offsets,
    component_bytes,
    instance_bindings=None,
    static_props=None,
    canonical_static_props=None,
    brush_components=None,
):
    """Independently walk actual world-owned nodes/leaves against source shapes."""
    import bisect
    from map_world_collision_target import surface_mapping

    metadata, streams = decode_world_collision_packet(data)
    surfaces = surface_mapping(scene, mapping)
    batched = metadata['profile'] == BATCH_PROFILE
    if batched and metadata.get('triangle_leaf_packing') != 'spatial-batches16-v1':
        raise ValueError('World native batch profile/policy mismatch')
    if not batched and metadata.get('triangle_leaf_packing') is not None:
        raise ValueError('Legacy world packet cannot change native triangle packing')
    packing = metadata.get('float_vertex_packing', 'aligned-component-blocks')
    if packing not in ('aligned-component-blocks', 'contiguous-leaf-rebase'):
        raise ValueError('Unsupported world float packing policy')
    source_hashes = {str(i): _sha(value) for i, value in scene.tables.items()}
    expected_base = dict(
        positions_sha256=_sha(render_positions),
        properties_sha256=_sha(render_properties),
        names_sha256=_sha(material_names),
        position_count=len(render_positions) // 12,
        property_count=len(render_properties) // 8,
    )
    instance_map = {}
    brush_parts = {}
    brush_manifest = None
    if metadata['profile'] == BRUSH_PROFILE or (batched and metadata.get('brush_receipts')):
        if (
            brush_components is None
            or metadata.get('brush_component_sha256') != _sha(brush_components)
            or metadata.get('brush_contact_verified') is not False
        ):
            raise ValueError('World convex component/contact provenance required')
        brush_manifest, brush_parts = _brush_sources(brush_components, scene, mapping)
    if metadata['profile'] == INSTANCE_PROFILE or metadata.get('instance_receipts'):
        from map_world_collision_props import WorldInstanceBindings

        if (
            not isinstance(instance_bindings, WorldInstanceBindings)
            or instance_bindings.source_sha256 != scene.source_sha256
            or type(static_props) is not bytes
            or type(canonical_static_props) is not bytes
            or _sha(canonical_static_props) != instance_bindings.canonical_payload_sha256
        ):
            raise ValueError('World instance actual-payload/provider provenance required')
        instance_map = {
            instance.source_ordinal: instance
            for instance in instance_bindings.instances
            if prop_leaf(instance.target_ordinal, instance.solid) is not None
        }
        expected_base.update(static_props_sha256=_sha(static_props), canonical_sprp_sha256=_sha(canonical_static_props))
        expected_provenance = dict(
            serialization_sha256=instance_bindings.serialization_sha256,
            model_bindings_sha256=instance_bindings.model_bindings_sha256,
            canonical_payload_sha256=instance_bindings.canonical_payload_sha256,
            bounds_verified=False,
            bounds_policy='authored analysis bounds; native EA8/query parity unverified',
        )
        if metadata.get('instance_binding_provenance') != expected_provenance:
            raise ValueError('World instance binding provenance changed')
    if (
        metadata.get('source_sha256') != scene.source_sha256
        or metadata.get('source_table_sha256') != source_hashes
        or metadata.get('base') != expected_base
        or metadata.get('component_sha256') != _sha(component_bytes)
    ):
        raise ValueError('World packet source/base/component identity mismatch')
    patch = metadata.get('model_patch', {})
    scale = patch.get('scale')
    if (
        patch.get('bvh_root') != 0
        or patch.get('leaf_dword_base', 0) != 0
        or patch.get('vertex_flags', 0) != 0
        or patch.get('collision_float_base') != len(render_positions) // 12 + 1
        or patch.get('origin') != [0.0, 0.0, 0.0]
        or type(scale) not in (int, float)
        or not math.isfinite(scale)
        or scale < 1 / 65536
        or math.frexp(scale)[0] != 0.5
    ):
        raise ValueError('World model collision transform/base invalid')
    positions = streams[SECTION['vertices']]
    nodes = streams[SECTION['bvh_nodes']]
    leaves = streams[SECTION['bvh_leaf_data']]
    contents = streams[SECTION['contents_masks']]
    properties = render_properties + streams[SECTION['surface_properties']]
    if (
        len(positions) % 12
        or positions[:12] != bytes(12)
        or len(nodes) % 64
        or not 1 <= len(nodes) // 64 <= NODE_ADDRESS_LIMIT
        or len(leaves) % 4
        or len(contents) % 4
        or not 1 <= len(contents) // 4 <= 256
        or len(properties) % 8
        or len(properties) // 8 > 4096
    ):
        raise ValueError('World native collision stream strides/counts invalid')
    masks = tuple(v[0] for v in struct.iter_unpack('<I', contents))
    preserved = getattr(scene, "base_masks", ())
    if masks[: len(preserved)] != preserved:
        raise ValueError('Inherited physical property contents changed')
    if len(set(masks)) != len(masks):
        raise ValueError('Duplicate world contents masks')
    tri_receipts = metadata.get('binding_receipts')
    instances = metadata.get('instance_receipts', [])
    brushes = metadata.get('brush_receipts', [])
    blocked = metadata.get('blocked_bindings')
    if (
        not isinstance(tri_receipts, list)
        or not isinstance(instances, list)
        or not isinstance(brushes, list)
        or (bool(instances) and metadata['profile'] not in (INSTANCE_PROFILE, BRUSH_PROFILE, BATCH_PROFILE))
        or (metadata['profile'] == INSTANCE_PROFILE and not instances)
        or (bool(brushes) and metadata['profile'] not in (BRUSH_PROFILE, BATCH_PROFILE))
        or (metadata['profile'] == BRUSH_PROFILE and not brushes)
    ):
        raise ValueError('World source instance/convex profile inventory mismatch')
    receipts = tri_receipts + instances + brushes
    if not isinstance(blocked, list):
        raise ValueError('World source binding inventory incomplete')
    source = {(b.kind, b.source_index, b.contents_index): b for b in scene.bindings}
    seen_bindings = set()
    starts = []
    node_end = 0
    leaf_end = 0
    float_end = 0
    seen_brush_parts = set()
    for row in receipts:
        key = tuple(row.get(k) for k in ('kind', 'source_index', 'contents_index'))
        if key not in source or (key in seen_bindings and key[0] != 0) or key[0] not in (0, 2, 3):
            raise ValueError('Unknown/repeated world physical binding')
        seen_bindings.add(key)
        fields = ('node_first', 'node_count', 'leaf_dword_first', 'leaf_dword_count') + (
            ('float_vertex_first', 'float_vertex_count', 'property_index') if key[0] == 2 else ()
        )
        for field in fields:
            if type(row.get(field)) is not int or row[field] < 0:
                raise ValueError('Invalid world relocation receipt integer')
        if (
            row['node_first'] < node_end
            or not row['node_count']
            or row['node_first'] + row['node_count'] > len(nodes) // 64
            or row['leaf_dword_first'] != leaf_end
        ):
            raise ValueError('World relocation interval invalid')
        if key[0] == 2:
            if (
                row['float_vertex_first'] < float_end
                or (packing == 'aligned-component-blocks' and row['float_vertex_first'] % 1024)
                or (packing == 'contiguous-leaf-rebase' and row['float_vertex_first'] != float_end)
                or row['property_index'] >= len(properties) // 8
            ):
                raise ValueError('World float/property relocation interval invalid')
            if any(positions[12 + float_end * 12 : 12 + row['float_vertex_first'] * 12]):
                raise ValueError('World float block padding is nonzero')
            expected_count = (
                struct.unpack_from('<H', scene.tables[0x45], key[1] * 44 + 8)[0]
                if 0x45 in scene.tables
                else sum(1 for _ in scene.tricoll_triangles(key[1]))
            )
            expected_batches = expected_count
            if batched:
                from map_world_collision_batch import spatial_batch_count

                expected_batches = spatial_batch_count(expected_count)
                if row.get('leaf_batch_count') != expected_batches:
                    raise ValueError('World native source batch inventory changed')
            if (
                row['float_vertex_count'] != expected_count * 3
                or row['leaf_dword_count'] != expected_count + expected_batches
            ):
                raise ValueError('World physical source shape count changed')
            float_end = row['float_vertex_first'] + row['float_vertex_count']
        elif key[0] == 3:
            from dataclasses import asdict

            instance = instance_map.get(key[1])
            if (
                instance is None
                or any(
                    row.get(k)
                    != (
                        list(v)
                        if isinstance(v, tuple) and k in ('origin', 'angles')
                        else [list(p) for p in v] if k == 'bounds' else v
                    )
                    for k, v in asdict(instance).items()
                )
                or row['node_count'] != 1
                or row['leaf_dword_count'] != 1
                or row.get('contents_mask') != source[key].mapped_contents
            ):
                raise ValueError('World native kind9 source/provider/serialized identity changed')
        else:
            part_key = (key[1], key[2], row.get('part_index'))
            part = brush_parts.get(part_key)
            if (
                part is None
                or part_key in seen_brush_parts
                or row['node_count'] != 1
                or row.get('source_material_indices') != part['piece']['source_material_indices']
            ):
                raise ValueError('World native convex source piece identity changed')
            seen_brush_parts.add(part_key)
            indices = row.get('property_indices')
            if (
                not isinstance(indices, list)
                or len(indices) != len(row['source_material_indices'])
                or any(
                    type(i) is not int or not len(render_properties) // 8 <= i < len(properties) // 8 for i in indices
                )
            ):
                raise ValueError('World convex property relocation invalid')
            expected = _rebase_convex_leaf(part['leaf'], indices)
            expected += bytes((-len(expected)) % 4)
            actual = leaves[row['leaf_dword_first'] * 4 : (row['leaf_dword_first'] + row['leaf_dword_count']) * 4]
            if actual != expected or row.get('native_leaf_sha256') != _sha(actual):
                raise ValueError('World convex inline leaf differs from verified source component')
            property_content = _u32(nodes, row['node_first'] * 64 + 48) & 255
            if property_content >= len(masks) or masks[property_content] != source[key].mapped_contents:
                raise ValueError('World convex physical contents guard invalid')
            for material, index in zip(row['source_material_indices'], indices):
                flags, surface_id = surfaces[material]
                if struct.unpack_from('<hBBI', properties, index * 8) != (
                    flags,
                    surface_id,
                    property_content,
                    target_material_name_offsets[material],
                ):
                    raise ValueError('World convex per-face property/name binding changed')
        node_end = row['node_first'] + row['node_count']
        leaf_end = row['leaf_dword_first'] + row['leaf_dword_count']
        starts.append(row['node_first'])
    if node_end != len(nodes) // 64 or leaf_end * 4 != len(leaves) or 12 + float_end * 12 != len(positions):
        raise ValueError('World stream unowned tails')
    # Indexed once: per-row scans of the parts/blockers were quadratic on large maps.
    resolved_brushes = {part_key[:2] for part_key in brush_parts}
    brush_blockers = {}
    if brush_manifest is not None:
        for b in brush_manifest['blocked_bindings']:
            brush_blockers.setdefault((b['source_index'], b['contents_index']), b['reason'])
    for row in blocked:
        key = tuple(row.get(k) for k in ('kind', 'source_index', 'contents_index'))
        if key not in source or key in seen_bindings or not row.get('reason'):
            raise ValueError('Invalid/repeated blocked source binding')
        if key[0] == 2 and next(scene.tricoll_triangles(key[1])).source_material in surfaces:
            raise ValueError('Supported world triangle binding silently skipped')
        if key[0] == 3 and key[1] in instance_map:
            raise ValueError('Resolved native instance binding silently skipped')
        if key[0] == 0 and key[1:] in resolved_brushes:
            raise ValueError('Resolved native convex source binding silently skipped')
        if key[0] == 0 and brush_manifest is not None and row.get('reason') != brush_blockers.get(key[1:]):
            raise ValueError('World convex source blocker changed')
        seen_bindings.add(key)
    if seen_bindings != set(source) or seen_brush_parts != set(brush_parts):
        raise ValueError('World source or native convex piece inventory incomplete')
    visited = bytearray(len(nodes) // 64)
    owned = bytearray(len(leaves) // 4)
    used_props = set()
    cached_id = None
    cached_triangles = None
    cached_batches = None
    physical_bounds = None
    unit = scale * 65536

    def walk(index, depth):
        nonlocal cached_id, cached_triangles, cached_batches, physical_bounds
        # visited refuses cycles/shared nodes, so depth is bounded by the node count (data).
        if index >= len(visited) or visited[index]:
            raise ValueError('World collision node cycle/shared/address invalid')
        visited[index] = 1
        words = _NODE.unpack_from(nodes, index * 64)
        content = words[24] & 255
        if content >= len(masks) or words[25] & 255:
            raise ValueError('World node contents/reserved byte invalid')
        owner = bisect.bisect_right(starts, index) - 1
        row = receipts[owner] if owner >= 0 else None
        if row is not None and index >= row['node_first'] + row['node_count']:
            raise ValueError('World node outside source relocation interval')
        boxes = []
        combined = 0
        c, d = words[26:]
        for lane, kind in enumerate((c & 15, (c >> 4) & 15, d & 15, (d >> 4) & 15)):
            address = words[24 + lane] >> 8
            if kind == 1:
                if address:
                    raise ValueError('Absent world child has a native address')
                continue
            box = (
                (words[lane] * unit, words[lane + 4] * unit),
                (words[lane + 8] * unit, words[lane + 12] * unit),
                (words[lane + 16] * unit, words[lane + 20] * unit),
            )
            if box[0][0] > box[0][1] or box[1][0] > box[1][1] or box[2][0] > box[2][1]:
                raise ValueError('World active child bounds inverted')
            if kind == 0:
                child, mask = walk(address, depth + 1)
                if row is not None and not row['node_first'] <= address < row['node_first'] + row['node_count']:
                    raise ValueError('Source component node crosses world binding')
            elif kind == 4 and row is not None and row['kind'] == 2:
                local = address - row['leaf_dword_first']
                if cached_id != owner:
                    physical = tuple(scene.tricoll_triangles(row['source_index']))
                    cached_id = owner
                    cached_batches = {}
                    if batched:
                        from map_world_collision_batch import spatial_batches

                        batches = spatial_batches(tuple(t.positions for t in physical))
                        order = []
                        cursor = 0
                        for batch in batches:
                            cached_batches[cursor] = (len(order), len(batch))
                            cursor += len(batch) + 1
                            order.extend(batch)
                        cached_triangles = tuple(physical[i] for i in order)
                    else:
                        cached_triangles = physical
                if batched:
                    if local not in cached_batches:
                        raise ValueError('World physical leaf starts outside native batch boundary')
                    first_triangle, count = cached_batches[local]
                else:
                    if local & 1:
                        raise ValueError('World physical leaf starts outside native batch boundary')
                    first_triangle, count = local >> 1, 1
                if local < 0 or local + count >= row['leaf_dword_count'] or any(owned[address : address + count + 1]):
                    raise ValueError('World physical leaf outside/repeated source shape')
                owned[address : address + count + 1] = b'\1' * (count + 1)
                header = _u32(leaves, address * 4)
                property_index = header & 4095
                if ((header >> 12) & 15) + 1 != count or property_index != row['property_index']:
                    raise ValueError('World physical leaf property/count policy changed')
                first = (header >> 16) * 1024
                batch_bounds = []
                for within in range(count):
                    word = _u32(leaves, (address + 1 + within) * 4)
                    if word >> 29 != 7:
                        raise ValueError('World physical triangle edge policy changed')
                    first += word & 2047
                    second = first + 1 + ((word >> 11) & 511)
                    third = first + 1 + ((word >> 20) & 511)
                    expected_first = row['float_vertex_first'] + (first_triangle + within) * 3
                    if (first, second, third) != (expected_first, expected_first + 1, expected_first + 2):
                        raise ValueError('World leaf float vertex relocation changed')
                    xyz = _TRIANGLE.unpack_from(positions, 12 + first * 12)
                    physical = cached_triangles[first_triangle + within]
                    if (xyz[:3], xyz[3:6], xyz[6:]) != physical.positions:
                        raise ValueError('World leaf differs from actual source physical triangle')
                    ax, ay, az, bx, by, bz, cx, cy, cz = xyz
                    batch_bounds.append(
                        (
                            (min(ax, bx, cx), max(ax, bx, cx)),
                            (min(ay, by, cy), max(ay, by, cy)),
                            (min(az, bz, cz), max(az, bz, cz)),
                        )
                    )
                binding = source[(2, row['source_index'], row['contents_index'])]
                mask = binding.mapped_contents
                flags, surface_id = surfaces[physical.source_material]
                property_content = _u32(properties, property_index * 8) & 0xFFFFFFFF
                expected_flags = flags & 65535
                if (
                    property_content != (expected_flags | surface_id << 16 | content << 24)
                    or _u32(properties, property_index * 8 + 4)
                    != target_material_name_offsets[physical.source_material]
                    or masks[content] != mask
                ):
                    raise ValueError('World leaf physical material/contents guard mismatch')
                used_props.add(property_index)
                child = _union(batch_bounds)
                physical_bounds = child if physical_bounds is None else _union((physical_bounds, child))
            elif kind == 9 and row is not None and row['kind'] == 3:
                if (
                    address != row['leaf_dword_first']
                    or address >= len(owned)
                    or owned[address]
                    or leaves[address * 4 : address * 4 + 4] != prop_leaf(row['target_ordinal'], row['solid'])
                ):
                    raise ValueError('World native instance leaf ordinal/address changed')
                owned[address] = 1
                instance = instance_map[row['source_index']]
                child = instance.bounds
                mask = source[(3, row['source_index'], row['contents_index'])].mapped_contents
                if masks[content] != mask:
                    raise ValueError('World native instance guard contents changed')
                physical_bounds = child if physical_bounds is None else _union((physical_bounds, child))
            elif kind == 8 and row is not None and row['kind'] == 0:
                if address != row['leaf_dword_first'] or any(owned[address : address + row['leaf_dword_count']]):
                    raise ValueError('World convex leaf interval address/ownership changed')
                owned[address : address + row['leaf_dword_count']] = bytes([1]) * row['leaf_dword_count']
                part = brush_parts[(row['source_index'], row['contents_index'], row['part_index'])]
                child = part['box']
                mask = source[(0, row['source_index'], row['contents_index'])].mapped_contents
                if masks[content] != mask:
                    raise ValueError('World convex contents guard changed')
                used_props.update(row['property_indices'])
                physical_bounds = child if physical_bounds is None else _union((physical_bounds, child))
            else:
                raise ValueError('Unsupported world native collision child type')
            if (
                child[0][0] < box[0][0]
                or child[0][1] > box[0][1]
                or child[1][0] < box[1][0]
                or child[1][1] > box[1][1]
                or child[2][0] < box[2][0]
                or child[2][1] > box[2][1]
            ):
                raise ValueError('World quantized bounds shrink physical geometry')
            boxes.append(box)
            combined |= mask
        if not boxes or masks[content] != combined:
            raise ValueError('World node contents union differs from actual descendants')
        return _union(boxes), combined

    limit = sys.getrecursionlimit()
    sys.setrecursionlimit(max(limit, limit + len(visited)))
    try:
        bounds, _ = walk(0, 0)
    finally:
        sys.setrecursionlimit(limit)
    if (
        not all(visited)
        or not all(owned)
        or used_props != set(range(len(render_properties) // 8, len(properties) // 8))
    ):
        raise ValueError('Unreachable world nodes/leaves/properties')
    declared = metadata.get('world_bounds', {})
    if any(not isinstance(declared.get(k), list) or len(declared[k]) != 3 for k in ('minimum', 'maximum')):
        raise ValueError('World packet physical bounds missing')
    actual_bounds = physical_bounds
    if any(
        type(declared[k][a]) not in (int, float) or not math.isfinite(declared[k][a])
        for k in ('minimum', 'maximum')
        for a in range(3)
    ) or any(
        declared['minimum'][a] > actual_bounds[a][0] or declared['maximum'][a] < actual_bounds[a][1] for a in range(3)
    ):
        raise ValueError('Declared world bounds shrink actual physical geometry')
    return metadata


def load_binding_base(path, name_map_path, *, preserve_contents=False):
    """Bounded S3 BSP47 internal base reader; no game code is executed."""
    path = Path(path)
    if not 2064 <= path.stat().st_size <= 0x7FFFFFFF:
        raise ValueError('World binding base BSP byte budget invalid')
    with path.open('rb') as stream:
        data = mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ)
    if struct.unpack_from('<4sI', data) != (b'rBSP', 47) or _u32(data, 12) != 127:
        raise ValueError('World binding requires an internal S3 BSP47 base')
    extracted = {}
    for number in (3, 0x11, 0xF):
        at, n, version, compressed = struct.unpack_from('<4I', data, 16 + number * 16)
        if compressed or version or at < 2064 or at > len(data) or n > len(data) - at:
            raise ValueError('Unsupported world binding base stream descriptor')
        extracted[number] = data[at : at + n]
    map_path = Path(name_map_path)
    offsets = json.loads(map_path.read_text(encoding='utf8'))
    if isinstance(offsets, dict):
        offsets = offsets.get('target_material_name_offsets')
    if not isinstance(offsets, list):
        raise ValueError('World name map requires an explicit source-indexed offset list')
    result = dict(
        render_positions=extracted[3],
        render_properties=extracted[0x11],
        material_names=extracted[0xF],
        target_material_name_offsets=tuple(offsets),
    )
    if preserve_contents:
        at, n, version, compressed = struct.unpack_from('<4I', data, 16 + 0x10 * 16)
        if compressed or version or at < 2064 or not 4 <= n <= 1024 or n % 4 or n > len(data) - at:
            raise ValueError('Unsupported inherited contents stream')
        result['base_masks'] = struct.unpack_from('<' + str(n // 4) + 'I', data, at)
    at, n, version, compressed = struct.unpack_from('<4I', data, 16 + 0x23 * 16)
    if n:
        if compressed or version or at < 2064 or at > len(data) or n > len(data) - at or n > 0x7FFFFFFF:
            raise ValueError('Unsupported world binding static-prop base descriptor')
        raw = data[at : at + n]
        if len(raw) < 20:
            raise ValueError('World binding static-prop directory truncated')
        count, kind, flags, profile, payload, payload_size = struct.unpack_from('<IIHHII', raw)
        if (
            (count, kind, flags, profile) != (1, 0x73707270, 0, 47)
            or payload not in (20, at + 20)
            or payload_size != len(raw) - 20
        ):
            raise ValueError('World binding static-prop directory differs from canonical profile')
        normalized = bytearray(raw)
        struct.pack_into('<I', normalized, 12, 20)
        result.update(static_props=raw, canonical_static_props=bytes(normalized))
    return result
