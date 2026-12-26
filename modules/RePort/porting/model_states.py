"""Skins for the looks a Titanfall 2 material proxy gives a model while the game runs.

Season 3 does not run EntityScript and BaseCritColor on a converted material. Titanfall 2 hides the marker on a weak spot and
colors it for each player with them. The converted material is the hidden look; here every model that uses it gets each of its
skins again for every color, and each such skin a name. A client script finds them by name and picks 1 for its own player.
A skin the server or another script sets means the same as before, because the first skins stay as they are.
"""

import copy
import json
from pathlib import Path
import struct

import manifest_core
from studio_skins import SKINS, skin_names
from vmt_recipe_registry import items

# Season 3 studio header (version 54)
LENGTH, TYPES, TEXTURES = 0x50, 0xCC, 0xD0
TEXTURE = '<iQ'


def _json(path):
    return json.loads(Path(path).read_text(encoding='utf-8-sig'))


def _replace(path, data):
    """Files of a project can be links into the work cache, so a changed one is a new file."""
    path = Path(path)
    path.unlink(missing_ok=True)
    path.write_bytes(data)


def _text(data, at):
    return bytes(data[at : data.index(0, at)])


def textures(studio):
    count, table = struct.unpack_from('<II', studio, TEXTURES)
    return [(_text(studio, at + name).decode('utf-8'), guid) for at in range(table, table + 12 * count, 12)
            for name, guid in [struct.unpack_from(TEXTURE, studio, at)]]


def state_name(state, name):
    """The name of a skin in a state. Without a state it keeps its name."""
    return '_'.join(filter(None, (state, name)))


def stateless(names):
    """How many of the skins with these names come before the first state: each state has that many again."""
    return next((names.index(state) for state, _ in items('weak_spot_colors') if state in names), len(names))


def with_states(studio, states):
    """The model with all its skins again for each of states, (name, {material GUID: (material name, GUID)})."""
    studio = bytearray(studio)
    if studio[:8] != b'IDST\x36\0\0\0' or struct.unpack_from('<I', studio, LENGTH)[0] != len(studio):
        raise ValueError('Not a finished Season 3 model')
    have = textures(studio)
    types_at, = struct.unpack_from('<I', studio, TYPES)
    types = list(studio[types_at : types_at + len(have)])
    width, count, table = struct.unpack_from('<III', studio, SKINS)
    base = [struct.unpack_from(f'<{width}H', studio, table + 2 * width * i) for i in range(count)]
    names, rows = skin_names(studio), list(base)
    for state, materials in states:
        moved = {}
        for slot, (_, guid) in enumerate(have):
            if guid in materials:
                moved[slot] = len(types)
                types.append(types[slot])
                have = [*have, materials[guid]]
        rows += [tuple(moved.get(v, v) for v in row) for row in base]
        names += [state_name(state, names[i]) for i in range(count)]

    def append(data):
        studio.extend(b'\0' * (-len(studio) % 4))
        studio.extend(data)
        return len(studio) - len(data)

    types_at, table = append(bytes(types)), append(bytes(12 * len(have)))
    skins = append(b''.join(struct.pack(f'<{width}H', *row) for row in rows))
    offsets = append(bytes(4 * (len(rows) - 1)))
    for i, name in enumerate(names[1:]):
        struct.pack_into('<i', studio, offsets + 4 * i, append(name.encode() + b'\0'))
    for i, (name, guid) in enumerate(have):
        at = table + 12 * i
        struct.pack_into(TEXTURE, studio, at, append(name.encode() + b'\0') - at, guid)
    struct.pack_into('<III', studio, TYPES, types_at, len(have), table)
    struct.pack_into('<III', studio, SKINS, width, len(rows), skins)
    struct.pack_into('<I', studio, LENGTH, len(studio))
    return bytes(studio)


def _variants(receipt, entry, assets):
    """The material in each color: ({state: (name, GUID)}, the new entries of the project)."""
    from porting_core import shader_module
    from port_vmt_proxies import write_wrapper
    from resource_model.identity import asset_guid

    vertex_inputs = shader_module('skinned_frame_policy').use_vertex_profile
    source = (assets / entry).with_suffix('.json')
    material, states, entries = _json(source), {}, []
    for state, color in items('weak_spot_colors'):
        values = copy.deepcopy(receipt['proxy_parameters'])
        values['global_alpha'] = values['weak_spot']['alpha']
        for layer in values['weak_spot']['layers']:
            values['layers'][layer]['tint'] = [c / 255 for c in color]
        values['tint'] = values['layers'][0]['tint']
        with vertex_inputs(receipt['vertex_profile']):
            shader = write_wrapper(
                assets / 'shaderset', values, receipt['frame_atlas'], secondary_atlas=receipt['secondary_frame_atlas'],
                secondary_frame_count=receipt['secondary_frames'], draw_family=receipt['draw_family'])
        route = Path(entry)
        stem, family = route.stem.removesuffix('_' + material['shaderType']), '_' + material['shaderType']
        route = route.with_name(f'{stem}_{state}{family if route.stem.endswith(family) else ""}{route.suffix}').as_posix()
        name = f'{material["name"]}_{state}'
        _replace((assets / route).with_suffix('.json'),
                 (json.dumps({**material, 'name': name, 'shaderSet': shader.stem}, indent=2) + '\n').encode('utf-8'))
        _replace((assets / route).with_suffix('.uber'), source.with_suffix('.uber').read_bytes())
        entries += [{'_type': 'shds', '_path': f'shaderset/{shader.stem}.rpak', '$guid': shader.stem}, {'_type': 'matl', '_path': route}]
        states[state] = name, asset_guid(route)
    return states, entries


def add(run, manifest, data):
    """Give the models of a finished port the skins for their weak spot materials. Returns the names of the changed models."""
    import manifest_core
    from port_dedup import order_entries_for_packing
    from resource_model.identity import asset_guid

    assets, routes = Path(data['assetsDir']), {e['_path'] for e in data['files'] if e['_type'] == 'matl'}
    found, entries = {}, []
    for path in sorted(Path(run).glob('job_*/material-conversion.json')):
        receipt = _json(path)
        if not (receipt.get('proxy_parameters') or {}).get('weak_spot'):
            continue
        for entry in _json(path.with_name('build.json'))['files']:
            if entry['_type'] == 'matl' and entry['_path'] in routes and asset_guid(entry['_path']) not in found:
                found[asset_guid(entry['_path'])], new = _variants(receipt, entry['_path'], assets)
                entries += new
    changed = []
    for model in [e['_path'] for e in data['files'] if e['_type'] == 'mdl_'] if found else ():
        path = (assets / model).with_suffix('.rmdl')
        studio = path.read_bytes()
        used = {guid for _, guid in textures(studio)} & found.keys()
        if used:
            _replace(path, with_states(studio, [(state, {g: found[g][state] for g in used}) for state, _ in items('weak_spot_colors')]))
            changed.append(model)
    if found:
        files = data['files'] + [e for i, e in enumerate(entries) if e not in data['files'] and e not in entries[:i]]
        data['files'] = sorted(order_entries_for_packing(files, assets), key=lambda e: manifest_core.ORDER.get(e['_type'], 999))
        Path(manifest).write_text(json.dumps(data, indent=2), encoding='utf-8')
    return changed
