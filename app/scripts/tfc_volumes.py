"""TF|2 local halfspaces -> S3 type 8 collision and model records."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import base64
import hashlib
import math
import re
import struct
from types import SimpleNamespace


def _encode_partition_piece(shape, tolerance):
    from map_rebuild_collision_provider import encode_convex_leaf

    encode_convex_leaf(shape, surface_index=0, position_tolerance=min(tolerance / 2, tolerance - shape.max_plane_error))
    return shape


def trigger_collision(planes, position_tolerance=0.01, surface=b'TOOLS\\TOOLSTRIGGER', *, pool=None):
    from map_world_collision_convex import recover_convex

    try:
        from map_rebuild_collision_provider import (
            encode_convex_leaf,
            encode_convex_tree,
            encode_bvh_table,
            decode_convex_leaf,
            SurfaceProperty,
        )
    except ModuleNotFoundError as error:
        raise ValueError('Soundscape volumes require the RUT convex BVH encoder: ' + str(error)) from error
    if not planes or sorted(planes) != list(range(len(planes))):
        raise ValueError('Soundscape trigger has no contiguous source brush groups')
    sections = []
    reconstruction_error = 0.0
    for brush in sorted(planes):
        group = planes[brush]
        if sorted(group) != list(range(len(group))):
            raise ValueError('Sparse source soundscape plane ordinals')
        # Unlike the physical brush table, entity planes need not include
        # axial bounds or have any particular order. Clip a temporary enclosing
        # cube and require every remaining face to come from the source.
        if len(group) < 4:
            raise ValueError('Too few halfspaces for a closed trigger')
        seed = [
            SimpleNamespace(normal=tuple(sign if a == axis else 0 for a in range(3)), distance=1e7)
            for axis in range(3)
            for sign in (-1, 1)
        ]
        bounds = seed + [group[i] for i in sorted(group)]
        shape = recover_convex(bounds, position_tolerance=position_tolerance)
        if any(side < 6 for side in shape.source_sides):
            raise ValueError('Unbounded or out-of-range trigger halfspaces')
        reconstruction_error = max(reconstruction_error, shape.max_plane_error)
        # Reserve a common reconstruction budget for all children. The tree
        # applies one encoding tolerance across every brush in this entity.
        # The native signed16 grid and float32 origin impose geometry-sized precision.
        span = max(max(v[a] for v in shape.vertices) - min(v[a] for v in shape.vertices) for a in range(3))
        native_precision = math.sqrt(3) * (span / 65532 + max(abs(x) for v in shape.vertices for x in v) * 2**-23)
        position_tolerance = max(position_tolerance, 2 * native_precision)
        encoding_budget = position_tolerance / 2
        try:
            encode_convex_leaf(shape, surface_index=0, position_tolerance=encoding_budget)
        except ValueError as exc:
            if position_tolerance <= 0:
                raise
            from map_world_collision_partition import partition_trigger_brush, validate_brush_partition

            def collect(current, part):
                if any(side < 6 for side in part.source_sides):
                    raise ValueError('Artificial bounding face on trigger partition')
                sections.append(part)

            partition = partition_trigger_brush(bounds, position_tolerance, _encode_partition_piece, pool)
            validate_brush_partition(partition, bounds, collect)
            reconstruction_error = max(reconstruction_error, *(p.max_plane_error for _, p in partition.pieces))
        else:
            sections.append(shape)
    tree = encode_convex_tree(
        sections,
        surface_indices=[0] * len(sections),
        position_tolerance=max(0.0, position_tolerance - reconstruction_error),
        contents_index=0,
        group_flags=0,
    )
    collision = encode_bvh_table([tree], contents=[0x00EB1280], surfaces=[SurfaceProperty(0x400, 0, 0, surface)])
    points = [v for section in sections for v in section.vertices]
    for offset in tree.leaf_offsets:
        points.extend(decode_convex_leaf(tree.leaves, offset)['vertices'])
    return collision, dict(
        sha256=hashlib.sha256(collision).hexdigest(),
        bytes=len(collision),
        minimum=[min(v[a] for v in points) for a in range(3)],
        maximum=[max(v[a] for v in points) for a in range(3)],
        brushes=len(planes),
        convex_leaves=len(sections),
        position_tolerance=position_tolerance,
        maximum_reconstruction_error=reconstruction_error,
        maximum_encoding_error=tree.max_position_error,
    )


def compile_volume(pairs, tolerance=0.025):
    brushes = {}
    surface = b"TOOLS\\TOOLSTRIGGER"
    for key, value in pairs:
        if key == 'classname' and value == 'trigger_out_of_bounds':
            surface = b'TOOLS\\TOOLSOUT_OF_BOUNDS'
        if not key.startswith('*trigger_'):
            continue
        if key in ('*trigger_bounds_mins', '*trigger_bounds_maxs'):
            continue  # Recompute local bounds including quantization.
        match = re.fullmatch(r'\*trigger_brush_(\d+)_plane_(\d+)', key)
        if not match:
            raise ValueError('Unknown inline trigger key ' + key)
        brush, ordinal = map(int, match.groups())
        plane = tuple(map(float, value.split()))
        if (
            brush >= 64
            or ordinal >= 128
            or len(plane) != 4
            or not all(math.isfinite(x) for x in plane)
            or ordinal in brushes.setdefault(brush, {})
        ):
            raise ValueError('Duplicate or invalid trigger plane')
        brushes[brush][ordinal] = SimpleNamespace(normal=plane[:3], distance=plane[3])
    if not brushes or sorted(brushes) != list(range(len(brushes))):
        raise ValueError('Missing or sparse trigger brushes')
    return trigger_collision(brushes, tolerance, surface)


def attach_volume(pairs, index, tolerance=0.025):
    if not 1 <= index < 4096 or any(k == 'model' or k.startswith('*coll') for k, _ in pairs):
        raise ValueError('Invalid or conflicting inline model allocation')
    collision, stats = compile_volume(pairs, tolerance)
    record = struct.pack('<6f40x', *stats['minimum'], *stats['maximum'])
    result = [[k, v] for k, v in pairs if not k.startswith('*trigger_')]
    result.append(['model', '*' + str(index)])
    encoded = base64.b64encode(collision).decode('ascii')
    result.extend([f'*coll{i//160}', encoded[i : i + 160]] for i in range(0, len(encoded), 160))
    return result, record, dict(model=index, **stats)
