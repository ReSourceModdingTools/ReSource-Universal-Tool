"""TF2 UIFIX contracts to S3 rigid UI geometry; selected by shader ABI, not names.

The 224-byte unlit Uber blocks, textures, UV transforms and scrolling survive.
Lit plates use the existing S3 four-map lighting implementation plus the source
opacity multiplier. Scene lighting is supplied by the target engine.
"""

from dataclasses import dataclass
from pathlib import Path
from rut_scratch import TemporaryDirectory
import json
import math
import struct

from shader_contract import material_shader
from material_creator import save_project
from windows_shader_compiler import compile_hlsl
from import_float_rgdc import float_wrapper, compile_float_vertex

HERE = Path(__file__).resolve().parent


@dataclass(frozen=True)
class UILayout:
    guid: int
    contract: str
    kind: str
    slots: tuple
    color: bool = False

    @property
    def route(self):
        return ('UIFIX', 'RGDC', 'Original ' + self.kind + ' material')


LAYOUTS = (
    UILayout(
        0x4638AE2C0B2E4907,
        'a8bc12a8e00dc5693613c74781848058cbc6e83ed30faae51d32d0c4ef20e76e',
        'opaque',
        ('0', '1', '2', '3'),
        True,
    ),
    UILayout(
        0xE44CE4176F15C890,
        'ab59cf3ee75164e1d0f33bab274d7780b4f3a4a4d7a72755f7518706c2f42930',
        'translucent',
        ('0', '1', '2', '3'),
        True,
    ),
    UILayout(0x6F44A0135653DAE5, 'fe8fcb992cb6ba305cb1ccd54a48856c4a538e5a25d1a73771d97879b46f040f', 'hotspot', ('0',)),
    UILayout(
        0xE3CCB4A91E993931,
        '037944bc60c0fb12fc67792cf580a2fc9fd0fb83ebec627d1ba017d3f6968d0d',
        'smoke',
        ('0', '14'),
        True,
    ),
    UILayout(
        0x3DAD868FA7485BDD,
        'fffb6dd091a7bec9048433e607ea4c93dfb55f73482ce2687c8fb60eecd7a763',
        'lit',
        ('0', '1', '2', '3', '13'),
    ),
)


def uifix_profile(data):
    from shader_contract import identified_layout

    matches = [result for layout in LAYOUTS if (result := _match_layout(data, layout)) is not None]
    return identified_layout(data, matches)


def _match_layout(data, layout):
    try:
        guid = int(str(data.get('shaderSet', '0')), 0)
        if layout is None or data.get('shaderType') != 'fix' or data.get('version') != 12:
            return None
        if int(str(data.get('features', '0')), 0) != (0xFBA63181 if layout.kind in ('hotspot', 'lit') else 0x40D33E8F):
            return None
        if set(data.get('$textures', {})) != set(layout.slots):
            return None
        if int(str(data.get('depthStencilFlags', '0')), 0) not in (5, 7, 0x17):
            return None
        if int(str(data.get('rasterizerFlags', '0')), 0) != (0x16 if layout.kind in ('hotspot', 'lit') else 6):
            return None
        if layout.kind in ('opaque', 'translucent'):
            if (
                not int(str(data.get('glueFlags', 0)), 0) & 0x10000000
                or int(str(data.get('glueFlags', 0)), 0) & 0x40000000
            ):
                return None
            if (layout.kind == 'translucent') != bool(int(str(data.get('blendStateMask', 0)), 0) & 1):
                return None
        return layout
    except (ValueError, TypeError):
        return None


