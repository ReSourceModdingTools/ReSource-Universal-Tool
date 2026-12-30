"""Original declared-compatible rigid surface recipes on existing S3 backends.

No source material name or GUID selects a recipe. Native states, reflected roles,
consumed constants and vertex color use must match a bounded surface profile.
Source pixel equivalence and target runtime acceptance are deliberately separate.
"""

from hashlib import sha256
import json
import math
from pathlib import Path
import struct

from import_compatible_wld import (
    EMISSIVE_RIM,
    number,
    source_shader,
    source_fields,
    original_texture,
    translate_constants,
    layered_vertex_tint,
)
from import_float_rgdc import compile_float_vertex, float_wrapper, depth_wrapper, depth_state, PASSES
from import_opaque_fix import PASS_LINK_FIELDS
from material_creator import MATERIAL_STATE_FIELDS, save_project, publish_project
from rut_scratch import TemporaryDirectory
from shader_abi import inspect_shader_abi
from shader_contract import contract_digest, shader_contract
from windows_shader_compiler import compile_hlsl
from sknp_instancing import compile_variant
from source_lighting_features import source_environment_reflection, source_pixel_lighting

HERE = Path(__file__).resolve().parent
BLEND_ONE = 1  # as a material stores it: the number of Direct3D 11 minus 1
ROUTE = ('FIX', 'RGDC', 'Declared target-compatible rigid surface shading')
BASE = {'0': 'albedoTexture', '1': 'normalTexture', '2': 'glossTexture', '3': 'specTexture'}
PROFILES = {
    'detail_normal': BASE | {'15': 'detailNormalTexture'},
    'layered': BASE
    | {
        '22': 'layerBlendTexture',
        '23': 'albedo2Texture',
        '24': 'normal2Texture',
        '25': 'gloss2Texture',
        '26': 'spec2Texture',
    },
    'unlit': {'0': 'albedoTexture'},
    'flow_cut': BASE | {'12': 'cavityTexture', '13': 'opacityMultiplyTexture', '18': 'uvDistortionTexture'},
}
# Pixel preamble per compatible rigid kind; shared with prepare_rgdc_revision.
KIND_FLAGS = {
    'detail_normal': b'#define RESOURCE_COLOR_DETAIL_NORMAL 1\n',
    'layered': b'#define RESOURCE_COLOR_LAYERED 1\n',
    'unlit': b'#define RESOURCE_COLOR_UNLIT 1\n',
    'flow_cut': (
        b'#define RESOURCE_COLOR_FLOW 1\n#define RESOURCE_COLOR_GEOMETRIC_NORMAL 1\n#define RESOURCE_COLOR_CAVITY 1\n'
        b'#define RESOURCE_COLOR_OPACITY_CUT 1\n#define RESOURCE_TF2_UBER_BRDF 1\n'
    ),
}
SLOTS = {
    '0': '0',
    '1': '1',
    '2': '2',
    '3': '3',
    '11': '5',
    '4': '4',
    '15': '8',
    '22': '9',
    '23': '10',
    '24': '11',
    '25': '12',
    '26': '13',
    '12': '6',
    '13': '7',
    '14': '14',
    '17': '10',
    '18': '9',
    '19': '11',
    '16': '15',
}


def reuse_companion_asset(source, target):
    """Never overwrite an existing route, including an immutable cache link."""
    payload = source.read_bytes()
    if target.exists():
        if sha256(target.read_bytes()).digest() != sha256(payload).digest():
            raise ValueError('Companion asset route collides with different published content.')
        return
    target.write_bytes(payload)


def compatible_fade_profile(data):
    try:
        return (
            data.get('shaderType') == 'fix'
            and data.get('version') == 12
            and data.get('headerBytes', 208) == 208
            and set(data['$textures']) == {'0'}
            and list(map(number, data['blendStates'])) == [0xF0138086, 0x138286, 0xF0008286, 0x138086, 0, 0, 0, 0]
            and number(data['glueFlags']) == 0x10000006
            and number(data['glueFlags2']) == 2
            and number(data['blendStateMask']) == 5
            and number(data['depthStencilFlags']) == 7
            and number(data['rasterizerFlags']) == 6
            and number(data['features']) == 0x40D33E8F
            and number(data['samplers']) == 0x1D0300
            and data.get('$textureAnimation') in (None, '0x0', 0)
            and data.get('numAnimationFrames') in (None, 0, 1)
        )
    except (KeyError, TypeError, ValueError):
        return False


def compatible_fix_profile(data):
    if compatible_fade_profile(data):
        return 'fade'
    try:
        kind = next((name for name, roles in PROFILES.items() if set(data['$textures']) == set(roles)), None)
        blend = list(map(number, data['blendStates']))
        if not (
            kind
            and data.get('shaderType') == 'fix'
            and data.get('version') == 12
            and data.get('headerBytes', 208) == 208
            and blend[:4] == [0xF0138004] * 3 + [0x138004]
            and len(blend) in (4, 8)
            and not any(blend[4:])
            and number(data['blendStateMask']) == 4
            and number(data['features']) == 0x40D33E8F
            and number(data['samplers']) == 0x1D0300
            and number(data['rasterizerFlags']) == (2 if kind == 'flow_cut' else 6)
            and number(data['depthStencilFlags']) in (5, 0x17)
            and data.get('$textureAnimation') in (None, '0x0', 0)
            and data.get('numAnimationFrames') in (None, 0, 1)
            and data.get('snapshotMaterial') in (None, '0x0', 0)
        ):
            return None
        if kind == 'flow_cut':
            return (
                kind
                if (number(data['glueFlags']) in (0x560000A0, 0x560000B0) and number(data['glueFlags2']) == 0x100000)
                else None
            )
        if kind == 'unlit':
            return (
                kind
                if (number(data['glueFlags']) == 0x10000000 and number(data['glueFlags2']) in (0, 0x100000))
                else None
            )
        return (
            kind
            if (number(data['glueFlags']) in (0x56000000, 0x56000020) and number(data['glueFlags2']) == 0x100000)
            else None
        )
    except (KeyError, TypeError, ValueError):
        return None


