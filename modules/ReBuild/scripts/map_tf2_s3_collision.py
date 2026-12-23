"""Direct BSP37 CM world -> BSP47 collision lump replacements, in memory.

Use convert_bsp(path, target, mapping, name_offsets, ...) with decoded target
lumps keyed by integer. Merge the returned replacements only after success.
Target 3/17 are render prefixes, 15 is the name table, 16 its contents table.
Mapping follows map_world_collision_target.surface_mapping plus explicit
convex_position_tolerance. Offsets are keyed by source texture index.

Source decoding follows map_world_collision_scene.
Packing follows modules/ReBuild/map_world_collision_packet.cpp validate_collision_profile
and map_world_collision_bsp.py. Experimental world and inline model BVHs. Native contact,
bevels and instance bounds parity are unknown. No editor brushes or model BVH
compiler participate.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


from concurrent.futures import ProcessPoolExecutor
from contextlib import nullcontext
from universal_resources import pool_workers
import hashlib
import math
import struct
from itertools import islice

from map_native_bsp_collision import inspect_collision
from map_world_collision_bsp import NODE_ADDRESS_LIMIT, prop_leaf
from map_world_collision_convex import recover_convex
from map_world_collision_props import WorldInstanceBindings
from map_world_collision_scene import build_source_scene
from map_world_collision_target import surface_mapping, source_brush_planes


def _bounds(points):
    return tuple((min(axis), max(axis)) for axis in zip(*points))


def _float(x):
    return struct.unpack('<f', struct.pack('<f', x))[0]


def _recover(job):
    planes, tolerance, cleanup = job
    return recover_convex(planes, position_tolerance=tolerance, remove_collinear_edges=cleanup)


def _brushes(scene, models, mapping, pool):
    # Bound queued geometry on Python versions without Executor.map(buffersize).
    # Yields recovered brushes for every model in binding order.
    brushes = (b for bindings in models for b in bindings if b.kind == 0)
    tolerance = mapping.get('convex_position_tolerance')
    cleanup = mapping.get('convex_edge_cleanup', False)
    while batch := list(islice(brushes, 1024 if pool else 1)):
        planes = [source_brush_planes(scene, b.source_index, mapping) for b in batch]
        jobs = [(p, tolerance, cleanup) for p in planes]
        results = pool.map(_recover, jobs, chunksize=8) if pool else map(_recover, jobs)
        yield from zip(planes, results, strict=True)


def _convex(planes, shape, tolerance, route, cleanup=False):
    if len(shape.faces) > 255 or (shape.collapsed_source_sides and not cleanup):
        raise ValueError('Unrepresentable convex face count or collapsed source side')
    bounds = _bounds(shape.vertices)
    origin = tuple(_float((lo + hi) / 2) for lo, hi in bounds)
    radius = max(abs(x - o) for v in shape.vertices for x, o in zip(v, origin))
    if not math.isfinite(radius) or radius <= 0:
        raise ValueError('Invalid convex radius')
    step = 2.0 ** max(-110, math.ceil(math.log2(radius / 32767)))
    quantized = [tuple(round((x - o) / step) for x, o in zip(v, origin)) for v in shape.vertices]
    decoded = [tuple(_float(q * step + o) for q, o in zip(v, origin)) for v in quantized]
    error = max(map(math.dist, decoded, shape.vertices)) + shape.max_plane_error
    if error > tolerance or len(set(decoded)) != len(decoded):
        raise ValueError(f'Convex quantization collapsed vertices or exceeded tolerance ({error})')
    batches = []
    representatives = bytearray()

    def signed_area(tri, normal):
        a, b, c = (decoded[j] for j in tri)
        u = tuple(x - y for x, y in zip(b, a))
        v = tuple(x - y for x, y in zip(c, a))
        cross = (u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0])
        return sum(x * y for x, y in zip(cross, normal))

    for face, side in zip(shape.faces, shape.source_sides):
        plane = planes[side]
        prop = route(plane.source_material)
        # Quantization can put the first fan diagonal on an edge. Try
        # another pivot before rejecting the face. Only perimeter edges
        # are contact edges, even after rotating to the minimum index.
        for pivot in range(len(face)):
            loop = face[pivot:] + face[:pivot]
            rows = []
            largest = 0
            for j in range(1, len(loop) - 1):
                tri = (loop[0], loop[j], loop[j + 1])
                flags = 2 | int(j == 1) | (int(j == len(loop) - 2) << 2)
                shift = tri.index(min(tri))
                tri = tri[shift:] + tri[:shift]
                flags = ((flags | flags << 3) >> shift) & 7
                area = signed_area(tri, plane.normal)
                if area <= 0:
                    break
                if area > largest:
                    largest, representative = area, tri
                rows.append((*tri, flags))
            else:
                break
        else:
            raise ValueError('Quantization collapsed or reversed a convex triangle')
        representatives.extend(representative)
        rows.sort()
        for start in range(0, len(rows), 16):
            batch = rows[start : start + 16]
            words = [prop | (len(batch) - 1) << 12]
            previous = 0
            for a, b, c, flags in batch:
                words.append((a - previous) | (b - a - 1) << 11 | (c - a - 1) << 20 | flags << 29)
                previous = a
            batches.append(struct.pack(f'<{len(words)}I', *words))
    if len(batches) > 255:
        raise ValueError('Too many convex batches')
    data = bytearray(struct.pack('<4B4f', len(decoded), len(shape.faces), len(batches), 0, *origin, step / 65536))
    for point in quantized:
        data.extend(struct.pack('<3h', *point))
    data.extend(representatives)
    data.extend(bytes(-len(data) % 4))
    data.extend(b''.join(batches))
    return data, _bounds(decoded)


def _hierarchy(items, intern):
    # Each tuple is (kind, relative address, bounds, contents mask).
    radius = max(abs(x) for _, _, box, _ in items for pair in box for x in pair)
    quantum = 1
    while radius > quantum * 32000:
        quantum *= 2
    nodes = bytearray()

    def build(group):
        index = len(nodes) // 64
        if index >= NODE_ADDRESS_LIMIT:
            raise ValueError('World node address exceeds its 24-bit field')
        nodes.extend(bytes(64))
        box = tuple((min(item[2][a][0] for item in group), max(item[2][a][1] for item in group)) for a in range(3))
        mask = 0
        for item in group:
            mask |= item[3]
        if len(group) <= 4 and all(item[3] == mask for item in group):
            children = group
        elif len(group) <= 16 and 1 < len({item[3] for item in group}) <= 4:
            # Keep homogeneous siblings together instead of splitting small
            # mixed spatial clusters down to one routing node per primitive.
            buckets = {}
            for item in group:
                buckets.setdefault(item[3], []).append(item)
            children = [build(bucket) for bucket in buckets.values()]
        else:
            axis = max(range(3), key=lambda a: box[a][1] - box[a][0])
            ordered = sorted(group, key=lambda item: sum(item[2][axis]))
            n = min(len(group), 4)
            children = [build(ordered[i * len(group) // n : (i + 1) * len(group) // n]) for i in range(n)]
        kinds, words = [], []
        for lane in range(4):
            kind, address, bounds, _ = children[lane] if lane < len(children) else (1, 0, (), 0)
            kinds.append(kind)
            words.append(address << 8)
            for a in range(3):
                lo, hi = (
                    (1, -1) if kind == 1 else (math.floor(bounds[a][0] / quantum), math.ceil(bounds[a][1] / quantum))
                )
                at = index * 64 + a * 16 + lane * 2
                struct.pack_into('<h', nodes, at, lo)
                struct.pack_into('<h', nodes, at + 8, hi)
        words[0] |= intern(mask)
        words[2] |= kinds[0] | kinds[1] << 4
        words[3] |= kinds[2] | kinds[3] << 4
        struct.pack_into('<4I', nodes, index * 64 + 48, *words)
        return 0, index, box, mask

    root = build(items)
    return bytes(nodes), root[2], quantum / 65536


def _indexed_batches(scene, index, base, route):
    """Reuse the unchanged position prefix. S3 runs A forward, TF|2 does not."""
    data = scene.tables
    material, count, first, start = struct.unpack_from('<H2xH2xII', data[69], index * 44 + 4)
    if not count:
        raise ValueError('Empty referenced tricoll')
    prop = route(material)
    points = struct.Struct('<3f').unpack_from
    for begin in range(start, start + count, 16):
        rows = []
        vertices = set()
        for (word,) in struct.iter_unpack('<I', data[66][begin * 4 : min(begin + 16, start + count) * 4]):
            a = first + (word & 1023)
            b, c = (word >> 10) & 127, (word >> 17) & 127
            if not b or not c or b == c:
                raise ValueError('Repeated tricoll vertex')
            vertices.update((a, a + b, a + c))
            rows.append((a - base, (b - 1) << 11 | (c - 1) << 20 | 7 << 29))
        rows.sort()
        block = rows[0][0] // 1024
        previous = block * 1024
        words = [prop | (len(rows) - 1) << 12 | block << 16]
        for a, fields in rows:
            words.append(fields | (a - previous))
            previous = a
        yield struct.pack(f'<{len(words)}I', *words), _bounds(points(data[3], v * 12) for v in vertices)


def convert_world(scene, target, mapping, name_offsets, *, instances=None):
    """Return {lump_id: bytes} for a fresh world. Never alter caller buffers."""
    return _convert(scene, target, mapping, name_offsets, surface_mapping(scene, mapping), instances)


def _convert(scene, target, mapping, name_offsets, surfaces, instances=None, *, prop_bounds=None, indexed=False):
    model = bytearray(target[14])
    # The standalone analysis CLI can intentionally bind just model zero.
    # Receipt callers supply the complete model table, including empty slots.
    inline = () if len(model) == 64 and not indexed else scene.inline_bindings
    names = target[15]
    props = bytearray(target[17])
    positions = target[3]
    contents = bytearray(target.get(16, b''))
    if (
        len(model) != 64 * (1 + len(inline))
        or len(positions) % 12
        or len(props) % 8
        or len(props) > 4096 * 8
        or len(contents) % 4
        or len(contents) > 1024
        or target.get(18)
        or target.get(19)
    ):
        raise ValueError('Expected fresh S3 render base with aligned tables')
    masks = {m: i for i, (m,) in enumerate(struct.iter_unpack('<I', contents))}
    if any(i >= len(contents) // 4 for i in props[3::8]):
        raise ValueError('Missing render contents prefix')
    for _, _, _, at in struct.iter_unpack('<hBBI', props):
        if at >= len(names) or (at and names[at - 1]) or names.find(b'\0', at, at + 4097) < 0:
            raise ValueError('Invalid render property name')
    indices = {bytes(props[i : i + 8]): i // 8 for i in range(0, len(props), 8)}
    by_source = {}
    if instances is not None:
        if (
            not isinstance(instances, WorldInstanceBindings)
            or instances.source_sha256 != scene.source_sha256
            or instances.canonical_payload_sha256 != hashlib.sha256(target[35]).hexdigest()
        ):
            raise ValueError('Instance provenance mismatch')
        by_source = {item.source_ordinal: item for item in instances.instances}
        if len(by_source) != len(instances.instances):
            raise ValueError('Ambiguous instance binding')

    def intern(mask):
        if mask not in masks:
            if len(contents) >= 1024:
                raise ValueError('World contents index overflow')
            masks[mask] = len(contents) // 4
            contents.extend(struct.pack('<I', mask))
        return masks[mask]

    def route(material):
        if material not in surfaces:
            raise ValueError(f'Missing physical surface {material}')
        try:
            offset = name_offsets[material]
        except (KeyError, IndexError) as exc:
            raise ValueError(f'Missing target name offset for surface {material}') from exc
        if (
            type(offset) is not int
            or not 0 <= offset < len(names)
            or (offset and names[offset - 1])
            or names.find(b'\0', offset, offset + 4097) <= offset
        ):
            raise ValueError('Invalid target material offset')
        row = struct.pack('<hBBI', *surfaces[material], intern(mask), offset)
        if row not in indices:
            if len(props) >= 4096 * 8:
                raise ValueError('Physical property index overflow')
            indices[row] = len(props) // 8
            props.extend(row)
        return indices[row]

    def prop_solid(index):
        # Serialized S3 rows follow the game lump header and the 128-byte model names.
        data = target[35]
        at = 36 + 128 * struct.unpack_from('<I', data, 20)[0] + 64 * index
        return data[at + 0x1E]

    leaves = bytearray()
    nodes = bytearray()
    if indexed and positions != scene.tables[3]:
        raise ValueError('Indexed collision requires unchanged source positions')
    if indexed and any(row[6] == 0 for row in struct.iter_unpack('<6H4I4f', scene.tables[69])):
        indexed = False
    if not indexed or len(positions) <= 12:
        positions = bytearray(positions)
    if indexed:
        base = 1
        if len(positions) <= 12:
            positions.extend(bytes(24))
    else:
        positions.extend(bytes(12))
        base = len(positions) // 12

    def add(kind, data, box):
        if len(box) != 3 or any(
            len(pair) != 2 or not all(map(math.isfinite, pair)) or pair[0] > pair[1] for pair in box
        ):
            raise ValueError('Invalid physical bounds')
        address = len(leaves) // 4 - leaf_base
        if address >= NODE_ADDRESS_LIMIT:
            raise ValueError('World leaf address exceeds its 24-bit field')
        items.append((kind, address, box, mask))
        leaves.extend(data)

    # Only halfspace recovery is independent. Property interning and offsets
    # must follow the original binding order, including interleaved tricolls.
    models = (scene.bindings, *inline)
    count = sum(binding.kind == 0 for bindings in models for binding in bindings)
    workers = min(61, pool_workers(None, (count + 31) // 32, worker_mib=96))
    with ProcessPoolExecutor(workers) if workers > 1 else nullcontext() as pool:
        brushes = _brushes(scene, models, mapping, pool)
        for ordinal, bindings in enumerate(models):
            items = []
            leaf_base = len(leaves) // 4
            for binding in bindings:
                index, mask = binding.source_index, binding.mapped_contents
                if mask is None:
                    raise ValueError(f'Unresolved source contents {binding.source_contents:#x}')
                if binding.kind == 0:
                    try:
                        planes, shape = next(brushes)
                        add(
                            8,
                            *_convex(
                                planes,
                                shape,
                                mapping.get('convex_position_tolerance'),
                                route,
                                mapping.get('convex_edge_cleanup', False),
                            ),
                        )
                    except ValueError as exc:
                        raise ValueError(f'CM brush {index} - {exc}') from exc
                elif binding.kind == 2:
                    if indexed:
                        for data, box in _indexed_batches(scene, index, base, route):
                            add(4, data, box)
                        continue
                    source = scene.tricoll_triangles(index)
                    batch = list(islice(source, 16))
                    if not batch:
                        raise ValueError('Empty referenced tricoll')
                    while batch:
                        block, first = divmod(len(positions) // 12 - base, 1024)
                        header = route(batch[0].source_material) | (len(batch) - 1) << 12 | block << 16
                        words = [header]
                        points = []
                        for tri in batch:
                            if len(set(tri.indices)) != 3:
                                raise ValueError('Repeated tricoll vertex')
                            points.extend(tri.positions)
                            # ABC and all edges enabled per map_world_collision_target.
                            words.append(first | 1 << 20 | 7 << 29)
                            first = 3
                        for point in points:
                            positions.extend(struct.pack('<3f', *point))
                        add(4, struct.pack(f'<{len(words)}I', *words), _bounds(points))
                        batch = list(islice(source, 16))
                elif binding.kind == 3:
                    if prop_bounds is not None and index in prop_bounds:
                        prop, solid, box = index, prop_solid(index), prop_bounds[index]
                    else:
                        item = by_source.get(index)
                        if item is None:
                            raise ValueError(f'Missing solid prop binding {index}')
                        prop, solid, box = item.target_ordinal, item.solid, item.bounds
                    leaf = prop_leaf(prop, solid)
                    if leaf is not None:
                        add(9, leaf, box)
                else:
                    raise ValueError('Unknown CM primitive')
            if items:
                tree, bounds, scale = _hierarchy(items, intern)
            elif ordinal or inline:
                # Empty, render-only model. All four lanes must be inactive.
                tree = struct.pack('<8h', *([1] * 4 + [-1] * 4)) * 3 + struct.pack('<4I', intern(0), 0, 0x11, 0x11)
                bounds, scale = (), 1 / 65536
            else:
                raise ValueError('No world collision bindings')
            at = ordinal * 64
            struct.pack_into('<4I4f', model, at + 32, len(nodes) // 64, leaf_base, base, 0, 0, 0, 0, scale)
            nodes.extend(tree)
            for a, (lo, hi) in enumerate(bounds):
                lower = struct.unpack_from('<f', model, at + a * 4)[0]
                upper = struct.unpack_from('<f', model, at + 12 + a * 4)[0]
                if not math.isfinite(lower) or not math.isfinite(upper) or lower > upper:
                    raise ValueError('Invalid render world bounds')
                struct.pack_into('<f', model, at + a * 4, min(lower, math.floor(lo)))
                struct.pack_into('<f', model, at + 12 + a * 4, max(upper, math.ceil(hi)))
    if not props:
        raise ValueError('World requires a physical or render property table')
    if len(positions) == base * 12:
        positions.extend(bytes(12))
    return {
        3: bytes(positions),
        14: bytes(model),
        16: bytes(contents),
        17: bytes(props),
        18: bytes(nodes),
        19: bytes(leaves),
    }


def convert_bsp(path, target, mapping, name_offsets, *, instances=None):
    report, tables = inspect_collision(path, max_rows=1)
    scene = build_source_scene(report['source_sha256'], tables)
    return convert_world(scene, target, mapping, name_offsets, instances=instances)


def main(argv=None):
    """Write analysis lump replacements for a single-model binding base."""
    import argparse
    import json
    from pathlib import Path
    from map_world_collision_bsp import load_binding_base
    from map_world_collision_props import resolve_instance_bindings

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--input', required=True, help='Decoded TF|2 BSP37')
    parser.add_argument('--world-binding-base', required=True, type=Path)
    parser.add_argument('--world-binding-name-map', required=True)
    parser.add_argument('--surface-mapping', required=True, type=Path)
    parser.add_argument('--convex-position-tolerance', type=float, required=True)
    parser.add_argument('--instance-serialization')
    parser.add_argument('--instance-model-bindings')
    parser.add_argument('--allow-unverified-instance-bounds', action='store_true')
    parser.add_argument('--out', required=True, type=Path, help='New analysis directory')
    args = parser.parse_args(argv)
    if not 0 <= args.convex_position_tolerance <= 1:
        parser.error('Position tolerance must be within 0..1')
    if args.surface_mapping.stat().st_size > 8 * 1024 * 1024:
        parser.error('Surface mapping exceeds 8 MiB')
    mapping = json.loads(args.surface_mapping.read_text(encoding='utf8'))
    if not isinstance(mapping, dict):
        parser.error('Expected a surface mapping object')
    mapping['convex_position_tolerance'] = args.convex_position_tolerance
    report, tables = inspect_collision(args.input, max_rows=1)
    scene = build_source_scene(report['source_sha256'], tables)
    path = args.world_binding_base
    base = load_binding_base(path, args.world_binding_name_map)
    target = {
        3: base['render_positions'],
        15: base['material_names'],
        17: base['render_properties'],
        35: base.get('canonical_static_props', b''),
    }
    with path.open('rb') as stream:
        header = stream.read(2064)
        size = path.stat().st_size
        for number, limit in ((14, 64), (16, 1024)):
            at, n, version, compressed = struct.unpack_from('<4I', header, 16 + 16 * number)
            if n > limit or (n and (version or compressed or not 2064 <= at <= size - n)):
                parser.error(f'Invalid world base descriptor {number}')
            stream.seek(at)
            target[number] = stream.read(n)
        stream.seek(0)
        base_hash = hashlib.file_digest(stream, 'sha256').hexdigest()
    # As in apply_world_collision_packet, 18/19 are full replacements.
    # The single-model restriction prevents dangling references from submodels.
    instances = None
    if args.instance_serialization or args.instance_model_bindings:
        if not (args.instance_serialization and args.instance_model_bindings):
            parser.error('Both instance serialization and model bindings are required')
        instances = resolve_instance_bindings(
            scene,
            args.instance_serialization,
            args.instance_model_bindings,
            target[35],
            allow_unverified_bounds=args.allow_unverified_instance_bounds,
        )
    result = convert_world(scene, target, mapping, base['target_material_name_offsets'], instances=instances)
    manifest = dict(
        source_sha256=scene.source_sha256,
        base_sha256=base_hash,
        analysis_only=True,
        engine_ready=False,
        contact_verified=False,
        instance_bounds_verified=False,
        world_bindings=len(scene.bindings),
        convex_position_tolerance=args.convex_position_tolerance,
        replacements=[],
    )
    args.out.mkdir()
    for number, data in result.items():
        name = f'{path.name}.{number:04x}.bsp_lump'
        with (args.out / name).open('xb') as stream:
            stream.write(data)
        manifest['replacements'].append(
            dict(lump=number, file=name, bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
        )
    with (args.out / 'collision.json').open('x', encoding='utf8') as stream:
        json.dump(manifest, stream, indent=2)
    print(json.dumps(manifest))


if __name__ == '__main__':
    main()
