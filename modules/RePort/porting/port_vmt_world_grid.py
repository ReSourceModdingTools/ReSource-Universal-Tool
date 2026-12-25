"""Compile the bounded TF2 unlit BSP grid material profile as S3 WLDU."""

from copy import deepcopy
from hashlib import sha256
import json
from pathlib import Path
import struct
import sys
from tempfile import TemporaryDirectory

from port_materials import (
    D3D11_CULL_BACK,
    D3D11_CULL_NONE,
    _cancel,
    _safe_name,
    _texture_path,
    parse_vmt,
    rasterizer_with_cull,
)
from port_vmt_proxies import SHADERS, inspect_proxies, write_wrapper
from port_vtf_atlas import build_atlas, inspect_vtf_frames

WARNING = (
    'Compatible WLDU material for unlit world geometry with vertex RGBA and normals. Map placement, collision, '
    'and in-game loading are separate.'
)
PASS_LINKS = (
    '$depthShadowMaterial',
    '$depthPrepassMaterial',
    '$depthVSMMaterial',
    '$depthShadowTightMaterial',
    '$colpassMaterial',
    '$textureAnimation',
)


def inspect_world_grid(parsed):
    source = deepcopy(parsed)
    values = source['values']
    manual_mip = values.pop('manualmip', None)
    if manual_mip is not None and (
        manual_mip != '1' or not values.get('$basetexture', '').casefold().endswith('_mip0')
    ):
        raise ValueError('Expected manualmip with the original explicit _mip0 texture.')
    if (
        parsed['shader'] != 'unlittwotexture'
        or parsed['other_blocks']
        or any(values.get(flag) != '1' for flag in ('$translucent', '$additive', '$vertexalpha', '$fresnel'))
        or any(
            item['name'] not in {'animatedtexture', 'uniformnoise', 'texturetransform', 'texturescroll'}
            for item in source['proxies']
        )
    ):
        raise ValueError('Expected an additive unlit BSP grid with normals and authored vertex opacity.')
    parameters = inspect_proxies(source, draw_family='rgdp')
    if (
        parameters['animation_fps'] != 0
        or not parameters.get('secondary_animation_fps')
        or parameters['add_layers']
        or parameters.get('screen_blend')
        or parameters.get('godray')
    ):
        raise ValueError('Expected a static mipmapped base and a repeat-animated second layer.')
    parameters['world_grid_payload'] = True
    if parameters.get('source_map_compile_nonsolid'):
        parameters['warnings'] = [
            line.replace('for the rigid model draw.', 'for the world draw.') for line in parameters['warnings']
        ]
    if manual_mip:
        parameters['source_manual_mip'] = True
        parameters['warnings'].append('The explicit _mip0 texture retains its entire authored mip chain.')
    return parameters


def write_world_wrapper(folder, pixel):
    from sknp_instancing import build_stage
    from windows_shader_compiler import compile_hlsl

    # Use the native S3 uninstanced, float-position, COLOR0 WLDU geometry ABI.
    vertex = compile_hlsl(
        SHADERS.parent / 'conversion-contracts/wld-standalone-review/world-decal-vertex.hlsl', 'vs_5_0'
    )
    identity = sha256(pixel + vertex).hexdigest()
    guid, ps, vs = (
        int.from_bytes(sha256(f'resource:wldu:vmt-grid:{identity}:{stage}'.encode()).digest()[:8], 'little')
        for stage in ('set', 'pixel', 'vertex')
    )
    modes = 0x0004434002100D01
    pixel_stage = build_stage(0x010001000000FF, [(pixel, modes, 0), (None, modes, 0)])
    vertex_stage = build_stage(0xFF, [(vertex, 0x72000911, modes)])
    header = b'MSW\x03\x01' + struct.pack('<QQHHHBBII', ps, vs, 9, 0, 3, 0, 0, 37, 37 + len(pixel_stage))
    path = folder / f'0x{guid:016X}.msw'
    path.write_bytes(header + pixel_stage + vertex_stage)
    return path


