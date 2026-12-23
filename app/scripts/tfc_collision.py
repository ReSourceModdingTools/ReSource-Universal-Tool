"""Receipt stage for the shared position/model tables and S3 CM replacement."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import math
import struct

from map_native_bsp_collision import STRIDES
from map_tf2_s3_collision import _convert
from map_world_collision_scene import build_source_scene
from map_world_collision_target import surface_mapping
from tfc_container import Lump
from tfc_scene import model_table

BRUSH_POLICY = dict(
    source_brush_plane_policy='native-ray-volume', convex_position_tolerance=0.5, convex_edge_cleanup=True
)


def _instance_bounds(scene, game):
    """Use the source CM broadphase only with unchanged instance ordinals."""
    tables = scene.tables
    result = {}
    props = [b for group in (scene.bindings, *scene.inline_bindings) for b in group if b.kind == 3]
    if not props:
        return result
    if len(game) < 40 or struct.unpack_from('<5I', game) != (1, 0x73707270, 47 << 16, 20, len(game) - 20):
        raise ValueError('Canonical S3 props required for instance leaves')
    at = 24 + 128 * struct.unpack_from('<I', game, 20)[0]
    if at + 12 > len(game):
        raise ValueError('Missing static prop instance table')
    (count,) = struct.unpack_from('<I', game, at)
    if at + 12 + count * 64 + 4 != len(game):
        raise ValueError('Invalid static prop count')
    # Decode each shared geoset once, even when it contains many props.
    seen = set()
    for binding in props:
        for geo in binding.source_geosets:
            if geo in seen:
                continue
            seen.add(geo)
            _, n, raw = struct.unpack_from('<2HI', tables[87], geo * 8)
            first = (raw >> 8) & 0x1FFFFF
            if n == 1:
                primitives = ((geo, raw),)
                slot = 88
            else:
                primitives = ((j, struct.unpack_from('<I', tables[89], 4 * j)[0]) for j in range(first, first + n))
                slot = 90
            for j, word in primitives:
                if word >> 29 != 3:
                    continue
                i = (word >> 8) & 0x1FFFFF
                if i >= count or not game[at + 12 + 64 * i + 30]:
                    raise ValueError(f'Invalid solid prop ordinal {i}')
                if (j + 1) * 16 > len(tables[slot]):
                    raise ValueError('Missing CM prop bounds')
                x, y, z, _, dx, dy, dz, _ = struct.unpack_from('<4h3Hh', tables[slot], 16 * j)
                # Enclose every yaw of the horizontal oriented rectangle.
                radius = math.ceil(math.hypot(dx, dy)) + 1
                box = ((x - radius, x + radius), (y - radius, y + radius), (z - dz - 1, z + dz + 1))
                if i in result:
                    box = tuple((min(a, c), max(b, d)) for (a, b), (c, d) in zip(box, result[i]))
                result[i] = box
    return result


def collision_stage(source, target, *, mapping=None, instances=None):
    from tfc_pipeline import Stage

    for i in STRIDES:
        if source.lumps[i].data and source.lumps[i].version != (2 if i == 66 else int(i in (1, 2, 68, 69))):
            raise ValueError(f'Unsupported TF|2 collision input version at {i}')
    tables = {i: source.lumps[i].data for i in STRIDES}
    scene = build_source_scene(source.digest, tables)
    textures = target[2].data
    if len(textures) != 16 * len(scene.surfaces):
        raise ValueError('Collision requires stable texture ordinals')
    offsets = [at for at, in struct.iter_unpack('<I12x', textures)]
    base = {
        3: tables[3],
        14: model_table(source, len(target[80].data) // 28),
        15: target[15].data,
        17: b'',
        35: target[35].data if 35 in target else b'',
    }
    if mapping is None:
        # The BSP stores flags and material names but no S3 surface catalog
        # IDs. Use the same default as map_bsp_geometry.cpp unless supplied.
        surfaces = {s.index: (((s.raw_texture_flags + 32768) & 65535) - 32768, 0) for s in scene.surfaces}
    else:
        surfaces = surface_mapping(scene, mapping)
    policy = BRUSH_POLICY.copy()
    policy.update(mapping or {})
    bounds = None
    if instances is None:
        bounds = _instance_bounds(scene, base[35])
        if bounds:
            original = source.lumps[35].data
            at = 36 + 128 * struct.unpack_from('<I', base[35], 20)[0]
            for i in bounds:
                pos = at + 64 * i
                if original[pos : pos + 32] != base[35][pos : pos + 32]:
                    raise ValueError('Changed prop order or transform requires instance bindings')
    out = _convert(scene, base, policy, offsets, surfaces, instances, prop_bounds=bounds, indexed=True)
    return Stage(
        'collision',
        tuple(i for i in STRIDES if i not in (2, 43, 44)),
        {i: Lump(data) for i, data in out.items() if data},
    )
