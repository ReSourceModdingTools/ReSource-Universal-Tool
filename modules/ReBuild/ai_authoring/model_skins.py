"""More skins for a converted model: copies of 1 material in other colors, before the pak is packed.

A skins file: {"model": "models/x.mdl", "material": "name or path of the material", "skins": [null, {"name": "pink",
"tint": [r, g, b], "alpha": 1.0}]}. null keeps the material as converted. The list is the whole skin list of the model.
"""

import copy
import json
import os
from pathlib import Path
import shutil
import struct

# Season 3 studio header (version 54)
LENGTH, TYPES, TEXTURES, SKINS = 0x50, 0xCC, 0xD0, 0xE0
TEXTURE = '<iQ'


def _read(path):
    return json.loads(Path(path).read_text(encoding='utf-8'))


def _write(path, value):
    Path(path).write_text(json.dumps(value, indent=2) + '\n', encoding='utf-8', newline='\n')


def textures(studio):
    count, table = struct.unpack_from('<II', studio, TEXTURES)
    out = []
    for at in range(table, table + 12 * count, 12):
        name, guid = struct.unpack_from(TEXTURE, studio, at)
        out.append((bytes(studio[at + name:studio.index(0, at + name)]).decode('utf-8'), guid))
    return out


def with_skins(studio, slot, materials):
    """The model with 1 skin for each of materials, a list of (name, guid), in the place of texture slot."""
    studio = bytearray(studio)
    if studio[:8] != b'IDST\x36\0\0\0' or struct.unpack_from('<I', studio, LENGTH)[0] != len(studio):
        raise ValueError('Not a finished Season 3 model')
    have = textures(studio)
    types_at, = struct.unpack_from('<I', studio, TYPES)
    width, count, table = struct.unpack_from('<III', studio, SKINS)
    if count != 1:
        raise ValueError(f'The model already has {count} skins')
    base = struct.unpack_from(f'<{width}H', studio, table)
    added = [m for m in dict.fromkeys(materials) if m not in have]
    types = bytes(studio[types_at:types_at + len(have)]) + bytes(studio[types_at + slot:types_at + slot + 1]) * len(added)
    have += added

    def append(data):
        studio.extend(b'\0' * (-len(studio) % 4))
        studio.extend(data)
        return len(studio) - len(data)

    types_at, table = append(types), append(bytes(12 * len(have)))
    skins = append(b''.join(struct.pack(f'<{width}H', *(have.index(m) if v == slot else v for v in base)) for m in materials))
    for i, (name, guid) in enumerate(have):
        at = table + 12 * i
        struct.pack_into(TEXTURE, studio, at, append(name.encode() + b'\0') - at, guid)
    struct.pack_into('<III', studio, TYPES, types_at, len(have), table)
    struct.pack_into('<III', studio, SKINS, width, len(materials), skins)
    struct.pack_into('<I', studio, LENGTH, len(studio))
    return bytes(studio)


def _link(source, target):
    try:
        os.link(source, target)
    except OSError:  # a drive without hard links
        shutil.copyfile(source, target)


def add_skins(manifests, skins_file):
    """The manifests with a changed copy of the one that holds the model: for the change step of tf2port.port_models."""
    from port_vmt_proxies import write_wrapper
    from resource_model.identity import asset_guid

    plan = _read(skins_file)
    stem = Path(plan['model']).stem.casefold()
    manifests = [Path(m) for m in manifests]
    for number, manifest in enumerate(manifests):
        build = _read(manifest)
        assets = Path(build['assetsDir'])
        for model in (e['_path'] for e in build['files'] if e['_type'] == 'mdl_' and Path(e['_path']).stem.casefold() == stem):
            path = assets / model
            studio = path.read_bytes()
            slots = [i for i, (name, _) in enumerate(textures(studio)) if name.casefold().endswith(plan['material'].casefold())]
            if len(slots) != 1:
                raise ValueError(f'{model} uses {plan["material"]} {len(slots)} times')
            name, guid = textures(studio)[slots[0]]
            entry = next(e['_path'] for e in build['files'] if e['_type'] == 'matl' and asset_guid(e['_path']) == guid)
            changed = manifest.parent.with_name(manifest.parent.name + '_skins')
            assets = Path(shutil.copytree(assets, changed / 'assets', copy_function=_link))
            build['assetsDir'] = str(assets)
            path = assets / model
            source = (assets / entry).with_suffix('.json')
            material = _read(source)
            job = next(p.parent for p in manifest.parent.glob('job_*/material-conversion.json') if (p.parent / 'assets' / entry).with_suffix('.json').is_file())
            report = _read(job / 'material-conversion.json')
            rows = []
            for skin in plan['skins']:
                if skin is None:
                    rows.append((name, guid))
                    continue
                values = copy.deepcopy(report['proxy_parameters'])
                values['tint'] = values['layers'][0]['tint'] = list(skin['tint'])
                values['global_alpha'] = skin['alpha']
                shader = write_wrapper(assets / 'shaderset', values, report['frame_atlas'], secondary_atlas=report['secondary_frame_atlas'])
                route = entry.replace(Path(entry).name, Path(entry).name.replace(Path(name).name, f'{Path(name).name}_{skin["name"]}', 1))
                target = (assets / route).with_suffix('.json')
                _write(target, {**material, 'name': f'{name}_{skin["name"]}', 'shaderSet': shader.stem})
                target.with_suffix('.uber').write_bytes(source.with_suffix('.uber').read_bytes())
                shaders = {'_type': 'shds', '_path': f'shaderset/{shader.stem}.rpak', '$guid': shader.stem}
                build['files'] += [e for e in (shaders, {'_type': 'matl', '_path': route}) if e not in build['files']]
                rows.append((f'{name}_{skin["name"]}', asset_guid(route)))
            path.unlink()  # a link to the converted model
            path.write_bytes(with_skins(studio, slots[0], rows))
            _write(changed / manifest.name, build)
            return [*manifests[:number], changed / manifest.name, *manifests[number + 1:]]
    raise ValueError(f'{plan["model"]} is not in this port')