def convert_world_grid(
    source, destination, package_name, material_name, source_root, policy='compatible', *, cancel=None
):
    if policy != 'compatible':
        raise ValueError('Strict material policy needs native world pixel equivalence.')
    for path in (SHADERS, SHADERS.parent):
        if str(path) not in sys.path:
            sys.path.insert(0, str(path))
    from import_spline_vmt import vtf_to_dds
    from material_creator import save_project

    source, destination = Path(source).resolve(), Path(destination).resolve()
    material_name = _safe_name(material_name)
    parsed = parse_vmt(source.read_text(encoding='utf-8-sig'))
    parameters = inspect_world_grid(parsed)
    base = _texture_path(source, parsed['values']['$basetexture'], source_root)
    secondary = _texture_path(source, parsed['values']['$texture2'], source_root)
    base_info = inspect_vtf_frames(base)
    if (
        base_info['frames'] != 1
        or not base_info['wrap_s']
        or not base_info['wrap_t']
        or base_info['format'] not in {13, 15}
    ):
        raise ValueError('Expected a static repeat-sampled BC1/BC3 base texture.')
    blend = ['0xF0138086', '0x138286', '0xF0008286', '0x0', '0xF0138086', '0x0', '0x0', '0x0']
    if parameters.get('responsive_tsaa'):
        blend[1] = '0xF0138286'
    roles = {'0': 'animatedLayerTexture', '8': 'albedoTexture'}
    cull = D3D11_CULL_NONE if parsed['values'].get('$nocull') == '1' else D3D11_CULL_BACK
    state = dict.fromkeys(PASS_LINKS, '0x0') | {
        'shaderType': 'wldu',
        'depth': 0,
        'glueFlags': '0x10100086',
        'glueFlags2': '0x0',
        'blendStates': blend,
        'blendStateMask': '0x5',
        'depthStencilFlags': '0x7',
        'rasterizerFlags': f'0x{rasterizer_with_cull(0, cull):X}',
        'uberBufferFlags': '0x0',
        'features': '0x1F5A92BD',
        'samplers': '0x1D0300',
        'surfaceProp': parsed['values'].get('$surfaceprop', 'default'),
        'surfaceProp2': '',
        '$textures': roles,
        '$textureTypes': roles,
    }
    # Pixel writer has a common atlas parameter shape. The world static base
    # is sampled directly and preserves its complete encoded mip chain.
    width, height = base_info['width'], base_info['height']
    base_layout = dict(
        frame_count=1,
        columns=1,
        rows=1,
        atlas_width=width,
        atlas_height=height,
        frame_width=width,
        frame_height=height,
        cell_width=width,
        cell_height=height,
        wrap_s=True,
        wrap_t=True,
    )
    destination.parent.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix='.wldu-grid-', dir=destination.parent) as temp:
        folder = Path(temp)
        _cancel(cancel)
        base_dds, animated_dds = folder / 'base.dds', folder / 'secondary.dds'
        base_dds.write_bytes(vtf_to_dds(base.read_bytes(), name=base))
        animation = build_atlas(secondary, animated_dds, cancel=cancel, srgb=True)
        if animation['frame_count'] < 2:
            raise ValueError('The original secondary animated texture needs at least two frames.')
        shader = write_wrapper(folder, parameters, base_layout, secondary_atlas=animation, draw_family='wldu')
        manifest = save_project(
            destination, package_name, material_name, state, bytes(544), shader, {'0': animated_dds, '8': base_dds}
        )
    receipt = {
        'route': 'wldu-unlit-grid',
        'source_values': parsed['values'],
        'source_proxy_metadata': parsed['proxies'],
        'proxy_parameters': parameters,
        'base_vtf': str(base),
        'base_mips': base_info['mips'],
        'secondary_frame_atlas': {key: value for key, value in animation.items() if key != 'path'},
        'target_shader_set': shader.stem,
        'warnings': [WARNING, *parameters['warnings']],
    }
    (destination / 'material-conversion.json').write_text(json.dumps(receipt, indent=2) + '\n', encoding='utf-8')
    return manifest