def import_reflected_fix(
    data, source_json, root, destination, package_name, material_name, *, normal_tangent_profile='packed'
):
    """Reuse the RGDC backends for static v12 surfaces without a named shader contract."""
    from import_translucent_skn import (
        SOURCE_BLEND,
        ZERO_LINKS,
        TranslucentLayout,
        emit_translucent,
        translucent_constants,
    )
    from source_lighting_features import source_lighting_flags
    from source_uvs import FIELD_BYTES, TARGET_REGISTER, flags as uv_flags, tinted

    # v12 headers have no separate uber-buffer flags field. Native JSON
    # retains an explicit null so the distinction survives a round trip.
    if data.get('version') == 12 and data.get('uberBufferFlags') is None:
        data = dict(data, uberBufferFlags=0)
    glue = number(data['glueFlags'])
    raster = number(data['rasterizerFlags'])
    blended = bool(glue & 2)
    cut = bool(glue & 16)
    if (
        data['shaderType'] != 'fix'
        or data['version'] != 12
        or data.get('headerBytes', 208) != 208
        or any(
            not 0 <= number(data[k]) < 1 << 32
            for k in (
                'features',
                'samplers',
                'uberBufferFlags',
                'glueFlags',
                'glueFlags2',
                'rasterizerFlags',
                'depthStencilFlags',
                'blendStateMask',
            )
        )
    ):
        raise ValueError('Invalid FIX material ABI or bitfield extent.')
    if glue == 0x10000007:
        from import_unlit_fix import ADDITIVE_BLEND

        if (
            number(data['glueFlags2']) != 0x100000
            or set(data['$textures']) != {'0', '3'}
            or data.get('$textureTypes') not in (None, {'0': 'albedoTexture', '3': 'specTexture'})
            or list(map(number, data['blendStates'])) != list(map(number, ADDITIVE_BLEND[: len(data['blendStates'])]))
            or any(number(data.get(k) if data.get(k) is not None else 0) for k in PASS_LINK_FIELDS)
        ):
            raise ValueError('Unrecognized additive scroll state.')
        import_compatible_fade(data, source_json, root, destination, package_name, material_name, scroll_only=True)
        return 'scrolling_albedo'
    from shader_contract import material_roles

    shader = source_shader(root, data)
    abi = inspect_shader_abi(shader)
    roles = material_roles(abi, data['$textures'])
    if '0' not in roles:
        raise ValueError('Surface has no albedo texture binding')
    named = data.get('$textureTypes') or {}
    for slot, role in roles.items():
        if named.get(slot, role) not in (role, 'unavailable'):
            raise ValueError(f'Binding t{slot} conflicts with source shader {role}')
    slots = roles.keys()
    unlit = not any(k in slots for k in ('1', '2', '3'))
    geometric = '1' not in roles and not unlit
    data = dict(data, **{'$textures': {k: data['$textures'][k] for k in slots}})
    fields = surface_fields(abi, roles, unlit)
    # Colpass variants may clear the material flag while still consuming the threshold.
    cut = cut or 'alphatestreference' in fields
    if blended and set(slots) == {'0'} and {'alphadistancefadescale', 'alphadistancefadebias'} <= fields.keys():
        import_compatible_fade(data, source_json, root, destination, package_name, material_name)
        return 'fade'
    flow_cut = cut and '18' in slots
    flow_normal = '18' in slots and not flow_cut
    layered = PROFILES['layered'].keys() <= slots
    direct = '15' in slots and not flow_normal and not flow_cut
    masks = {
        next((i['used_mask'] for i in v['abi']['inputs'] if i['semantic'] == 'TEXCOORD' and i['index'] == 3), 0)
        for stage in abi['stages']
        if stage['stage'] == 'pixel'
        for v in stage['variants']
        if v['kind'] == 'standard'
    }
    if len(masks) != 1:
        raise ValueError('Unsupported FIX vertex modulation.')
    mask = masks.pop()
    lighting = b'#define RESOURCE_COLOR_UNLIT 1\n' if unlit else source_lighting_flags(shader, rigid=not blended)
    if geometric:
        lighting += b'#define RESOURCE_COLOR_GEOMETRIC_NORMAL 1\n'
    if '19' in slots and not blended:
        lighting += b'#define RESOURCE_FLOW_SECOND 1\n'
    if '17' in slots and not direct:
        lighting += b'#define RESOURCE_EMISSIVE_MULTIPLY 1\n'
    if direct:
        lighting += b'#define RESOURCE_COLOR_DETAIL_NORMAL 1\n'
        if 'uv1rotscalex' not in fields or '17' in slots:
            lighting += b'#define RESOURCE_DETAIL_BASE_UV 1\n'
        if '4' in slots:
            lighting += b'#define RESOURCE_COLOR_EMISSIVE 1\n'
        if '17' in slots:
            lighting += b'#define RESOURCE_EMISSIVE_MULTIPLY 1\n'
    if '16' in slots and roles['16'] == 'detailMaskTexture':
        lighting += b'#define RESOURCE_DETAIL_MASK 1\n'
    if 'aspectratiomulv' in fields:
        lighting += b'#define RESOURCE_ASPECT_V 1\n'
    if '14' in slots:
        lighting += b'#define RESOURCE_COLOR_DETAIL_COLOR 1\n'
    if '4' in slots:
        lighting += b'#define RESOURCE_COLOR_EMISSIVE 1\n'
    if blended:
        if any(number(data.get(k) if data.get(k) is not None else 0) for k in ZERO_LINKS):
            raise ValueError('Unexpected linked translucent passes.')
        offsets = {
            'fogcolorfactor': 88,
            'albedotint': 96,
            'opacity': 108,
            'usealphamodulatespecular': 112,
            'usealphamodulateemissive': 128,
            'emissivetint': 160,
            'shadowbias': 172,
            'tsaamotionalphathreshold': 180,
            'tsaamotionalpharamp': 184,
            'tsaaresponsiveflag': 188,
            'dofopacityluminancescale': 192,
        }
        if '4' not in slots:
            del offsets['emissivetint']
        # A warp or more than 1 transform can move each texture by itself: then the source program says how.
        source_uvs = None
        if unlit:
            source_uvs = uv_flags(shader, roles, SLOTS)
            if source_uvs is None and '17' in slots:
                lighting += b'#define RESOURCE_EMISSIVE_MULTIPLY_UV surfaceUV\n'
        tints = tinted(shader)
        lighting += b'#define RESOURCE_TF_ENTITY_DIFFUSE 1\n' if '0' in tints else b''
        lighting += b'#define RESOURCE_TF_ENTITY_EMISSIVE 1\n' if '4' in tints else b''
        carried = {k for k, (at, size, *_) in fields.items() if at + size <= FIELD_BYTES} if source_uvs else set()
        lighting += source_uvs or b''
        transform = 'uv1rotscalex' in fields and not source_uvs
        if transform:
            offsets.update(uv1rotscalex=0, uv1rotscaley=8, uv1translate=16)
            lighting += b'#define RESOURCE_SURFACE_UV 1\n'
        if 'uv2rotscalex' in fields and not source_uvs:
            offsets.update(uv2rotscalex=24, uv2rotscaley=32, uv2translate=40)
            lighting += b'#define RESOURCE_SCROLL_DETAIL 1\n'
        if 'layerblendramp' in fields:
            offsets['layerblendramp'] = 92
            lighting += b'#define RESOURCE_COLOR_LAYERED 1\n' if layered else b'#define RESOURCE_ALPHA_LAYER 1\n'
        # Additional reflected fields go directly to their target registers.
        controls = {}
        for group, define in [
            ({'alphaedgefadeexponent': 152, 'alphaedgefadeinner': 156, 'alphaedgefadeouter': 160}, 'RESOURCE_RIM_FADE'),
            ({'alphadistancefadescale': 168, 'alphadistancefadebias': 172}, 'RESOURCE_DISTANCE_FADE'),
            ({'uvdistortion2intensity': 112}, 'RESOURCE_SECOND_WARP'),
            ({'tsaadepthalphathreshold': 208}, 'RESOURCE_TRANSLUCENT_ALPHA_DISCARD'),
            ({'emissiveedgefadeexponent': 132, 'emissiveedgefadeinner': 136, 'emissiveedgefadeouter': 140}, 'RESOURCE_EMISSIVE_RIM'),
        ]:
            if group.keys() <= fields.keys() - carried:
                controls.update(group)
                lighting += f'#define {define} 1\n'.encode()
        unmapped = fields.keys() - offsets.keys() - controls.keys() - carried
        if unmapped:
            raise ValueError('Translucent FIX fields require a target mapping: ' + ', '.join(sorted(unmapped)))
        mapping = {k: SLOTS[k] for k in slots}
        layout = TranslucentLayout(
            number(data['shaderSet']),
            shader.name,
            frozenset(),
            '13' in slots,
            roles,
            mapping,
            frozenset(),
            max(map(int, mapping.values())) + 1,
            # Bit 0 of the glue flags is no blend mode: Titanfall 2 has it on premultiplied decals and not on its shields.
            additive=(number(data['blendStates'][0]) >> 7 & 31) == BLEND_ONE,
            vertex_alpha=bool(mask & 8),
            vertex_tint=bool(mask & 7),
        )
        original_buffer = source_json.with_suffix('.uber').read_bytes()
        buffer = bytearray(original_buffer)
        for field, (source_offset, size, scalar, count) in fields.items():
            if field in controls or field in carried:
                continue
            target_offset = offsets[field]
            if source_offset + size > len(original_buffer) or target_offset + size > len(buffer):
                raise ValueError('Translucent constant exceeds its buffer extent.')
            buffer[target_offset : target_offset + size] = original_buffer[source_offset : source_offset + size]
        buffer = bytes(buffer)
        if transform:
            if not all(map(math.isfinite, struct.unpack_from('<6f', buffer))):
                raise ValueError('Nonfinite FIX surface transform.')
            identity = struct.pack('<6f', 1, 0, -0.0, 1, 0, 0)
            constants = translucent_constants(identity + buffer[24:], 544, layout)
            constants = buffer[:24] + constants[24:]
        else:
            constants = translucent_constants(buffer, 544, layout)
        if 'uv2rotscalex' in fields and not source_uvs:
            constants = constants[:80] + buffer[24:48] + constants[104:]
        if 'layerblendramp' in fields:
            constants = constants[:24] + buffer[92:96] + constants[28:]
        if source_uvs:
            if not all(map(math.isfinite, struct.unpack_from(f'<{FIELD_BYTES // 4}f', original_buffer))):
                raise ValueError('Nonfinite FIX surface transform.')
            at = TARGET_REGISTER * 16
            constants = constants[:at] + original_buffer[:FIELD_BYTES] + constants[at + FIELD_BYTES :]
        if controls:
            constants = bytearray(constants)
            for key, at in controls.items():
                start, size, kind, count = fields[key]
                if size != (8 if key == 'uvdistortion2intensity' else 4) or start + size > len(original_buffer):
                    raise ValueError(f'Invalid constant extent for {key}')
                constants[at : at + size] = original_buffer[start : start + size]
            constants = bytes(constants)
        textures = {mapping[k]: original_texture(root, ref, k)[0] for k, ref in data['$textures'].items()}
        profile = layout, data['glueFlags'], data['rasterizerFlags'], '0xF0000000', 544
        emit_translucent(
            data,
            destination,
            package_name,
            material_name,
            'rgdc',
            profile,
            constants,
            textures,
            lighting_flags=lighting,
            normal_tangent_profile=normal_tangent_profile,
        )
        return 'translucent'
    if cut != ('alphatestreference' in fields):
        raise ValueError('Inconsistent FIX alpha test.')
    if '11' in slots:
        lighting += b'#define RESOURCE_COLOR_AO 1\n#define RESOURCE_TF_RGB_AO 1\n'
    if '12' in slots:
        lighting += b'#define RESOURCE_COLOR_CAVITY 1\n'
    if cut:
        lighting += (
            b'#define RESOURCE_COLOR_OPACITY_CUT 1\n' if '13' in slots else b'#define RESOURCE_COLOR_ALBEDO_CUT 1\n'
        )
    kind = 'cutout' if cut else ('unlit' if unlit else 'opaque')
    if direct:
        kind = 'direct_detail'
    elif flow_cut:
        kind = 'flow_cut'
        lighting += b'#define RESOURCE_COLOR_FLOW 1\n'
    elif flow_normal:
        kind = 'flow_normal'
        lighting += (
            b'#define RESOURCE_COLOR_FLOW 1\n#define RESOURCE_COLOR_DETAIL_NORMAL 1\n#define RESOURCE_FLOW_NORMAL 1\n'
        )
    elif layered:
        kind = 'layered'
        lighting += b'#define RESOURCE_COLOR_LAYERED 1\n'
    _emit_surface(
        data,
        source_json,
        root,
        destination,
        package_name,
        material_name,
        kind,
        roles,
        reflected_flags=lighting,
        color_mask=mask,
        normal_tangent_profile=normal_tangent_profile,
    )
    return kind


