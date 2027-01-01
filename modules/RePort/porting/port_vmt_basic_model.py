"""Basic VMT model surfaces with validated opaque and scrolling profiles."""

import json
import math
from pathlib import Path
import struct


def _translucent_scroll(parsed, policy):
    values = parsed['values']
    if (
        policy != 'compatible'
        or not values.get('$basetexture')
        or values.keys() - {'$basetexture', '$surfaceprop', '$translucent', '$model'}
        or values.get('$model', '1') != '1'
        or len(parsed['proxies']) != 1
    ):
        raise ValueError('Expected a compatible translucent Basic model with one scrolling texture.')
    proxy = parsed['proxies'][0]
    fields = proxy['values']
    if (
        proxy['name'].casefold() != 'texturescroll'
        or fields.get('texturescrollvar', '').casefold() != '$basetexturetransform'
        or fields.keys() != {'texturescrollvar', 'texturescrollrate', 'texturescrollangle'}
    ):
        raise ValueError('Expected one TextureScroll writer for the Basic model base transform.')
    rate, angle = float(fields['texturescrollrate']), float(fields['texturescrollangle'])
    if not all(math.isfinite(x) and abs(x) <= 1e6 for x in (rate, angle)):
        raise ValueError('Invalid Basic TextureScroll parameters.')
    radians = math.radians(angle)
    return {
        'scroll': (math.cos(radians) * rate, math.sin(radians) * rate),
        'warnings': ['Translated Basic scrolling and opacity with the SKNP translucent card shader.'],
    }


# Inputs the engine writes while the game runs. A translated material keeps the values its VMT declares.
AMMO_INPUTS = {
    'clipammo', 'clipammofraction', 'remainingammo', 'maxcarryammo', 'clipammocolor', 'remainingammocolor',
    'backgroundammocolor', 'progressbar', 'progressbarwithfrac',
}


def _declared_counter(parsed, policy):
    """A translucent ammo display at the values its VMT declares: the digit of the declared count in its atlas."""
    values = parsed['values']
    declared = {v.casefold() for proxy in parsed['proxies'] for v in proxy['values'].values()}
    known = {'$basetexture', '$surfaceprop', '$translucent', '$model', '$decal', '$decalscale', '$selfillummask'}
    if policy != 'compatible' or not values.get('$basetexture') or values.get('$model', '1') != '1':
        raise ValueError('Expected a compatible translucent Basic ammo display.')
    if extra := {key for key in values if key not in known and key not in declared}:
        raise ValueError('Unsupported Basic ammo display fields: ' + ', '.join(sorted(extra)))

    def vector(name):
        numbers = [float(x) for x in values[name.casefold()].strip('[]{} ').split()]
        if not numbers or not all(math.isfinite(x) for x in numbers):
            raise ValueError('Invalid Basic ammo display value ' + name)
        return numbers

    frames, scale, offset = {}, (1.0, 1.0), (0.0, 0.0)
    for proxy in parsed['proxies']:
        name, fields = proxy['name'].casefold(), proxy['values']
        if name in AMMO_INPUTS:
            continue
        if name == 'numericcounteratlasframe':
            count, digit = int(vector(fields['value'])[0]), int(fields['digitindex'])
            if count < 0 or digit < 0:
                raise ValueError('Invalid Basic ammo display digit.')
            frames[fields['resultatlasframeindexvar'].casefold()] = count // 10**digit % 10
        elif name == 'textureatlas' and fields['resultvar'].casefold() == '$basetexturetransform':
            size, start = vector(fields['framesize']), vector(fields['framestart'])
            start = [frames.get(f"{fields['framestart'].casefold()}[{axis}]", value) for axis, value in enumerate(start)]
            if len(size) != 2 or len(start) != 2 or min(size) <= 0:
                raise ValueError('Invalid Basic ammo display atlas.')
            scale, offset = tuple(1 / x for x in size), tuple(x / n for x, n in zip(start, size))
        else:
            raise ValueError('Unsupported Basic ammo display proxy ' + proxy['name'])
    if any(offset):
        raise ValueError('A Basic ammo display that declares another frame than the first is unsupported.')
    return {
        'scroll': (0.0, 0.0),
        'scale': scale,
        'depth_bias': values.get('$decal') == '1',
        'warnings': ['The ammo display does not follow the weapon. It shows the values its material declares.'],
    }


