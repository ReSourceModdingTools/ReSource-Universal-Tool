"""Translate authored frontend entities without changing their light values.

These helpers are consumed by the compiled-lighting builder. Entity output alone
is insufficient: matching shadow-environment/probe arrays must also be merged.
"""

import math, json, struct
from pathlib import Path
from .merge_menu_lighting_entities import entities
from .bsp_profile import L, MENU, lump_name, get, check_stride


def vector(value):
    return tuple(float(v) for v in value.split())


def text(values):
    return ' '.join(format(v, '.9g') for v in values)


def shifted(value, offset):
    return text(a + b for a, b in zip(vector(value), offset))


def _read(bsp, lump):
    path = Path(lump_name(lump.id, bsp))
    return path.read_bytes() if path.exists() else b''


def light_reach(bsp):
    """Largest finite radius of the map's local (non ambient/sun) world lights."""
    world = _read(bsp, L.world_lights)
    wl = L.world_lights
    check_stride(wl, world)
    environment = (wl.types.ambient, wl.types.sun)
    return max(
        (
            get(wl, 'radius', world, at)
            for at in range(0, len(world), wl.stride)
            if get(wl, 'type', world, at) not in environment
        ),
        default=0.0,
    )


def choose_translation(target_maps, source_maps, clearance=None):
    """Lift the source scene above all target geometry and probes.

    Clearance defaults to the source scene's largest local light radius so no
    translated light reaches target geometry. The offset is rounded up to a whole
    unit because cubemap sample origins are int32 (profile cubemaps.origin_format).
    """
    target = next(Path(target_maps).glob('*.bsp'))
    vertices = _read(target, L.vertices)
    refs = _read(target, L.light_probe_refs)
    z = L.light_probe_refs.fields.index('z')
    max_z = max(
        [p[2] for p in struct.iter_unpack(L.vertices.format, vertices)]
        + [
            struct.unpack_from(L.light_probe_refs.format, refs, o)[z]
            for o in range(0, len(refs), L.light_probe_refs.stride)
        ]
    )
    source = next(Path(source_maps).glob('*_env.ent'))
    if clearance is None:
        clearance = light_reach(next(Path(source_maps).glob('*.bsp')))
    volume = next(r for r in entities(source.read_bytes()) if MENU.volume_bounds_mins_key in r)
    bottom = vector(volume[MENU.volume_bounds_mins_key])[2]
    return (0.0, 0.0, float(math.ceil(max_z - bottom + clearance)))


def translated_environment(source_env, offset, first_environment, volume_models):
    result = []
    volume_models = iter(volume_models)
    for row in entities(Path(source_env).read_bytes()):
        key = MENU.environment_index_key
        if key not in row:
            continue
        item = dict(row)
        source_index = int(item[key].lstrip('*'))
        item[key] = '*' + str(first_environment + source_index)
        if MENU.volume_bounds_mins_key in row:
            if vector(item.get('origin', '0 0 0')) != (0.0, 0.0, 0.0):
                raise ValueError('Inline source brush requires zero authored origin')
            # S3 requires a compiled collision model. Missing model makes the
            # native parser consume an uninitialized model-index buffer.
            item['model'] = '*' + str(next(volume_models))
            item['origin'] = text(offset)
            item['parentBrushModel'] = '*0'
            for key in tuple(item):
                if key.startswith(MENU.volume_strip_key_prefix):
                    del item[key]
        else:
            item['origin'] = shifted(item['origin'], offset)
        result.append(item)
    return result


def append_entities(original, rows):
    if not original.endswith(b'\0'):
        raise ValueError('Expected native trailing NUL')
    blocks = ''.join(
        '{\n' + ''.join(json.dumps(k) + ' ' + json.dumps(v) + '\n' for k, v in row.items()) + '}\n' for row in rows
    )
    return original[:-1] + blocks.encode() + b'\0'


def scene_reference(offset):
    ref = MENU.scene_reference
    return {
        'classname': ref.classname,
        'script_name': ref.script_name,
        'origin': text(offset),
        'angles': ref.angles,
        'scale': ref.scale,
    }


def append_shadow_environment(target, source, offset):
    """Append the frontend's native opaque floor shadow data and sun directions.

    Strides and relocations come from formats/profiles/formats/rbsp47.json. This source
    has only empty AABBs and opaque triangles, so no material or spatial
    child-tree conversion is needed. Other source layouts fail clearly.
    """
    env, aabb, objs, verts, idx, mesh = (
        L.shadow_environments,
        L.csm_aabb_nodes,
        L.csm_obj_refs,
        L.shadow_mesh_vertices,
        L.shadow_mesh_indices,
        L.shadow_meshes,
    )
    lumps = (env, aabb, objs, verts, idx, mesh)
    t = {l.id: target.get(l.id, b'') for l in lumps}
    s = {l.id: source.get(l.id, b'') for l in lumps}
    for l in lumps:
        check_stride(l, t[l.id], s[l.id])
    if s[objs.id]:
        raise ValueError('Source shadow object references need relocation support')
    base = {l.id: len(t[l.id]) // l.stride for l in lumps}
    environments = bytearray(s[env.id])
    vertices = bytearray(s[verts.id])
    meshes = bytearray(s[mesh.id])
    for at in range(0, len(s[aabb.id]), aabb.stride):
        x, y, z, c0, X, Y, Z, c1 = struct.unpack_from(aabb.format, s[aabb.id], at)
        if not (x > X and y > Y and z > Z and c0 == c1 == 0):
            raise ValueError('Source CSM tree is not empty')
    rebase = [base[getattr(L, name).id] for name in env.relocations]
    for at in range(0, len(environments), env.stride):
        values = struct.unpack_from(env.relocation_format, environments, at)
        struct.pack_into(env.relocation_format, environments, at, *(v + b for v, b in zip(values, rebase)))
    for at in range(0, len(vertices), verts.stride):
        struct.pack_into(
            verts.format, vertices, at, *(a + b for a, b in zip(struct.unpack_from(verts.format, vertices, at), offset))
        )
    for at in range(0, len(meshes), mesh.stride):
        row = dict(zip(mesh.fields, struct.unpack_from(mesh.format, meshes, at)))
        if row['opaque'] != 1 or row['material'] != mesh.no_material:
            raise ValueError('Source uses material-dependent shadow meshes')
        row['first_vertex'] += base[verts.id]
        struct.pack_into(mesh.format, meshes, at, *(row[k] for k in mesh.fields))
    additions = {
        env.id: environments,
        aabb.id: s[aabb.id],
        objs.id: s[objs.id],
        verts.id: vertices,
        idx.id: s[idx.id],
        mesh.id: meshes,
    }
    return {k: t[k] + bytes(additions[k]) for k in additions}
