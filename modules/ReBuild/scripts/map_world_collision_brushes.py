"""Original source-bound transport for verified native brush-volume pieces.

This is an experimental component transport, not a complete BSP or permission
to publish. Internal split/contact semantics remain explicitly unverified.
"""

import hashlib
import json
import struct
import mmap
import math

from map_world_collision_target import surface_mapping, _brush_component, _validate_brush, source_brush_planes
from map_world_collision_partition import partition_brush, BrushPartition, validate_brush_partition
from map_world_collision_scene import BrushPlane

MAGIC = b'RSCBR01\0'
MAX_PAYLOAD = (1 << 64) - 1
# The transport header stores the metadata length as a u32 ('<I'): that field
# width is the real format maximum.
MAX_METADATA = 0xFFFFFFFF


def prepare_brush(scene, binding, mapping):
    if mapping.get('convex_edge_cleanup_fallback') and not mapping.get('convex_edge_cleanup'):
        plain = dict(mapping, convex_edge_cleanup_fallback=False)
        try:
            return prepare_brush(scene, binding, plain)
        except ValueError:
            return prepare_brush(scene, binding, dict(plain, convex_edge_cleanup=True))
    surfaces = surface_mapping(scene, mapping)
    original = source_brush_planes(scene, binding.source_index, mapping)

    def compile_piece(planes):
        result = _brush_component(scene, binding, surfaces, mapping, planes_override=planes)
        native, shape, actual, surface, tolerance = result
        _validate_brush(native, shape, actual, surface, binding.mapped_contents, tolerance)
        return result

    try:
        encoded = compile_piece(original)
        return BrushPartition(
            ((original, encoded),),
            {'piece': 0},
            0,
            2 * mapping['convex_position_tolerance'],
            0,
            False,
            'longest-axis',
            mapping.get('convex_edge_cleanup', False),
        )
    except ValueError as refused:
        internal = mapping.get('convex_partition_internal_source_surface')
        if internal is None:
            raise refused
    failures = []
    for policy in ('native-lookahead', 'longest-axis'):
        try:
            return partition_brush(
                original,
                position_tolerance=mapping['convex_position_tolerance'],
                internal_source_material=internal,
                compile_piece=compile_piece,
                split_policy=policy,
                edge_cleanup=mapping.get('convex_edge_cleanup', False),
            )
        except ValueError as refused:
            failures.append(policy + ': ' + str(refused))
    raise ValueError('; '.join(failures))


def encode_brush_components(scene, mapping):
    payload = bytearray()
    rows = []
    blocked = []
    for binding in scene.bindings:
        if binding.kind != 0:
            continue
        identity = dict(source_index=binding.source_index, contents_index=binding.contents_index)
        try:
            partition = prepare_brush(scene, binding, mapping)
        except ValueError as refused:
            blocked.append(dict(**identity, reason=str(refused)))
            continue
        pieces = []
        for planes, result in partition.pieces:
            native, shape, _, surface, tolerance = result
            pieces.append(
                dict(
                    offset=len(payload),
                    bytes=len(native),
                    sha256=hashlib.sha256(native).hexdigest(),
                    source_material_indices=list(surface[2]),
                    source_sides=list(shape.source_sides),
                )
            )
            payload.extend(native)
            if len(payload) > MAX_PAYLOAD:
                raise ValueError('Native brush component payload byte budget exceeded')
        rows.append(
            dict(
                **identity,
                pieces=pieces,
                split_tree=partition.split_tree,
                max_depth=partition.max_depth,
                source_core_plane_count=len(source_brush_planes(scene, binding.source_index, mapping)),
                source_hull_plane_count=len(scene.brush_planes(binding.source_index)),
                internal_overlap=partition.internal_overlap,
                internal_source_material=partition.internal_source_material,
                split_policy=partition.split_policy,
                edge_cleanup=partition.edge_cleanup
            )
        )
    meta = dict(
        schema='resource-native-world-brush-components-v1',
        source_sha256=scene.source_sha256,
        source_table_sha256={str(k): hashlib.sha256(v).hexdigest() for k, v in scene.tables.items()},
        mapping=mapping,
        components=rows,
        blocked_bindings=blocked,
        complete=False,
        engine_ready=False,
        contact_verified=False,
    )
    text = json.dumps(meta, separators=(',', ':'), sort_keys=True).encode()
    if len(text) > MAX_METADATA:
        raise ValueError('Native brush component metadata byte budget exceeded')
    return MAGIC + struct.pack('<I', len(text)) + text + payload