def inspect_basic(parsed, policy='compatible'):
    if parsed['shader'] != 'basic' or parsed['other_blocks']:
        raise ValueError('Expected a flat Basic model material.')
    values = parsed['values']
    if values.get('$translucent') == '1' and any(p['name'].casefold() in AMMO_INPUTS for p in parsed['proxies']):
        return _declared_counter(parsed, policy)
    if values.get('$translucent') == '1':
        return _translucent_scroll(parsed, policy)
    if set(values) - {
        '$basetexture',
        '$surfaceprop',
        '$color',
        '$model',
        '$decalscale',
        '$alpha',
        '$alphatest',
        'alphatest',
        '$alphatestreference',
    } or not values.get('$basetexture'):
        raise ValueError('Unsupported Basic model material controls.')
    opacity = float(values.get('$alpha', '1'))
    alpha_test = values.get('$alphatest', values.get('alphatest', '0'))
    threshold = float(values.get('$alphatestreference', '.5'))
    if (
        alpha_test not in ('0', '1')
        or not math.isfinite(opacity)
        or not 0 <= opacity <= 1
        or not math.isfinite(threshold)
        or not 0 <= threshold <= 1
    ):
        raise ValueError('Invalid Basic opacity/alpha-test controls.')
    if opacity != 1 and alpha_test != '1':
        raise ValueError('Basic model opacity requires alpha testing; translucent blending is a separate profile.')
    if '$model' in values and values['$model'] != '1':
        raise ValueError('Basic model materials require $model 1 when declared.')
    if '$decalscale' in values:
        scale = float(values['$decalscale'])
        if values.get('$model') != '1' or not math.isfinite(scale) or not 0 < scale <= 1024:
            raise ValueError('Invalid decal-only scale on Basic model material.')
        # This parameter scales projected decals, not the model's UVs/geometry.
    tint = [1.0, 1.0, 1.0]
    if '$color' in values:
        text = values['$color'].strip()
        # VMT "{r g b}" vectors are 0-255 integer colors; "[r g b]" vectors are linear floats.
        scale = 255.0 if text.startswith('{') else 1.0
        tint = [float(x) / scale for x in text.strip('[]{} ').split()]
        if len(tint) != 3 or not all(math.isfinite(x) and 0 <= x <= 8 for x in tint):
            raise ValueError('Invalid Basic model tint.')
    notes = []
    for proxy in parsed['proxies']:
        if proxy['name'].casefold() != 'backgroundammocolor' or {
            k.casefold(): v.casefold() for k, v in proxy['values'].items()
        } != {'resultvar': '$color'}:
            raise ValueError('Unsupported Basic model proxy.')
        if policy != 'compatible':
            raise ValueError('Strict policy rejects a gameplay-driven color callback.')
        notes.append(
            'Gameplay-driven BackgroundAmmoColor is not executed; original texture and default tint are retained.'
        )
    return {
        'tint': tint,
        'warnings': notes,
        'opacity': opacity,
        'alpha_test': alpha_test == '1',
        'alpha_reference': threshold,
    }


def _rigid_wrapper(folder, module, layout, family):
    from hashlib import sha256
    from porting_core import shader_module

    compiler = shader_module('windows_shader_compiler')
    shader_identity = shader_module('shader_identity').shader_identity
    flags = b'#define RESOURCE_FIX_FLOATPOS 1\n' if family == 'rgdc' else b''
    if b'RESOURCE_UNLIT_EMISSIVE_DISTORT' in layout.flags:
        flags += b'#define RESOURCE_FIX_EDGE 1\n'
    pixel = compiler.compile_hlsl(module.HERE / 'skinned-unlit-ps.hlsl', 'ps_5_0', preamble=layout.flags)
    vertex = compiler.compile_hlsl(module.HERE / 'rigid-unlit-distortion-vs.hlsl', 'vs_5_0', preamble=flags)
    instanced = compiler.compile_hlsl(
        module.HERE / 'rigid-unlit-distortion-vs.hlsl', 'vs_5_0', preamble=flags + b'#define RESOURCE_FIX_INSTANCED 1\n'
    )
    digest = shader_identity(pixel, vertex, instanced)
    guid, ps, vs = (
        int.from_bytes(sha256(f'resource:{family}:basic:{digest}:{stage}'.encode()).digest()[:8], 'little')
        for stage in ('set', 'ps', 'vs')
    )
    interface = 0x0004034002000001 | (0x100 if b'RESOURCE_UNLIT_EMISSIVE_DISTORT' in layout.flags else 0)

    def stage(features, slots):
        descriptors = bytearray()
        payload = bytearray()
        for index, (code, first, second) in enumerate(slots):
            if code is None:
                length = relative = 0xFFFFFFFF
            else:
                length = len(code)
                relative = 24 * (len(slots) - index) + len(payload)
                payload.extend(code)
            descriptors.extend(struct.pack('<IIQQ', length, relative, first, second))
        return struct.pack('<QII', (len(slots) << 56) | features, 0, 0) + descriptors + payload

    ph = stage(
        0x020002000100FF,
        [(pixel, interface, 0), (pixel, interface | 0x40, 0), (None, interface, 0), (None, interface | 0x40, 0)],
    )
    inputs = 0x02000211 if family == 'rgdc' else 0x02000212
    vh = stage(0x000200000100FF, [(vertex, inputs, interface), (instanced, inputs | 0x40, interface | 0x40)])
    path = Path(folder) / f'0x{guid:016X}.msw'
    path.write_bytes(
        b'MSW\x03\x01' + struct.pack('<QQHHHBBII', ps, vs, layout.pixel_count, 0, 3, 0, 0, 37, 37 + len(ph)) + ph + vh
    )
    return path


