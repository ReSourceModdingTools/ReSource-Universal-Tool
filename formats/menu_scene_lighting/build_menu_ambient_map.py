"""Append the authored frontend ambient/probe/sun/cubemap scene to an S3 map.

Consumes an existing five-spotlight stage, never touches the live game.
Source type5 lights and their paired suns form parallel native prefixes.
All affected raw tweak and encoded probe references are remapped together.
"""

import argparse, io, json, struct, zipfile
from pathlib import Path
from .append_source_probes import append as append_probes
from .append_source_cubemap import append as append_cubemap
from .source_menu_environment import (
    choose_translation,
    translated_environment,
    append_shadow_environment,
    append_entities,
    scene_reference,
)
from .compile_menu_volume import append_volumes
from .normalize_worldlight_prefix import normalize as normalize_worldlights, remap_encoded_handles, remap_parent_handles
from .bsp_profile import BSP, L, MENU, lump_name, entry_offset, check_header, check_stride, get

WL = L.world_lights


def _single_bsp(folder):
    """The maps folder must identify one map; picking the first glob hit is order-dependent."""
    found = sorted(Path(folder).glob('*.bsp'))
    if len(found) != 1:
        raise ValueError(f'Expected exactly one .bsp in {folder}, found {len(found)}')
    return found[0]