def validate_brush_components(data, scene, mapping):
    if (
        not isinstance(data, (bytes, mmap.mmap))
        or not 12 <= len(data) <= 12 + MAX_METADATA + MAX_PAYLOAD
        or data[:8] != MAGIC
    ):
        raise ValueError('Native brush transport header/budget invalid')
    n = struct.unpack_from('<I', data, 8)[0]
    if not 1 <= n <= MAX_METADATA or n > len(data) - 12:
        raise ValueError('Native brush metadata extent invalid')
    meta = json.loads(data[12 : 12 + n])
    payload = memoryview(data)[12 + n :]
    if (
        meta.get('schema') != 'resource-native-world-brush-components-v1'
        or meta.get('source_sha256') != scene.source_sha256
        or meta.get('mapping') != mapping
        or meta.get('source_table_sha256') != {str(k): hashlib.sha256(v).hexdigest() for k, v in scene.tables.items()}
        or any(meta.get(k) is not False for k in ('complete', 'engine_ready', 'contact_verified'))
    ):
        raise ValueError('Native brush source/policy/readiness mismatch')
    source = {(b.source_index, b.contents_index): b for b in scene.bindings if b.kind == 0}
    seen = set()
    cursor = 0
    surfaces = surface_mapping(scene, mapping)
    for row in meta.get('components', []):
        key = (row.get('source_index'), row.get('contents_index'))
        if key not in source or key in seen:
            raise ValueError('Native brush source ownership mismatch')
        seen.add(key)
        binding = source[key]
        original = source_brush_planes(scene, binding.source_index, mapping)
        if row.get('source_core_plane_count', len(original)) != len(original) or row.get(
            'source_hull_plane_count', len(scene.brush_planes(binding.source_index))
        ) != len(scene.brush_planes(binding.source_index)):
            raise ValueError('Native brush source query plane inventory changed')
        descriptors = row.get('pieces')
        planes_by_piece = {}
        edge_cleanup = row.get('edge_cleanup', False)
        if type(edge_cleanup) is not bool or (
            edge_cleanup and not (mapping.get('convex_edge_cleanup') or mapping.get('convex_edge_cleanup_fallback'))
        ):
            raise ValueError('Native brush edge-cleanup policy changed')
        piece_mapping = dict(mapping, convex_edge_cleanup=edge_cleanup)
        if not isinstance(descriptors, list) or not descriptors:
            raise ValueError('Native brush piece count invalid')
        overlap = row.get('internal_overlap')
        if overlap != 2 * mapping['convex_position_tolerance']:
            raise ValueError('Native brush partition overlap changed')
        internal = row.get('internal_source_material')
        if len(descriptors) > 1 and internal != mapping.get('convex_partition_internal_source_surface'):
            raise ValueError('Internal surface policy changed')

        def gather(root, planes):
            # Iterative walk: depth comes from the data; shared/cyclic nodes are refused.
            stack = [(root, planes)]
            seen = set()
            while stack:
                tree, planes = stack.pop()
                if not isinstance(tree, dict) or id(tree) in seen:
                    raise ValueError('Native brush split tree is not a tree')
                seen.add(id(tree))
                if set(tree) == {'piece'}:
                    index = tree['piece']
                    if type(index) is not int or not 0 <= index < len(descriptors) or index in planes_by_piece:
                        raise ValueError('Native brush split ownership invalid')
                    planes_by_piece[index] = planes
                    continue
                if set(tree) != {'axis', 'middle', 'overlap', 'left', 'right'} or tree['overlap'] != overlap:
                    raise ValueError('Native brush split schema invalid')
                axis = tree['axis']
                middle = tree['middle']
                if (
                    type(axis) is not int
                    or not 0 <= axis < 3
                    or type(middle) not in (int, float)
                    or not math.isfinite(middle)
                ):
                    raise ValueError('Native brush split axis/position invalid')
                normal = tuple(float(a == axis) for a in range(3))
                stack.append(
                    (
                        tree['right'],
                        planes + (BrushPlane(tuple(-v for v in normal), -middle + overlap, internal, 0, None),),
                    )
                )
                stack.append((tree['left'], planes + (BrushPlane(normal, middle + overlap, internal, 0, None),)))

        gather(row['split_tree'], original)
        pieces = []
        for index, descriptor in enumerate(descriptors):
            size = descriptor.get('bytes')
            if (
                type(size) is not int
                or size <= 0
                or descriptor.get('offset') != cursor
                or size > len(payload) - cursor
                or index not in planes_by_piece
            ):
                raise ValueError('Native brush piece byte ownership invalid')
            native = payload[cursor : cursor + size]
            cursor += size
            if hashlib.sha256(native).hexdigest() != descriptor.get('sha256'):
                raise ValueError('Native brush piece checksum changed')
            planes = planes_by_piece[index]
            _, shape, actual, surface, tolerance = _brush_component(
                scene, binding, surfaces, piece_mapping, planes_override=planes
            )
            if descriptor.get('source_material_indices') != list(surface[2]) or descriptor.get('source_sides') != list(
                shape.source_sides
            ):
                raise ValueError('Native brush source face/material provenance changed')
            _validate_brush(native, shape, actual, surface, binding.mapped_contents, tolerance)
            pieces.append((planes, native))
        partition = BrushPartition(
            tuple(pieces),
            row['split_tree'],
            row['max_depth'],
            overlap,
            internal,
            False,
            row['split_policy'],
            edge_cleanup,
        )
        validate_brush_partition(partition, original, lambda planes, native: None)
    for row in meta.get('blocked_bindings', []):
        key = (row.get('source_index'), row.get('contents_index'))
        if key not in source or key in seen:
            raise ValueError('Native brush blocker ownership mismatch')
        seen.add(key)
        try:
            prepare_brush(scene, source[key], mapping)
        except ValueError as refused:
            if row.get('reason') != str(refused):
                raise ValueError('Native brush blocker changed')
        else:
            raise ValueError('Supported native brush silently omitted')
    if seen != set(source) or cursor != len(payload):
        raise ValueError('Native brush source or byte coverage incomplete')
    return meta