def _convert_scroll(destination, package_name, material_name, source, texture, parsed, profile):
    from rut_scratch import TemporaryDirectory
    from porting_core import shader_module
    from port_vtf_atlas import inspect_vtf_frames

    card = shader_module('import_unlit_trans_skn')
    info = inspect_vtf_frames(texture)
    if info['frames'] != 1 or any(profile['scroll']) and not (info['wrap_s'] and info['wrap_t']):
        raise ValueError('Basic TextureScroll requires a single repeat-sampled frame.')
    layout = card.UnlitLayout(0, '', '', 'Basic translucent scrolling model', masked=False, animated=True)
    state = card.SOURCE_STATE | {
        'shaderType': 'sknp',
        'features': '0x1F5A92BD',
        'blendStates': card.TARGET_BLEND,
        'width': 0,
        'height': 0,
        'depth': 0,
        '$textures': layout.roles,
        '$textureTypes': layout.roles,
        'surfaceProp': parsed['values'].get('$surfaceprop', 'default'),
        'surfaceProp2': '',
    }
    if profile.get('depth_bias'):
        from port_materials import RASTERIZER_DEPTH_BIAS

        state['rasterizerFlags'] = hex(int(str(state['rasterizerFlags']), 0) | RASTERIZER_DEPTH_BIAS)
    constants = bytearray(544)
    across, down = profile.get('scale', (1.0, 1.0))
    struct.pack_into('<6f', constants, 0, across, 0.0, 0.0, down, *profile['scroll'])
    struct.pack_into('<f', constants, 88, 1.0)  # Fog color scale.
    struct.pack_into('<2f', constants, 144, 1.0, 1.0)  # Opacity and specular modulation.
    struct.pack_into('<f', constants, 164, 1.0)  # Emissive modulation.
    struct.pack_into('<3f', constants, 356, 1.0, 1.0, 1.0)  # Neutral tint.
    with TemporaryDirectory(prefix='rpt-basic-scroll-') as temporary:
        work = Path(temporary)
        dds = work / 'original.dds'
        dds.write_bytes(shader_module('import_spline_vmt').vtf_to_dds(texture.read_bytes(), name=texture))
        shader_module('batch_work_cache').made_dds(dds, 'vtf', texture.read_bytes())
        manifest = card.save_project(
            destination,
            package_name,
            material_name,
            state,
            bytes(constants),
            card.unlit_wrapper(work, layout),
            {'0': dds},
        )
    receipt = {
        'route': 'basic-translucent-model-scroll',
        'source': str(source),
        'source_texture': str(texture),
        'source_proxy_metadata': parsed['proxies'],
        'shader_type': 'sknp',
        **profile,
    }
    (destination / 'material-conversion.json').write_text(json.dumps(receipt, indent=2) + '\n')
    return manifest


def depth_passes(draw_family):
    """(depth shader builder, depth state) of an opaque model material whose depth coverage is that of its triangles."""
    from port_vmt_opaque_model import _depth_wrapper
    from porting_core import shader_module

    skin = shader_module('import_opaque_skn')
    rigid = shader_module('import_float_rgdc')

    def depth(folder, contract):
        vsm = contract == skin.SKIN_VSM_CONTRACT
        if draw_family == 'sknp':
            return shader_module('import_unlit_skn').unlit_depth_wrapper(folder, contract)
        if draw_family == 'rgdc':
            return rigid.depth_wrapper(folder, vsm)
        return _depth_wrapper(folder, rigid.HERE, vsm)

    def state(glue, raster, contract):
        return skin.depth_state(glue, raster, contract) | {'shaderType': draw_family}

    return depth, state