def build(source_maps, target_maps, spotlight_stage, target_script, target_cubemap, out, tool_root=None):
    source_maps = Path(source_maps)
    target_maps = Path(target_maps)
    stage = Path(spotlight_stage)
    out = Path(out)
    tool_root = Path(tool_root) if tool_root else Path(__file__).resolve().parents[2]
    source = _single_bsp(source_maps)
    target = _single_bsp(target_maps)
    name = target.stem
    lumps = {}

    def lump(p, k):
        # Several steps consume the same unchanged input lumps; read each file once.
        path = Path(lump_name(k, p))
        if path not in lumps:
            lumps[path] = path.read_bytes() if path.exists() else b''
        return lumps[path]

    def tr(b):
        result = bytearray(b)
        o = WL.fields.origin
        for at in range(0, len(result), WL.stride):
            struct.pack_into(
                o.format,
                result,
                at + o.offset,
                *(a + b for a, b in zip(struct.unpack_from(o.format, result, at + o.offset), offset)),
            )
        return bytes(result)

    offset = choose_translation(target_maps, source_maps)
    header = bytearray((stage / 'maps' / target.name).read_bytes())
    check_header(header)
    staged = stage / 'maps' / target.name
    old_world = lump(target, WL.id)
    base_world = Path(lump_name(WL.id, staged)).read_bytes()
    sw = lump(source, WL.id)
    check_stride(WL, old_world, base_world, sw)
    S = WL.stride
    AMB, SUN = WL.types.ambient, WL.types.sun
    types = [get(WL, 'type', old_world, at) for at in range(0, len(old_world), S)]
    ambient = types.count(AMB)
    if types[:ambient] != [AMB] * ambient or AMB in types[ambient:]:
        raise ValueError('Target ambient prefix not contiguous')
    stypes = [get(WL, 'type', sw, at) for at in range(0, len(sw), S)]
    source_ambient = stypes.count(AMB)
    if stypes[:source_ambient] != [AMB] * source_ambient:
        raise ValueError('Source ambient prefix not contiguous')
    new_world = base_world[: ambient * S] + tr(sw[: source_ambient * S]) + base_world[ambient * S :]
    suns = b''.join(sw[i * S : (i + 1) * S] for i, t in enumerate(stypes) if t == SUN)
    new_world += tr(suns)
    raw_tweak = Path(lump_name(L.tweak_lights.id, staged)).read_bytes()
    tweak = [v + source_ambient if v >= ambient else v for (v,) in struct.iter_unpack(L.tweak_lights.format, raw_tweak)]
    changed = {WL.id: new_world, L.tweak_lights.id: b''.join(struct.pack(L.tweak_lights.format, v) for v in tweak)}
    plan = json.loads((stage / 'map-light-merge.json').read_text(encoding='utf-8'))
    # GPU/serialized probe IDs exclude ambient prefix; both shifts cancel.
    encoded = {
        a - source_ambient: b - ambient
        for a, b in zip(plan['source_spot_record_indices'], plan['new_worldlight_indices'])
    }
    PAK, CUBE = L.pakfile, L.cubemaps
    cube_leaf = '/' + PAK.cubemap_entry.rsplit('/', 1)[1]
    with zipfile.ZipFile(io.BytesIO(lump(source, PAK.id))) as cube_source_zip:
        entry = next((n for n in cube_source_zip.namelist() if n.endswith(cube_leaf)), None)
        if entry is None:
            raise ValueError(f'Source pakfile has no {cube_leaf.lstrip("/")} cubemap entry')
        source_cube = cube_source_zip.read(entry)
    original_cube = Path(target_cubemap).read_bytes()
    # The engine picks a cubemap by its sample, and sample N is frame N. A stock map can carry more frames than samples
    # (mp_rr_arena_empty has 25 and 4), left by an earlier build. No sample names them, and the new samples need their place.
    cube_index = len(lump(target, CUBE.id)) // CUBE.stride
    refs = struct.iter_unpack(L.light_probe_refs.format, lump(target, L.light_probe_refs.id))
    if max((ref[4] for ref in refs), default=-1) >= cube_index:
        raise ValueError('A light probe names a cubemap the map does not list')
    cube = append_cubemap(original_cube, source_cube, cube_index)
    keys = (L.light_probe_parent_infos.id, L.light_probes.id, L.light_probe_tree.id, L.light_probe_refs.id)
    # Isolation plane is derived from both probe sets (midway between them).
    changed.update(
        append_probes(
            {k: lump(target, k) for k in keys}, {k: lump(source, k) for k in keys}, offset, encoded, cube_index
        )
    )
    # Native sunlight lookup is ambientCount + environmentIndex, not a search
    # for the next type3 record. Keep source suns beside their ambient partners.
    W, T, P = WL.id, L.tweak_lights.id, L.light_probes.id
    changed[W], changed[T], changed[P], prefix_report = normalize_worldlights(changed[W], changed[T], changed[P])
    R = L.real_time_light_pages.id
    changed[R] = remap_encoded_handles(lump(target, R), prefix_report['rawIndexMap'], ambient + source_ambient)
    # Parent records still address original raw indices before either insertion.
    original_raw_map = {
        i: prefix_report['rawIndexMap'][i + source_ambient if i >= ambient else i] for i in range(len(old_world) // S)
    }
    WP = L.world_light_parent_infos.id
    changed[WP] = remap_parent_handles(lump(target, WP), original_raw_map)
    keys = tuple(
        getattr(L, n).id
        for n in (
            'shadow_environments',
            'csm_aabb_nodes',
            'csm_obj_refs',
            'shadow_mesh_vertices',
            'shadow_mesh_indices',
            'shadow_meshes',
        )
    )
    changed.update(
        append_shadow_environment({k: lump(target, k) for k in keys}, {k: lump(source, k) for k in keys}, offset)
    )
    cube_samples = bytearray(lump(source, CUBE.id))
    for at in range(0, len(cube_samples), CUBE.stride):
        struct.pack_into(
            CUBE.origin_format,
            cube_samples,
            at,
            *(int(a + b) for a, b in zip(struct.unpack_from(CUBE.origin_format, cube_samples, at), offset)),
        )
    changed[CUBE.id] = lump(target, CUBE.id) + cube_samples
    cube_name = PAK.cubemap_entry.format(map=name)
    original_zip = lump(target, PAK.id)
    entries = {}
    if original_zip:
        with zipfile.ZipFile(io.BytesIO(original_zip)) as old:
            entries = {entry.filename: (entry, old.read(entry.filename)) for entry in old.infolist()}
    # A map that keeps its cubemaps as a file beside the BSP gets them back there, not a second time in its pakfile.
    if cube_name in entries:
        archive = io.BytesIO()
        with zipfile.ZipFile(archive, 'w', compression=zipfile.ZIP_STORED) as z:
            for filename, (entry, data) in entries.items():
                if filename != cube_name:
                    z.writestr(entry, data)
            # A fixed timestamp makes identical source inputs reproducible.
            z.writestr(zipfile.ZipInfo(cube_name, date_time=(1980, 1, 1, 0, 0, 0)), cube)
        changed[PAK.id] = archive.getvalue()
    volume_lumps, volume_models, volume_facts = append_volumes(
        source_maps / (source.stem + '_env.ent'),
        {k: lump(target, k) for k in (L.models.id, L.bvh_nodes.id, L.bvh_leaf_data.id)},
        tool_root,
    )
    changed.update(volume_lumps)
    maps = out / 'maps'
    maps.mkdir(parents=True, exist_ok=True)
    for k, data in changed.items():
        struct.pack_into('<II', header, entry_offset(k), 0, len(data))
        (maps / (target.name + f'.{k:04x}.bsp_lump')).write_bytes(data)
    (maps / target.name).write_bytes(header)
    envname = name + '_env.ent'
    env = (stage / 'maps' / envname).read_bytes()
    env = append_entities(
        env,
        translated_environment(
            source_maps / (source.stem + '_env.ent'),
            offset,
            len(lump(target, L.shadow_environments.id)) // L.shadow_environments.stride,
            volume_models,
        ),
    )
    (maps / envname).write_bytes(env)
    (maps / (name + '_script.ent')).write_bytes(
        append_entities(Path(target_script).read_bytes(), [scene_reference(offset)])
    )
    cube_path = out / cube_name
    cube_path.parent.mkdir(parents=True, exist_ok=True)
    cube_path.write_bytes(cube)
    report = {
        'source': source.stem,
        'target': name,
        'translation': offset,
        'sceneAngles': [float(v) for v in MENU.scene_reference.angles.split()],
        'originalAmbientCount': ambient,
        'newAmbientCount': ambient + source_ambient,
        'originalGPUIdsPreserved': False,
        'worldlightPrefix': prefix_report,
        'encodedSourceProbeMapBeforePrefixRemap': encoded,
        'sourceSHUnchanged': True,
        'sourceCubemapIndex': cube_index,
        'changedLumps': list(changed),
        'nativeRuntimeVerified': False,
        'installed': False,
        'runtimeCaveat': (
            'Corrected ambient/sun prefix contract; final rendered appearance requires in-game confirmation.'
        ),
    }
    report['compiledVolumeModels'] = volume_facts
    (out / 'ambient-merge.json').write_text(json.dumps(report, indent=2))
    return report


if __name__ == '__main__':
    p = argparse.ArgumentParser()
    for key in ('source-maps', 'target-maps', 'spotlight-stage', 'target-script', 'target-cubemap', 'out'):
        p.add_argument('--' + key, required=True)
    p.add_argument('--tool-root', default=str(Path(__file__).resolve().parents[2]))
    a = p.parse_args()
    print(
        json.dumps(
            build(
                a.source_maps, a.target_maps, a.spotlight_stage, a.target_script, a.target_cubemap, a.out, a.tool_root
            ),
            indent=2,
        )
    )
