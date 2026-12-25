"""Prepare the light of a source menu scene once, for any map.

Everything that does not depend on the map it goes to is done here. The rest is added when a map is opened, by
formats/scene_light_merge.cpp, which also reads the files made here.
"""

import json
from pathlib import Path
import struct
import zipfile

from .bsp_profile import HANDLE, L, MENU, check_stride, get, lump_name
from .build_menu_lighting_map import dormant_spots
from .compile_menu_volume import append_volumes
from .merge_menu_lighting_entities import entities, spot_entity, spot_lights
from .source_menu_environment import light_reach, scene_reference, translated_environment, vector

FORMAT = 'resource-scene-light-v1'
COPIED = (
    'light_probe_tree', 'light_probe_refs', 'shadow_environments', 'csm_aabb_nodes', 'shadow_mesh_vertices',
    'shadow_mesh_indices', 'shadow_meshes', 'cubemaps',
)  # fmt: skip


def scene_lights(world, spots):
    """Skies, suns in the order of their skies, then the spots. Returns (records, {old row: spot number})."""
    size, types = L.world_lights.stride, L.world_lights.types
    check_stride(L.world_lights, world)
    rows = [world[at : at + size] for at in range(0, len(world), size)]
    kinds = [get(L.world_lights, 'type', row) for row in rows]
    skies = [row for row, kind in zip(rows, kinds) if kind == types.ambient]
    suns = [row for row, kind in zip(rows, kinds) if kind == types.sun]
    if kinds[: len(skies)] != [types.ambient] * len(skies) or len(skies) != len(suns):
        raise ValueError('The scene does not have 1 sun for each sky, skies first')
    records, places = dormant_spots(world, spots)
    return b''.join(skies + suns + records), len(skies), {row: number for number, row in enumerate(places)}


def scene_probes(data, skies, numbers):
    """The probes with the number of the scene's spot in place of each light handle."""
    probe, out = L.light_probes, bytearray(data)
    check_stride(probe, out)
    for at in range(0, len(out), probe.stride):
        for slot in range(probe.slots):
            field = at + probe.fields.handles.offset + slot * struct.calcsize(HANDLE.format)
            if out[at + probe.fields.weights.offset + slot]:
                row = struct.unpack_from(HANDLE.format, out, field)[0] + skies
                if row not in numbers:
                    raise ValueError('A light probe of the scene names a light that is not one of its spots')
                struct.pack_into(HANDLE.format, out, field, numbers[row])
    return bytes(out)


def scene_entities(env, volumes):
    """The entities to add. A value that depends on the map is {kind: number or point} instead of a text."""
    rows = []

    def add(partition, row, **marks):
        rows.append({'partition': partition, 'keys': [[key, marks.get(key, value)] for key, value in row.items()]})

    def point(value):
        return {'origin': [v + 0.0 for v in vector(value)]}

    data = env.read_bytes()
    for number, light in enumerate(spot_lights(entities(data))):
        add('env', spot_entity(light, number, 0), tweak_light_index={'tweak': number})
    index = MENU.environment_index_key
    for row in translated_environment(env, (0.0, 0.0, 0.0), 0, volumes):
        marks = {index: {'environment': int(row[index].lstrip('*'))}, 'origin': point(row['origin'])}
        if 'parentBrushModel' in row:
            marks['model'] = {'model': int(row['model'].lstrip('*'))}
        add('env', row, **marks)
    reference = scene_reference((0.0, 0.0, 0.0))
    add('script', reference, origin=point(reference['origin']))
    return rows


def build_pack(maps, tool_root):
    """{file name: bytes} for the scene whose BSP and lumps are in the folder `maps`."""
    (bsp,) = Path(maps).glob('*.bsp')
    env = bsp.with_name(bsp.stem + '_env.ent')

    def lump(name):
        path = Path(lump_name(getattr(L, name).id, bsp))
        return path.read_bytes() if path.exists() else b''

    if lump('csm_obj_refs'):
        raise ValueError('The shadows of the scene name objects, which cannot be moved to another map')
    spots = spot_lights(entities(env.read_bytes()))
    lights, skies, numbers = scene_lights(lump('world_lights'), spots)
    volumes, indices, _ = append_volumes(env, dict.fromkeys((L.models.id, L.bvh_nodes.id, L.bvh_leaf_data.id), b''), tool_root)
    lumps = {
        L.world_lights.id: lights,
        L.light_probes.id: scene_probes(lump('light_probes'), skies, numbers),
        **{getattr(L, name).id: lump(name) for name in COPIED},
        **volumes,
    }
    bounds = next(r for r in entities(env.read_bytes()) if MENU.volume_bounds_mins_key in r)[MENU.volume_bounds_mins_key]
    data = {
        'format': FORMAT,
        'lightPrefix': MENU.light_alias_prefix,
        'clearance': light_reach(bsp),
        'bottom': vector(bounds)[2],
        'environments': skies,
        'spots': len(spots),
        'entities': scene_entities(env, indices),
    }
    with zipfile.ZipFile(lump_name(L.pakfile.id, bsp)) as archive:
        (cubemap,) = [n for n in archive.namelist() if n.endswith('/' + L.pakfile.cubemap_entry.rsplit('/', 1)[1])]
        files = {'cubemaps.vtf': archive.read(cubemap)}
    files['scene.json'] = (json.dumps(data, indent=1) + '\n').encode()
    return files | {lump_name(number, 'scene'): content for number, content in lumps.items()}
