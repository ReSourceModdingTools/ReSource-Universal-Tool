"""Original authored two-layer world provider using the existing native32 WLD route."""

import json
import struct
from hashlib import sha256
from pathlib import Path

from import_compatible_wld import write_world_depth
from import_cut_color_wld import write_world_color, color_state, DEPTH_PASSES, BLEND
from import_cut_depth_skn import SOURCE_STATE, ZERO_LINKS
from material_creator import save_project, pack_project, publish_project
from rut_scratch import TemporaryDirectory

ROLES = {'0': 'albedoTexture', '1': 'normalTexture', '2': 'glossTexture', '3': 'specularTexture'}


def read_layer(row):
    recipe = Path(row['material']).resolve(strict=True)
    data = json.loads(recipe.read_text(encoding='utf-8-sig'))
    if data.get('shaderType') != 'wldc' or set(data.get('$textures', {})) != set(ROLES):
        raise ValueError(
            'Each layer must be a converted opaque four-map WLDC recipe; cutout/detail/translucent graphs need a '
            'separate composition'
        )
    glue2 = int(str(data.get('glueFlags2', '0')), 0)
    if glue2 != 0x100000 or int(str(data.get('depthStencilFlags', '0')), 0) not in (0x17, 0x5):
        raise ValueError('Layer state is not the existing opaque world material profile')
    constants = recipe.with_suffix('.uber').read_bytes()
    if len(constants) != 544:
        raise ValueError('Converted world layer requires its actual 544-byte material constants')
    root = Path(row['assets']).resolve(strict=True)
    textures = {}
    for slot in ROLES:
        raw = row.get('textures', {}).get(slot)
        path = (
            Path(raw).resolve(strict=True)
            if raw
            else (root / data['$textures'][slot]).with_suffix('.dds').resolve(strict=True)
        )
        if not path.is_file():
            raise ValueError('Converted layer DDS is missing: ' + str(path))
        textures[slot] = path
    return recipe, data, constants, textures