def convert_basic(
    source,
    destination,
    package_name,
    material_name,
    source_root=None,
    policy='compatible',
    *,
    draw_family='sknp',
    fallback_depth=False,
):
    import port_materials
    from porting_core import shader_module

    module = shader_module('import_unlit_skn')
    creator = shader_module('material_creator')
    from rut_scratch import TemporaryDirectory

    source = Path(source)
    parsed = port_materials.parse_vmt(port_materials.shown_text(source, source_root))
    profile = inspect_basic(parsed, policy)
    texture = port_materials._texture_path(source, parsed['values']['$basetexture'], source_root)
    if 'scroll' in profile:
        if draw_family != 'sknp' or fallback_depth:
            raise ValueError('Translucent Basic scrolling requires a skinned model without opaque depth passes.')
        return _convert_scroll(Path(destination), package_name, material_name, source, texture, parsed, profile)
    layout = module.LAYOUTS[0]
    if profile['alpha_test']:
        from dataclasses import replace

        layout = replace(layout, flags=layout.flags + b'#define RESOURCE_UNLIT_ALPHA_TEST 1\n')
    material = module.color_state(
        {
            'glueFlags': '0x56000020',
            'glueFlags2': '0x0',
            'blendStateMask': '0x4',
            'uberBufferFlags': '0x0',
            'depthStencilFlags': '0x17',
            'rasterizerFlags': '0x2',
            'surfaceProp': parsed['values'].get('$surfaceprop', 'default'),
        },
        layout,
    )
    if draw_family not in ('sknp', 'rgdp', 'rgdc'):
        raise ValueError('Basic model materials require a skinned or rigid draw family.')
    material['shaderType'] = draw_family
    material['$textures'] = material['$textureTypes'] = {'0': 'albedoTexture'}
    constants = bytearray(544)
    if profile['alpha_test']:
        struct.pack_into('<2f', constants, 0, profile['opacity'], profile['alpha_reference'])
    struct.pack_into('<f', constants, 204, 1.0)
    struct.pack_into('<3f', constants, 356, *profile['tint'])
    with TemporaryDirectory(prefix='rpt-basic-model-') as temporary:
        work = Path(temporary)
        dds = work / 'original.dds'
        dds.write_bytes(shader_module('import_spline_vmt').vtf_to_dds(texture.read_bytes(), name=texture))
        shader_module('batch_work_cache').made_dds(dds, 'vtf', texture.read_bytes())
        wrapper = (
            _rigid_wrapper(work, module, layout, draw_family)
            if draw_family in ('rgdp', 'rgdc')
            else module.unlit_wrapper(work, layout)
        )
        # An opaque, non-alpha-tested Basic surface has the same coverage in its depth
        # passes as in color, so its depth graph derives from the vertex layout alone.
        # Opaque model draws dereference these links for every selected mesh.
        if fallback_depth or not profile['alpha_test']:
            skin = shader_module('import_opaque_skn')
            depth, state = depth_passes(draw_family)
            manifest = skin.save_skin_graph(
                Path(destination),
                package_name,
                material_name,
                material,
                bytes(constants),
                {'0': dds},
                None,
                lambda folder: wrapper,
                depth_builder=depth,
                depth_material=state,
            )
        else:
            manifest = creator.save_project(
                Path(destination), package_name, material_name, material, bytes(constants), wrapper, {'0': dds}
            )
    receipt = {
        'route': 'basic-opaque-model-defaults',
        'source': str(source),
        'warnings': profile['warnings'],
        'gameplay_callbacks_executed': False,
    }
    (Path(destination) / 'material-conversion.json').write_text(json.dumps(receipt, indent=2) + '\n')
    return manifest


def missing_model_material(run, family):
    """Build 1 visible, self-contained Basic default for this model layout."""
    name = 'missing_model_' + family
    root = Path(run) / 'fallback_inputs'
    root.mkdir(exist_ok=True)
    source = root / (name + '.vmt')
    source.write_text('Basic { "$basetexture" "' + name + '" "$model" "1" }', encoding='ascii')
    # Classic 7.1 RGBA8888, 1 mip, no thumbnail. Keep the missing surface
    # visible even when the target's packed error shader cannot draw this VG.
    header = bytearray(64)
    struct.pack_into('<4sIIIHHIH', header, 0, b'VTF\0', 7, 1, 64, 8, 8, 0, 1)
    struct.pack_into('<IBI', header, 52, 0, 1, 0xFFFFFFFF)
    colors = (bytes.fromhex('ff00ffff'), bytes.fromhex('000000ff'))
    tile = b''.join(colors[(x ^ y) >> 2] for y in range(8) for x in range(8))
    source.with_suffix('.vtf').write_bytes(header + tile)
    manifest = convert_basic(
        source, Path(run) / name, name, 'port/' + name, root, draw_family=family, fallback_depth=True
    )
    entry = json.loads(manifest.read_bytes())['files'][-1]
    return manifest, {'path': entry['_path'], 'shader_type': family}