def import_compatible_fix(data, source_json, root, destination, package_name, material_name):
    kind = compatible_fix_profile(data)
    if kind is None:
        raise ValueError('Rigid source state is outside the declared-compatible surface profiles.')
    if kind == 'fade':
        return import_compatible_fade(data, source_json, root, destination, package_name, material_name)
    return _emit_surface(data, source_json, root, destination, package_name, material_name, kind, PROFILES[kind])


def _emit_surface(
    data,
    source_json,
    root,
    destination,
    package_name,
    material_name,
    kind,
    roles,
    *,
    reflected_flags=None,
    color_mask=0,
    normal_tangent_profile='packed',
):
    shader = source_shader(root, data)
    source_abi = inspect_shader_abi(shader)
    environment_reflection = source_environment_reflection(source_abi)
    used_roles = (
        roles
        if reflected_flags is not None
        else {k: v for k, v in roles.items() if not (kind == 'flow_cut' and k == '1')}
    )
    fields = surface_fields(source_abi, used_roles, kind == 'unlit')
    vertex_color = bool(color_mask) or kind == 'layered'
    vertex_tint = layered_vertex_tint(source_abi) if kind == 'layered' else color_mask in (7, 15)
    source_buffer = source_json.with_suffix('.uber').read_bytes()
    if 'opacity' in fields:
        at, length, scalar, count = fields['opacity']
        if (length, scalar, count) != (4, 3, 1) or struct.unpack_from('<f', source_buffer, at)[0] != 1:
            raise ValueError('Rigid surface fade permutations require opacity one in this static profile.')
    textures, evidence = {}, []
    for slot, reference in data['$textures'].items():
        image, receipt = original_texture(root, reference, slot)
        textures[SLOTS[slot]] = image
        receipt['target_slot'] = SLOTS[slot]
        evidence.append(receipt)
    target_roles = {SLOTS[slot]: role for slot, role in roles.items()}
    flags = b'#define RESOURCE_COMPATIBLE_MODEL 1\n'
    if reflected_flags is None and not environment_reflection:
        flags += b'#define RESOURCE_COLOR_NO_ENVIRONMENT 1\n'
    if reflected_flags is None and kind in ('detail_normal', 'layered'):
        brdf, ambient = source_pixel_lighting(shader, rigid=True)
        flags += ambient
        if brdf:
            flags += b'#define RESOURCE_TF2_UBER_BRDF 1\n'
    flags += (
        reflected_flags
        if reflected_flags is not None
        else KIND_FLAGS[kind]
    )
    if kind == 'layered' and 'uv1rotscalex' in fields:
        flags += (
            b'#define RESOURCE_LAYER_UV 1\n' if 'uv2rotscalex' in fields else b'#define RESOURCE_LAYER_SECOND_UV1 1\n'
        )
    surface_uv = 'uv1rotscalex' in fields and kind in ('cutout', 'opaque', 'unlit')
    if surface_uv and '17' in roles:
        from source_uvs import moved

        # The transform can belong to the emissive multiply map alone.
        surface_uv = moved(shader, '0') is not False
    emissive_rim = '4' in roles and EMISSIVE_RIM.keys() <= fields.keys()
    if emissive_rim:
        flags += b'#define RESOURCE_EMISSIVE_RIM 1\n'
    if surface_uv:
        flags += b'#define RESOURCE_SURFACE_UV 1\n'
    if vertex_tint:
        flags += b'#define RESOURCE_VERTEX_COLOR_TINT 1\n'
    destination = destination.resolve()
    if destination.exists():
        raise FileExistsError('Choose a fresh rigid surface output directory.')
    destination.parent.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix='.rigid-surface-', dir=destination.parent) as temp:
        folder = Path(temp)
        pixel = compile_hlsl(HERE / 'rigid-color-validation/rigid-color-ps.hlsl', 'ps_5_0', preamble=flags)
        vertex = compile_float_vertex(folder, vertex_color=vertex_color, normal_tangent_profile=normal_tangent_profile)
        instance_vertex = compile_float_vertex(
            folder, vertex_color=vertex_color, normal_tangent_profile=normal_tangent_profile, instanced=True
        )
        instance_pixel = compile_variant(HERE / 'rigid-color-validation/rigid-color-ps.hlsl', 'ps_5_0', preamble=flags)
        wrapper = float_wrapper(
            folder,
            pixel,
            vertex,
            max(map(int, target_roles)) + 1,
            instanced_pixel=instance_pixel,
            instanced_vertex=instance_vertex,
            pixel_flags=0x0004034002000D01 if vertex_color else 0x0004030002000D01,
            vertex_flags=(0x02000901 if normal_tangent_profile == 'float32' else 0x02000201)
            | (0x10 if vertex_color else 0),
        )
        target_abi = inspect_shader_abi(wrapper)
        extra = (
            {'uv1rotscalex': 'detailuvx', 'uv1rotscaley': 'detailuvy', 'uv1translate': 'detailuvtranslate'}
            if kind == 'detail_normal'
            else {'layerblendramp': 'layerblendramp'} if kind == 'layered' else {}
        )
        if surface_uv or ('detailTexture' in roles.values() and 'uv1rotscalex' in fields):
            extra.update(uv1rotscalex='detailuvx', uv1rotscaley='detailuvy', uv1translate='detailuvtranslate')
        if 'aspectratiomulv' in fields:
            extra['aspectratiomulv'] = 'aspectratiomulv'
        if kind == 'flow_cut':
            extra = {
                'uv1rotscalex': 'detailuvx',
                'uv1rotscaley': 'detailuvy',
                'uv1translate': 'detailuvtranslate',
                'uv2rotscalex': 'flowuvx',
                'uv2rotscaley': 'flowuvy',
                'uv2translate': 'flowscroll',
                'uvdistortionintensity': 'flowintensity',
                'alphatestreference': 'alphacutoff',
            }
        if kind == 'layered' and 'uv1rotscalex' in fields:
            extra.update(uv1rotscalex='detailuvx', uv1rotscaley='detailuvy', uv1translate='detailuvtranslate')
        if (kind == 'layered' and 'uv2rotscalex' in fields) or (reflected_flags is not None and kind == 'flow_normal'):
            extra.update(
                uv1rotscalex='detailuvx',
                uv1rotscaley='detailuvy',
                uv1translate='detailuvtranslate',
                uv2rotscalex='secondaryuvx',
                uv2rotscaley='secondaryuvy',
                uv2translate='secondarytranslate',
            )
            if kind == 'flow_normal':
                extra.update(
                    uv3rotscalex='flowuvx',
                    uv3rotscaley='flowuvy',
                    uv3translate='flowscroll',
                    uvdistortionintensity='flowintensity',
                )
        if '19' in roles:
            if kind == 'flow_cut':
                # The last UV basis drives the primary distortion, the second drives the auxiliary layer.
                extra.update(
                    uv2rotscalex='secondaryuvx',
                    uv2rotscaley='secondaryuvy',
                    uv2translate='secondarytranslate',
                    uv3rotscalex='flowuvx',
                    uv3rotscaley='flowuvy',
                    uv3translate='flowscroll',
                )
            extra['uvdistortion2intensity'] = 'flowsecondintensity'
        if kind == 'direct_detail' and 'uv1rotscalex' in fields and '17' not in roles:
            extra.update(uv1rotscalex='detailuvx', uv1rotscaley='detailuvy', uv1translate='detailuvtranslate')
        if '4' in roles:
            extra['emissivetint'] = 'emissivetint'
            if emissive_rim:
                extra.update(EMISSIVE_RIM)
            if '17' in roles and extra.get('uv1rotscalex') != 'detailuvx':
                extra.update(uv1rotscalex='emissiveuvx', uv1rotscaley='emissiveuvy', uv1translate='emissivescroll')
        if kind == 'cutout':
            extra['alphatestreference'] = 'alphacutoff'
        constants, mapping, defaults = translate_constants(source_buffer, fields, target_abi, extra)
        if kind == 'cutout' and not 0 <= struct.unpack_from('<f', constants, 188)[0] <= 1:
            raise ValueError('Invalid alpha cutoff.')
        state = {key: data[key] for key in MATERIAL_STATE_FIELDS if key in data}
        state.update(
            shaderType='rgdc',
            width=0,
            height=0,
            depth=0,
            features='0x1F5A92BD',
            blendStates=['0xF0000000'] * 8,
            surfaceProp=data.get('surfaceProp', 'default'),
            surfaceProp2=data.get('surfaceProp2', ''),
            **{'$textures': target_roles, '$textureTypes': target_roles, **dict.fromkeys(PASS_LINK_FIELDS, '0x0')},
        )
        project = folder / 'project'
        manifest = save_project(project, package_name, material_name, state, constants, wrapper, textures)
        assets = project / 'assets'
        build = json.loads(manifest.read_bytes())
        primary_entry = build['files'].pop()
        primary_path = (assets / primary_entry['_path']).with_suffix('.json')
        primary = json.loads(primary_path.read_bytes())
        for field, suffix, glue, raster, vsm in PASSES:
            scratch = folder / suffix
            child_state = depth_state(glue, raster, vsm)
            if kind == 'cutout':
                from import_cut_color_skn import write_float_cut_wrapper

                masked = '7' in textures
                shader_folder = folder / ('shader_' + suffix)
                shader_folder.mkdir()
                depth_set = write_float_cut_wrapper(shader_folder, masked=masked, vsm=vsm, surface_uv=surface_uv)
                depth_roles = {k: target_roles[k] for k in ('0', '7') if k in textures}
                two_sided = number(data['rasterizerFlags']) == 2
                depth_glue = (0x10200090 if vsm or two_sided else 0x10200010) | (0x400 if masked else 0)
                if number(data['rasterizerFlags']) == 0x16 and suffix == 'prepass':
                    depth_glue |= 1
                    child_state.update(depthStencilFlags='0x7')
                    raster = '0x16'
                elif not two_sided and not vsm:
                    raster = hex(number(raster) | 4)
                child_state.update(
                    glueFlags=hex(depth_glue),
                    glueFlags2='0x0',
                    features='0xAC1A5D6F',
                    samplers='0x1D0300',
                    rasterizerFlags='0x2' if two_sided and suffix == 'prepass' else raster,
                    **{'$textures': depth_roles, '$textureTypes': depth_roles},
                )
                child_constants, child_textures = constants, {k: textures[k] for k in depth_roles}
            elif kind == 'flow_cut':
                shader_folder = folder / ('shader_' + suffix)
                shader_folder.mkdir()
                depth_flags = b'#define RESOURCE_DEPTH_FLOW 1\n'
                if '11' in textures:
                    depth_flags += b'#define RESOURCE_FLOW_SECOND 1\n'
                if '7' in textures:
                    depth_flags += b'#define RESOURCE_DEPTH_MASK 1\n'
                if vsm:
                    depth_flags += b'#define RESOURCE_VSM 1\n'
                depth_pixel = compile_hlsl(HERE / 'skinned-cut-depth-ps.hlsl', 'ps_5_0', preamble=depth_flags)
                depth_vertex = compile_hlsl(
                    HERE / 'rigid-float-depth-vs.hlsl',
                    'vs_5_0',
                    preamble=depth_flags + b'#define RESOURCE_DEPTH_CUT 1\n',
                )
                instance_depth = compile_variant(
                    HERE / 'rigid-float-depth-vs.hlsl',
                    'vs_5_0',
                    preamble=depth_flags + b'#define RESOURCE_DEPTH_CUT 1\n',
                )
                depth_roles = {k: target_roles[k] for k in ('0', '7', '9', '11') if k in textures}
                depth_set = float_wrapper(
                    shader_folder,
                    depth_pixel,
                    depth_vertex,
                    max(map(int, depth_roles)) + 1,
                    samplers=3,
                    instanced_vertex=instance_depth,
                    cut_depth=True,
                    vsm=vsm,
                    pixel_flags=0x0000030002000000 if vsm else 0x02000000,
                    vertex_flags=0x02000001,
                )
                child_state.update(
                    glueFlags=hex(int(glue, 16) | 0x10),
                    samplers='0x1D0300',
                    rasterizerFlags='0x2' if field == '$depthPrepassMaterial' else raster,
                    **{'$textures': depth_roles, '$textureTypes': depth_roles},
                )
                child_constants, child_textures = constants, {k: textures[k] for k in depth_roles}
            else:
                depth_set = depth_wrapper(folder / ('shader_' + suffix), vsm)
                child_constants, child_textures = bytes(544), {}
            child_manifest = save_project(
                scratch,
                package_name,
                material_name + '_depth_' + suffix,
                child_state,
                child_constants,
                depth_set,
                child_textures,
            )
            child = json.loads(child_manifest.read_bytes())
            for entry in child['files']:
                if entry not in build['files']:
                    build['files'].append(entry)
                source = (scratch / 'assets' / entry['_path']).with_suffix(
                    '.msw' if entry['_type'] == 'shds' else '.dds' if entry['_type'] == 'txtr' else '.json'
                )
                target = (assets / entry['_path']).with_suffix(source.suffix)
                target.parent.mkdir(parents=True, exist_ok=True)
                reuse_companion_asset(source, target)
                if entry['_type'] == 'matl':
                    target.with_suffix('.uber').write_bytes(source.with_suffix('.uber').read_bytes())
                    primary[field] = entry['_path']
        if number(data.get('$colpassMaterial', 0)):
            name = material_name + '_colpass'
            route = 'material/' + name + '_rgdc.rpak'
            path = (assets / route).with_suffix('.json')
            path.write_text(
                json.dumps(primary | {'name': name, 'depthStencilFlags': '0x5'}, indent=2), encoding="utf-8"
            )
            path.with_suffix('.uber').write_bytes(constants)
            build['files'].append({'_type': 'matl', '_path': route})
            primary['$colpassMaterial'] = route
        primary_path.write_text(json.dumps(primary, indent=2), encoding="utf-8")
        build['files'].append(primary_entry)
        build.update(assetsDir=str(destination / 'assets'), outputDir=str(destination / 'output'))
        manifest.write_text(json.dumps(build, indent=2), encoding="utf-8")
        receipt = dict(
            schema='resource-compatible-rigid-material-v1',
            policy='compatible',
            source_material=data.get('name'),
            source_shader_contract=contract_digest(shader_contract(shader)),
            source_shader_sha256=source_abi['source_sha256'],
            source_surface=kind,
            source_environment_reflection=environment_reflection,
            target_environment_reflection=environment_reflection,
            source_json_sha256=sha256(source_json.read_bytes()).hexdigest(),
            source_uber_sha256=sha256(source_buffer).hexdigest(),
            constants=mapping,
            declared_defaults=defaults,
            textures=evidence,
            vertex_color=vertex_color,
            source_pixel_executed=False,
            pixel_equivalence_verified=False,
            runtime_verified=False,
            native_classification={key: data.get(key) for key in ('glueFlags', 'glueFlags2')},
            target_profile='s3-rgdc-' + kind + '-compatible',
            runtime_bindings=(
                {'gameTime': {'source_b2_byte': 300, 'target_b2_byte': 0}}
                if kind in ('flow_cut', 'flow_normal') or '17' in roles
                else {}
            ),
            retained_unused_source_slots=['1'] if kind == 'flow_cut' else [],
        )
        (project / 'conversion.json').write_text(json.dumps(receipt, indent=2), encoding="utf-8")
        publish_project(project, destination)
    return destination / 'build.json'