def prepare(request, packer=None):
    rows = request['layers']
    if not isinstance(rows, list) or len(rows) != 2:
        raise ValueError('Native authored blending currently supports exactly two layers')
    if any(not isinstance(row.get('name'), str) or not row['name'] for row in rows):
        raise ValueError('Each selected layer needs its original material name')
    layers = [read_layer(row) for row in rows]
    # The reused shader has one common material-constant block. Do not silently
    # substitute another layer's tint, UV transform, or lighting parameters.
    constants = [bytearray(row[2]) for row in layers]
    for buffer in constants:
        struct.pack_into('<f', buffer, 24, 0)  # layerBlendRamp: weight = COLOR.a exactly.
    if constants[0] != constants[1]:
        raise ValueError(
            'These layers use different material constants; bake/compose those parameters before using the shared '
            'two-layer world shader'
        )
    output = Path(request['output']).resolve()
    if output.exists():
        raise FileExistsError('Choose a fresh authored blend output directory')
    output.parent.mkdir(parents=True, exist_ok=True)
    package_name = request['package']
    name = request['material']
    roles = ROLES | {
        '22': 'layerBlendTexture',
        '23': 'albedo2Texture',
        '24': 'normal2Texture',
        '25': 'gloss2Texture',
        '26': 'spec2Texture',
    }
    textures = dict(layers[0][3])
    textures['22'] = textures['2']  # Mask is unused when ramp is zero; reuse a genuine source texture.
    for source, target in zip(('0', '1', '2', '3'), ('23', '24', '25', '26')):
        textures[target] = layers[1][3][source]
    with TemporaryDirectory(prefix='.authored-world-blend-', dir=output.parent) as temp:
        folder = Path(temp)
        wrapper = write_world_color(
            folder,
            cut=False,
            extra_flags=b'#define RESOURCE_WLD_LAYERED 1\n#define RESOURCE_WLD_MAPPED_FOG 1\n',
            material_texture_count=27,
        )
        state = color_state(layers[0][1], True) | {'$textures': roles, '$textureTypes': roles}
        # Stage the complete graph and publish it with one rename, so a failure
        # never leaves a partial project in the requested output directory.
        staged = folder / 'project'
        manifest = save_project(staged, package_name, name, state, bytes(constants[0]), wrapper, textures)
        build = json.loads(manifest.read_text(encoding="utf-8"))
        assets = staged / 'assets'
        primary_entry = build['files'].pop()
        primary_path = (assets / primary_entry['_path']).with_suffix('.json')
        primary = json.loads(primary_path.read_text(encoding="utf-8"))

        def add_shader(path):
            route = 'shaderset/' + path.stem + '.rpak'
            target = (assets / route).with_suffix('.msw')
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(path.read_bytes())
            build['files'].append({'_type': 'shds', '_path': route, '$guid': path.stem})
            return path.stem

        shaders = {vsm: add_shader(write_world_depth(folder, vsm)) for vsm in (False, True)}
        links = {}
        for field, suffix, raster in DEPTH_PASSES:
            vsm = suffix == 'vsm'
            route = f'material/{name}_depth_{suffix}_wldc.rpak'
            value = (
                SOURCE_STATE
                | ZERO_LINKS
                | {
                    'name': name + '_depth_' + suffix,
                    'shaderType': 'wldc',
                    'shaderSet': shaders[vsm],
                    'features': '0xAC1A5D6F',
                    'glueFlags': '0x10200090' if vsm else '0x10200010',
                    'rasterizerFlags': raster,
                    'blendStates': BLEND if vsm else ['0x0'] * 8,
                    'samplers': '0x300',
                    'width': 0,
                    'height': 0,
                    'depth': 0,
                    'surfaceProp': primary.get('surfaceProp', 'default'),
                    'surfaceProp2': primary.get('surfaceProp2', ''),
                }
            )
            path = (assets / route).with_suffix('.json')
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(json.dumps(value, indent=2), encoding="utf-8")
            path.with_suffix('.uber').write_bytes(bytes(544))
            build['files'].append({'_type': 'matl', '_path': route})
            links[field] = route
        primary.update(links)
        color_route = f'material/{name}_colpass_wldc.rpak'
        color = (
            primary
            | color_state(layers[0][1], False)
            | links
            | {
                'name': name + '_colpass',
                '$textures': primary['$textures'],
                '$textureTypes': roles,
                'textureSlotCount': 27,
                'width': primary['width'],
                'height': primary['height'],
            }
        )
        path = (assets / color_route).with_suffix('.json')
        path.write_text(json.dumps(color, indent=2), encoding="utf-8")
        path.with_suffix('.uber').write_bytes(bytes(constants[0]))
        build['files'].append({'_type': 'matl', '_path': color_route})
        primary['$colpassMaterial'] = color_route
        primary_path.write_text(json.dumps(primary, indent=2), encoding="utf-8")
        build['files'].append(primary_entry)
        build.update(assetsDir=str(output / 'assets'), outputDir=str(output / 'output'))
        manifest.write_text(json.dumps(build, indent=2), encoding="utf-8")
        publish_project(staged, output)
        manifest = output / 'build.json'
    packed = bool(request.get('pack', True))
    if packed:
        if packer is None:
            raise ValueError('The bundled RPAK packer is unavailable; generated project remains available')
        pack_project(manifest, Path(packer))
    package = output / 'output' / (package_name + '.rpak')
    if packed and not package.is_file():
        raise ValueError('Material packing did not produce the declared package')
    report = dict(
        schema='resource-authored-world-blend-provider-v1',
        layers=[r['name'] for r in rows],
        runtime_material=name + '_wldc',
        material_route=f'material/{name}_wldc.rpak',
        manifest=str(manifest),
        package=str(package),
        packed=packed,
        weight_channel='native32-COLOR.a',
        weight_component=1,
        source_color_preserved_in_ir=True,
        geometry_profile='s3-native32-world',
        runtime_verified=False,
        source_recipes=[dict(path=str(row[0]), sha256=sha256(row[0].read_bytes()).hexdigest()) for row in layers],
        physical_surface_layer=0,
    )
    if 'object' in request:
        report['object'] = request['object']
    if packed:
        report['package_sha256'] = sha256(package.read_bytes()).hexdigest()
    receipt = output / 'blend-provider.json'
    receipt.write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    return report | {'provider': str(receipt)}
