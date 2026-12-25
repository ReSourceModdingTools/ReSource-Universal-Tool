"""Build a faithful isolated menu spotlight extension for an existing S3 map.

Original gameplay entity bytes, world-light records and tweak-map entries remain
unchanged. Five source compiled spotlight records and their native tweak entries
are appended. No renderer change, world environment replacement or point light.
"""

from pathlib import Path
import argparse, struct, json
from .merge_menu_lighting_entities import build, entities, spot_lights
from .bsp_profile import BSP, L, MENU, lump_name, read_entry, entry_offset, check_header, check_stride, get, put

WL, TWEAK = L.world_lights, L.tweak_lights
STRIDE = WL.stride


def dormant_spots(source_world, rows):
    """The compiled record of each spotlight entity, dormant, and its row in the source. Returns (records, rows)."""
    # Compiled spot records, decoded once for every authored spotlight row.
    spots = []
    for i in range(len(source_world) // STRIDE):
        record = source_world[i * STRIDE : (i + 1) * STRIDE]
        if get(WL, 'type', record) == WL.types.spot:
            spots.append((i, record, get(WL, 'origin', record)))
    additions = []
    matches = []
    for row in rows:
        origin = tuple(float(v) for v in row['origin'].split())
        found = [(i, record) for i, record, point in spots if all(abs(a - b) < 0.01 for a, b in zip(origin, point))]
        if len(found) != 1:
            raise ValueError('Source spotlight does not uniquely match an authored compiled record')
        i, record = found[0]
        inactive = bytearray(record)
        # Keep new map lights dormant until the menu opens. Native setters
        # restore exact source range and allocate the authored shadow policy.
        dormant = MENU.dormant_light
        put(WL, 'radius', inactive, 0, dormant.radius)
        clear = sum(getattr(WL.flags, f) for f in dormant.clear_flags)
        put(WL, 'flags', inactive, 0, get(WL, 'flags', inactive) & ~clear)
        additions.append(bytes(inactive))
        matches.append(i)
    return additions, matches


def emit(source_dir, target_dir, out_dir):
    source = Path(source_dir)
    target = Path(target_dir)
    out = Path(out_dir)
    bsps = list(target.glob('*.bsp'))
    if len(bsps) != 1:
        raise ValueError('Provide one extracted target map directory')
    bsp = bsps[0]
    name = bsp.stem
    world = Path(lump_name(WL.id, bsp))
    mapping = Path(lump_name(TWEAK.id, bsp))
    env = target / (name + '_env.ent')
    if not env.exists():
        raise ValueError('Copy the original target env alongside its BSP/lumps')
    source_bsps = list(source.glob('*.bsp'))
    if len(source_bsps) != 1:
        raise ValueError('Provide one extracted source map directory')
    source_bsp = source_bsps[0]
    source_name = source_bsp.stem
    source_env = source / (source_name + '_env.ent')
    source_world = Path(lump_name(WL.id, source_bsp)).read_bytes()
    raw_world = world.read_bytes()
    raw_map = mapping.read_bytes()
    header = bytearray(bsp.read_bytes())
    check_header(header)
    check_stride(WL, source_world, raw_world)
    check_stride(TWEAK, raw_map)
    for index, data in [(WL.id, raw_world), (TWEAK.id, raw_map)]:
        off, size, version, fourcc = read_entry(header, index)
        if off != 0 or size != len(data) or fourcc != 0:
            raise ValueError('Target requires uncompressed external light lumps with matching header')
    count = len(raw_world) // STRIDE
    map_values = [v for (v,) in struct.iter_unpack(TWEAK.format, raw_map)]
    if any(v < TWEAK.unused or v >= count for v in map_values):
        raise ValueError('Original tweak map points outside original worldlight array')
    rows = spot_lights(entities(source_env.read_bytes()))
    additions, matches = dormant_spots(source_world, rows)
    if count + len(additions) > WL.max_count:
        raise ValueError('Native worldlight count limit exceeded')
    maps = out / 'maps'
    maps.mkdir(parents=True, exist_ok=True)
    env_report = build(source_env, env, maps / env.name, len(map_values))
    expected = list(range(len(map_values), len(map_values) + len(rows)))
    if env_report['new_tweak_indices'] != expected:
        raise ValueError('Entity tweak slots do not align with compiled tweak table')
    env_report['requires_native_tweak_index_registration_verification'] = False
    env_report['compiled_tweak_mapping_constructed'] = True
    (maps / (env.name + '.merge.json')).write_text(json.dumps(env_report, indent=2) + '\n')
    new_world = raw_world + b''.join(additions)
    new_map = raw_map + b''.join(struct.pack(TWEAK.format, v) for v in range(count, count + len(rows)))
    length = BSP.header.lump_entry_fields.index('length') * struct.calcsize('<I')
    for index, data in [(WL.id, new_world), (TWEAK.id, new_map)]:
        struct.pack_into('<I', header, entry_offset(index) + length, len(data))
    (maps / world.name).write_bytes(new_world)
    (maps / mapping.name).write_bytes(new_map)
    (maps / bsp.name).write_bytes(header)
    report = {
        'source_map': source_name,
        'target_map': name,
        'profile': '%s%d/%d-byte-worldlights/int32-tweakmap' % (BSP.magic, BSP.version, STRIDE),
        'source_spot_record_indices': matches,
        'preserved_worldlight_bytes': len(raw_world),
        'preserved_tweakmap_bytes': len(raw_map),
        'new_worldlight_indices': list(range(count, count + len(rows))),
        'new_tweak_indices': expected,
        'header_modified_fields': ['LUMP_WORLD_LIGHTS.length', 'LUMP_TWEAK_LIGHTS.length'],
        'source_record_dormant_changes': ['radius=%g before menu open' % MENU.dormant_light.radius]
        + ['%s flag cleared before activation' % f for f in MENU.dormant_light.clear_flags],
        'sun_or_environment_volume_changed': False,
        'target_env_report': env_report,
        'native_runtime_verified': False,
        'installed': False,
    }
    (out / 'map-light-merge.json').write_text(json.dumps(report, indent=2) + '\n')
    return report


if __name__ == '__main__':
    p = argparse.ArgumentParser()
    p.add_argument('--source-maps', required=True)
    p.add_argument('--target-maps', required=True)
    p.add_argument('--out', required=True)
    a = p.parse_args()
    print(json.dumps(emit(a.source_maps, a.target_maps, a.out), indent=2))