def import_uifix(data, source_json, root, destination, package_name, material_name, *, normal_tangent_profile='packed'):
    layout = uifix_profile(data)
    if layout is None:
        raise ValueError('Unrecognized UIFIX material ABI.')
    root = Path(root).resolve()
    shader, digest = material_shader(root, data)
    original = Path(source_json).with_suffix('.uber').read_bytes()
    if len(original) != 224:
        raise ValueError('UIFIX requires its original 224-byte Uber.')
    # Only numeric fields consumed by these variants are checked. Do not
    # interpret packed integers or unused NaN sentinels as floating controls.
    for at, n in [(0, 12), (88, 1), (96, 4)]:
        if not all(math.isfinite(x) for x in struct.unpack_from(f'<{n}f', original, at)):
            raise ValueError('Nonfinite active UIFIX material parameter.')
    from import_compatible_wld import original_texture

    textures = {k: original_texture(root, v, k)[0] for k, v in data['$textures'].items()}
    if any(not p.is_relative_to(root) or not p.is_file() for p in textures.values()):
        raise ValueError('A source UIFIX texture is missing or outside its export root.')
    roles = {
        '0': 'albedoTexture',
        '1': 'normalTexture',
        '2': 'glossTexture',
        '3': 'specularTexture',
        '13': 'opacityMultiplyTexture',
        '14': 'detailTexture',
    }
    constants = original
    if layout.kind == 'lit':
        constants = bytearray(512)
        for src, dst, size in [(96, 356, 12), (108, 144, 4), (88, 44, 4), (172, 196, 4), (188, 220, 4)]:
            constants[dst : dst + size] = original[src : src + size]
    blend = list(data['blendStates'])
    blend.extend(['0x0'] * (8 - len(blend)))
    # S3 reserves target 3 for feedback and target 4 for indirect color.
    blend[3] = '0xF0000000'
    blend[4] = blend[0]
    blend[6] = '0x80500002'
    state = {
        k: data[k]
        for k in [
            'glueFlags',
            'glueFlags2',
            'blendStateMask',
            'depthStencilFlags',
            'rasterizerFlags',
            'uberBufferFlags',
            'samplers',
            'surfaceProp',
            'surfaceProp2',
        ]
    }
    state.update(
        shaderType='rgdc',
        width=0,
        height=0,
        depth=0,
        features='0x1F5A92BD',
        blendStates=blend,
        **{'$textures': {k: roles[k] for k in textures}, '$textureTypes': {k: roles[k] for k in textures}},
    )
    for key in [
        '$depthShadowMaterial',
        '$depthPrepassMaterial',
        '$depthVSMMaterial',
        '$depthShadowTightMaterial',
        '$colpassMaterial',
        '$textureAnimation',
    ]:
        state[key] = '0x0'
    with TemporaryDirectory(prefix='resource-uifix-') as scratch:
        scratch = Path(scratch)
        flags = (
            f'#define UIFIX_{layout.kind.upper()} 1\n' + ('#define UIFIX_VERTEX_COLOR 1\n' if layout.color else '')
        ).encode()
        if layout.kind == 'lit':
            ps = compile_hlsl(HERE / 'uifix-lit-ps.hlsl', 'ps_5_0')
            vs = compile_float_vertex(scratch, normal_tangent_profile=normal_tangent_profile)
            ivs = compile_float_vertex(scratch, normal_tangent_profile=normal_tangent_profile, instanced=True)
            from sknp_instancing import compile_variant

            ips = compile_variant(HERE / 'uifix-lit-ps.hlsl', 'ps_5_0')
        else:
            flags += b'#define RESOURCE_FIX_FLOATPOS 1\n'
            ps = compile_hlsl(HERE / 'uifix-ps.hlsl', 'ps_5_0', preamble=flags)
            vs = compile_hlsl(HERE / 'uifix-vs.hlsl', 'vs_5_0', preamble=flags)
            instanced = flags + b'#define RESOURCE_FIX_INSTANCED 1\n'
            ips = compile_hlsl(HERE / 'uifix-ps.hlsl', 'ps_5_0', preamble=instanced)
            ivs = compile_hlsl(HERE / 'uifix-vs.hlsl', 'vs_5_0', preamble=instanced)
        wrapper = float_wrapper(
            scratch,
            ps,
            vs,
            max(map(int, textures)) + 1,
            instanced_pixel=ips,
            instanced_vertex=ivs,
            vertex_flags=(0x02000901 if normal_tangent_profile == 'float32' else 0x02000201)
            | (0x10 if layout.color else 0),
            pixel_flags=0x0004034002000001,
            blended=layout.kind != 'opaque',
        )
        manifest = save_project(
            Path(destination), package_name, material_name, state, bytes(constants), wrapper, textures
        )
    receipt = {
        'schema': 'resource-uifix-material-v1',
        'profile': layout.kind,
        'source_shader_contract': digest,
        'original_uber_preserved': layout.kind != 'lit',
        'textures_preserved': list(textures),
        'target': 'S3 RGDC',
        'notes': (
            ['Lit plates use S3 scene lighting; original texture and opacity inputs are retained.']
            if layout.kind == 'lit'
            else []
        ),
        'runtime_verified': False,
    }
    (Path(destination) / 'material-conversion.json').write_text(json.dumps(receipt, indent=2), encoding="utf-8")
    return manifest