def import_compatible_fade(data, source_json, root, destination, package_name, material_name, *, scroll_only=False):
    from import_unlit_fix import TARGET_ADDITIVE

    shader = source_shader(root, data)
    abi = inspect_shader_abi(shader)
    expected = {
        'c_uv1RotScaleX',
        'c_uv1RotScaleY',
        'c_uv1Translate',
        'c_albedoTint',
        'c_opacity',
        'c_useAlphaModulateSpecular',
        'c_alphaEdgeFadeExponent',
        'c_alphaEdgeFadeInner',
        'c_alphaEdgeFadeOuter',
        'c_useAlphaModulateEmissive',
        'c_alphaDistanceFadeScale',
        'c_alphaDistanceFadeBias',
    }
    source_buffer = source_json.with_suffix('.uber').read_bytes()
    if len(source_buffer) != 224:
        raise ValueError('Scrolling rigid fade requires its original 224-byte constants.')
    if scroll_only:
        # t3 is populated by the exporter but unused by every admitted variant.
        source_fields(abi, {'0': 'albedoTexture'}, require_shadow=False)
        expected = {
            'c_uv1RotScaleX',
            'c_uv1RotScaleY',
            'c_uv1Translate',
            'c_albedoTint',
            'c_opacity',
            'c_useAlphaModulateSpecular',
            'c_useAlphaModulateEmissive',
            'c_tsaaMotionAlphaThreshold',
            'c_tsaaMotionAlphaRamp',
            'c_tsaaResponsiveFlag',
            'c_dofOpacityLuminanceScale',
        }
    observed = set()
    for stage in abi['stages']:
        for variant in stage['variants']:
            if variant['kind'] != 'standard':
                continue
            for buf in variant['abi']['constant_buffers']:
                if buf['registers'] != [{'first': 0, 'count': 1}]:
                    continue
                if buf['bytes'] != 224:
                    raise ValueError('Scrolling fade source material layout differs.')
                for field in buf['fields']:
                    if not field['used']:
                        continue
                    observed.add(field['name'])
                    if scroll_only and field['name'] == 'c_tsaaResponsiveFlag':
                        if struct.unpack_from('<I', source_buffer, field['offset'])[0] > 32767:
                            raise ValueError('Invalid motion responsive flag.')
                        continue
                    if field['type']['scalar_type'] != 3 or field['bytes'] % 4:
                        raise ValueError('Scrolling fade has an unsupported consumed constant type.')
                    values = struct.unpack_from('<' + 'f' * (field['bytes'] // 4), source_buffer, field['offset'])
                    if not all(map(math.isfinite, values)):
                        raise ValueError('Scrolling fade has a nonfinite consumed constant.')
    unmapped = observed - expected
    if unmapped:
        raise ValueError('Scrolling shader consumes fields without a target mapping: ' + ', '.join(sorted(unmapped)))
    has_scroll = any(name.startswith('c_uv1') for name in observed)
    image, evidence = original_texture(root, data['$textures']['0'], '0')
    destination = destination.resolve()
    if destination.exists():
        raise FileExistsError('Choose a fresh scrolling fade output directory.')
    destination.parent.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix='.rigid-fade-', dir=destination.parent) as temp:
        folder = Path(temp)
        defines = b'#define RESOURCE_FIX_SIMPLE_FADE 1\n#define RESOURCE_FIX_EDGE 1\n#define RESOURCE_FIX_FLOATPOS 1\n'
        if scroll_only:
            defines = (
                b'#define RESOURCE_FIX_SCROLL_ONLY 1\n#define RESOURCE_FIX_ADDITIVE 1\n'
                b'#define RESOURCE_FIX_FLOATPOS 1\n#define RESOURCE_FIX_MASK_REC709 1\n'
            )
        if not has_scroll:
            defines += b'#define RESOURCE_FIX_IDENTITY_UV 1\n'
        pixel = compile_hlsl(HERE / 'rigid-unlit-distortion-ps.hlsl', 'ps_5_0', preamble=defines)
        vertex = compile_hlsl(HERE / 'rigid-unlit-distortion-vs.hlsl', 'vs_5_0', preamble=defines)
        wrapper = float_wrapper(
            folder,
            pixel,
            vertex,
            1,
            instanced_pixel=compile_hlsl(
                HERE / 'rigid-unlit-distortion-ps.hlsl',
                'ps_5_0',
                preamble=defines + b'#define RESOURCE_FIX_INSTANCED 1\n',
            ),
            instanced_vertex=compile_hlsl(
                HERE / 'rigid-unlit-distortion-vs.hlsl',
                'vs_5_0',
                preamble=defines + b'#define RESOURCE_FIX_INSTANCED 1\n',
            ),
            blended=True,
            pixel_flags=0x0004030002000D01 if scroll_only else 0x0004034002000D01,
            vertex_flags=0x02000201 if scroll_only else 0x02000211,
        )
        state = {key: data[key] for key in MATERIAL_STATE_FIELDS if key in data}
        roles = {'0': 'albedoTexture'}
        state.update(
            shaderType='rgdc',
            width=0,
            height=0,
            depth=0,
            features='0x1F5A92BD',
            blendStates=TARGET_ADDITIVE,
            surfaceProp=data.get('surfaceProp', 'default'),
            surfaceProp2=data.get('surfaceProp2', ''),
            **{'$textures': roles, '$textureTypes': roles, **dict.fromkeys(PASS_LINK_FIELDS, '0x0')},
        )
        project = folder / 'project'
        manifest = save_project(project, package_name, material_name, state, source_buffer, wrapper, {'0': image})
        build = json.loads(manifest.read_bytes())
        build.update(assetsDir=str(destination / 'assets'), outputDir=str(destination / 'output'))
        manifest.write_text(json.dumps(build, indent=2), encoding="utf-8")
        receipt = dict(
            schema='resource-compatible-rigid-material-v1',
            policy='compatible',
            source_material=data.get('name'),
            source_shader_contract=contract_digest(shader_contract(shader)),
            source_shader_sha256=abi['source_sha256'],
            source_surface='scrolling-edge-distance-fade',
            source_uber_sha256=sha256(source_buffer).hexdigest(),
            target_uber_sha256=sha256(source_buffer).hexdigest(),
            textures=[evidence],
            source_pixel_executed=False,
            pixel_equivalence_verified=False,
            runtime_verified=False,
            output_targets=['SV_Target0'],
            native_classification={key: data.get(key) for key in ('glueFlags', 'glueFlags2')},
            runtime_bindings={'gameTime': {'source_b2_byte': 300, 'target_b2_byte': 0}},
            target_profile='s3-rgdc-scrolling-fade-compatible',
        )
        if scroll_only:
            receipt.update(
                source_surface='scrolling-additive-albedo',
                unused_source_slots=['3'],
                output_targets=['SV_Target' + str(i) for i in range(5)],
                target_profile='s3-rgdc-scrolling-additive-compatible',
            )
        (project / 'conversion.json').write_text(json.dumps(receipt, indent=2), encoding="utf-8")
        publish_project(project, destination)
    return destination / 'build.json'


def surface_fields(report, roles, unlit):
    # Optimized permutations may omit a texture consumed by other variants.
    from shader_contract import programs

    used = [{str(x['first']) for x in p['resources'] if x['kind'] == 2} for p in programs(report, 'pixel')]
    common = set.intersection(*used) if used else set()
    if not used or not set(roles) <= set.union(*used):
        raise ValueError('Surface has unresolved texture bindings')
    fields = source_fields(
        report, {k: v for k, v in roles.items() if k in common}, require_shadow=not unlit, require_responsive=not unlit
    )
    if '2' in roles:
        # The full shader samples gloss. perfGloss belongs to reduced variants only.
        fields.pop('perfgloss', None)
    return fields
