"""Original declared-compatible native32 WLD surface recipes using existing S3 backends.

Original source DDS data and mapped constants are retained. The S3 world
lighting/shadow/MRT implementation is reused; source pixel-math equivalence is
explicitly not claimed and strict policy never admits this recipe.
"""

from functools import lru_cache
from hashlib import sha256
import json
import math
from pathlib import Path
import re
import struct

import dds_header
from import_cut_color_wld import color_state, write_world_color, DEPTH_PASSES, BLEND
from import_cut_depth_wld import write_world_cut_depth
from import_wld_decal import TARGET_BLEND as TRANSLUCENT_BLEND
from import_cut_depth_skn import SOURCE_STATE, ZERO_LINKS
from material_creator import save_project, publish_project
from rut_scratch import TemporaryDirectory
from shader_abi import inspect_shader_abi
from shader_abi_plan import canonical
from shader_identity import shader_identity
from windows_shader_compiler import compile_hlsl
from write_shaderset import write_shaderset

HERE = Path(__file__).resolve().parent
ROUTE = ('WLD', 'WLDC', 'Declared target-compatible world surface shading')
ROLES = {'0': 'albedoTexture', '1': 'normalTexture', '2': 'glossTexture', '3': 'specTexture'}
TARGET_ROLES = ROLES | {'3': 'specularTexture'}
SURFACE_ROLES = {
    'base': ROLES,
    'unlit': {'0': 'albedoTexture'},
    'unlit_trans': {'0': 'albedoTexture'},
    'glass': ROLES,
    'uv_distort': ROLES | {'15': 'detailNormalTexture', '18': 'uvDistortionTexture'},
    'water': ROLES | {'15': 'detailNormalTexture', '18': 'uvDistortionTexture', '19': 'uvDistortion2Texture'},
    'alpha_layer': ROLES | {'4': 'emissiveTexture', '22': 'layerBlendTexture'},
    'cavity': ROLES | {'12': 'cavityTexture'},
    'detail': ROLES | {'14': 'detailTexture', '15': 'detailNormalTexture'},
    'layered': ROLES
    | {
        '22': 'layerBlendTexture',
        '23': 'albedo2Texture',
        '24': 'normal2Texture',
        '25': 'gloss2Texture',
        '26': 'spec2Texture',
    },
}
DETAIL_FIELDS = {'uv1rotscalex': 'detailrotx', 'uv1rotscaley': 'detailroty', 'uv1translate': 'detailtranslate'}


def surface_profile(data):
    slots = set(data.get('$textures', {}))
    translucent = bool(number(data.get('blendStateMask', 0)) & 1)
    if not slots or not slots <= set(WORLD_ROLES):
        return None
    if not all(isinstance(ref, str) and ref for ref in data['$textures'].values()):
        return None
    if set(SURFACE_ROLES['layered']) <= slots:
        return 'layered'
    if set(ROLES) <= slots:
        if '19' in slots:
            return 'water'
        if '18' in slots:
            return 'uv_distort'
        if '22' in slots:
            return 'alpha_layer'
        return 'glass' if translucent else 'base'
    if '0' in slots and slots <= {'0', '4', '13'}:
        return 'unlit_trans' if translucent else 'unlit'
    return None


WORLD_ROLES = {slot: role for layout in SURFACE_ROLES.values() for slot, role in layout.items()}
WORLD_ROLES.update({'11': 'aoTexture', '13': 'opacityMultiplyTexture', '17': 'emissiveMultiplyTexture'})

FIELD_MAP = {
    'fogcolorfactor': 'fogcolorfactor',
    'albedotint': 'tint',
    'opacity': 'opacity',
    'shadowbias': 'shadowbias',
    'tsaaresponsiveflag': 'responsive',
}
DEFAULT_USED = {}
# The emissive light by the angle of the surface to the view.
EMISSIVE_RIM = {
    'emissiveedgefadeexponent': 'emissiveedgeexponent',
    'emissiveedgefadeinner': 'emissiveedgeinner',
    'emissiveedgefadeouter': 'emissiveedgeouter',
}


def number(value):
    return int(str(value), 0)


def compatible_world_profile(data):
    """Select the material ABI independently of orthogonal render-state bits."""
    try:
        blend = list(map(number, data['blendStates']))
        fields = (
            'features',
            'samplers',
            'glueFlags',
            'glueFlags2',
            'rasterizerFlags',
            'depthStencilFlags',
            'blendStateMask',
        )
        return (
            data.get('version') == 12
            and data.get('headerBytes', 208) == 208
            and data.get('shaderType') == 'wld'
            and surface_profile(data) is not None
            and len(blend) in (4, 8)
            and all(0 <= value < 1 << 32 for value in blend)
            and all(0 <= number(data[key]) < 1 << 32 for key in fields)
            and data.get('numAnimationFrames') in (None, 0, 1)
            and data.get('$textureAnimation') in (None, '0x0', 0)
            and data.get('snapshotMaterial') in (None, '0x0', 0)
        )
    except (KeyError, TypeError, ValueError):
        return False


def source_shader(root, data):
    from shader_contract import source_path

    try:
        return source_path(root, data)
    except FileNotFoundError as error:
        raise ValueError(str(error)) from error


def layered_vertex_tint(report):
    uses = set()
    for stage in report['stages']:
        if stage['stage'] != 'pixel':
            continue
        for variant in stage['variants']:
            if variant['kind'] != 'standard':
                continue
            inputs = [x for x in variant['abi']['inputs'] if x['semantic'] == 'TEXCOORD' and x['index'] == 3]
            if len(inputs) != 1 or inputs[0]['mask'] != 15 or inputs[0]['used_mask'] not in (8, 15):
                raise ValueError('Layered source has no bounded vertex alpha/RGB interface.')
            uses.add(inputs[0]['used_mask'] == 15)
    if len(uses) != 1:
        raise ValueError('Layered source variants disagree on vertex RGB use.')
    return uses.pop()


def source_fields(report, roles=ROLES, require_responsive=True, require_shadow=True):
    # require_responsive/require_shadow are accepted for caller compatibility; the
    # consumed-field layout below is derived from the compiled ABI alone.
    del require_responsive, require_shadow
    result = {}
    material_roles = {int(k): canonical(v) for k, v in roles.items()}
    for stage in report['stages']:
        for variant in stage['variants']:
            if variant['kind'] != 'standard':
                continue
            abi = variant['abi']
            if stage['stage'] == 'pixel':
                bound = {r['first']: r for r in abi['resources'] if r['kind'] == 2 and r['first'] in material_roles}
                if set(bound) != set(material_roles):
                    raise ValueError('Source pixel variant lacks one of the declared material textures.')
                for slot, expected in material_roles.items():
                    row = bound[slot]
                    if canonical(row['name']) != expected or row['count'] != 1 or row['dimension'] != 4:
                        raise ValueError('Source material texture role/type differs from the declared surface recipe.')
            for buffer in abi['constant_buffers']:
                if buffer['registers'] != [{'first': 0, 'count': 1}]:
                    continue
                if buffer['bytes'] != 224 or canonical(buffer['name']) != 'cbufuberstatic':
                    raise ValueError('Source material buffer differs from the declared 224-byte world profile.')
                for field in buffer['fields']:
                    if not field['used']:
                        continue
                    name = canonical(field['name'])
                    shape = field['type']
                    if (
                        shape['shape'] not in (0, 1)
                        or shape['rows'] != 1
                        or shape['elements']
                        or shape['members']
                        or shape['scalar_type'] not in (3, 19)
                        or field['bytes'] != shape['columns'] * 4
                    ):
                        raise ValueError('Used source world material field has an unsupported type.')
                    current = (field['offset'], field['bytes'], shape['scalar_type'], shape['columns'])
                    if name in result and result[name] != current:
                        raise ValueError('Source world variants disagree on a consumed material field layout.')
                    result[name] = current
    return result


def translate_constants(source, fields, target_report, extra_fields=None):
    if len(source) != 224:
        raise ValueError('World source UBER must contain exactly 224 bytes.')
    target_fields = {}
    for stage in target_report['stages']:
        for variant in stage['variants']:
            if variant['kind'] != 'standard':
                continue
            for buffer in variant['abi']['constant_buffers']:
                if buffer['registers'] != [{'first': 0, 'count': 1}]:
                    continue
                for field in buffer['fields']:
                    target_fields.setdefault(canonical(field['name']), field)
    target = bytearray(544)
    # Native dither defaults when an optimized source permutation omits opacity.
    opacity = target_fields.get('opacity')
    if opacity:
        struct.pack_into('<f', target, opacity['offset'], 1.0)
    mapped, defaults = [], []
    field_map = FIELD_MAP | (extra_fields or {})
    for name, (at, length, kind, count) in fields.items():
        value = struct.unpack_from('<' + ('I' if kind == 19 else 'f') * count, source, at)
        if kind == 3 and not all(math.isfinite(x) and abs(x) < 1e6 for x in value):
            raise ValueError('Consumed source world constant is not finite.')
        if name in DEFAULT_USED:
            if value != DEFAULT_USED[name]:
                raise ValueError(f'Unsupported nondefault consumed world field: {name}.')
            defaults.append(dict(field=name, value=value, behavior='Declared target fog default'))
            continue
        if name not in field_map:
            raise ValueError(f'Unmapped consumed source world field: {name}.')
        other = target_fields.get(field_map[name])
        if other is None or other['bytes'] != length or other['type']['scalar_type'] != kind:
            raise ValueError(f'Target world constant shape does not match {name}.')
        if name == 'opacity' and not 0 <= value[0] <= 1:
            raise ValueError('World opacity is outside 0..1.')
        if name == 'tsaaresponsiveflag' and value[0] > 0x7FFF:
            raise ValueError('World responsive flag would overwrite motion encoding.')
        to = other['offset']
        target[to : to + length] = source[at : at + length]
        mapped.append(
            dict(source_field=name, source_offset=at, target_field=field_map[name], target_offset=to, bytes=length)
        )
    return bytes(target), mapped, defaults


def _receipt_guid(value):
    if isinstance(value, int) and not isinstance(value, bool):
        return value
    try:
        return int(str(value), 16)
    except ValueError:
        return None


@lru_cache(maxsize=2)
def _texture_index(receipt_path, modified, size, inode):
    # The stat triple is part of the cache key so an edited receipt is re-read.
    del modified, size, inode
    try:
        receipt = json.loads(receipt_path.read_text(encoding='utf-8-sig'))
    except (OSError, UnicodeDecodeError, json.JSONDecodeError) as error:
        raise ValueError(f'ReSearch export receipt is unreadable: {error}') from error
    textures, hashes = {}, {}
    for asset in receipt.get('assets', []):
        if asset.get('type') != 'txtr':
            continue
        guid = _receipt_guid(asset.get('guid', 0))
        if guid is None:
            continue
        generated = (f for f in asset.get('generated_files', []) if isinstance(f, str) and f.lower().endswith('.dds'))
        textures.setdefault(guid, set()).update(generated)
    for record in receipt.get('files', []):
        hashes.setdefault(record.get('path'), []).append(record)
    return textures, hashes


def texture_source(root, reference):
    if not isinstance(reference, str):
        raise ValueError('World texture reference must be an exact source path or GUID.')
    if re.fullmatch(r'0x[0-9a-fA-F]{1,16}', reference):
        receipt_path = root / 'resource-export.json'
        try:
            info = receipt_path.stat()
        except OSError:
            info = None
        if info is None or not receipt_path.is_file():
            raise ValueError('GUID world textures require the original ReSearch export receipt.')
        textures, hashes = _texture_index(receipt_path, info.st_mtime_ns, info.st_size, info.st_ino)
        files = textures.get(int(reference, 16), set())
        if len(files) != 1:
            raise ValueError('World texture GUID has no unique original exported DDS.')
        route = next(iter(files))
        records = hashes.get(route, [])
        if len(records) != 1:
            raise ValueError('World DDS has no unique hashed export record.')
    else:
        route = str(Path(reference.replace('\\', '/')).with_suffix('.dds'))
        records = []
    path = (root / route).resolve()
    if not path.is_relative_to(root.resolve()) or not path.is_file():
        raise ValueError('World DDS must be a regular file within the source root.')
    return path, records


@lru_cache(maxsize=1)
def original_texture(root, reference, slot):
    path, records = texture_source(root, reference)
    info = dds_header.validate(path)
    hasher = sha256()
    with path.open('rb') as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b''):
            hasher.update(chunk)
    digest = hasher.hexdigest()
    if records and digest != records[0].get('sha256'):
        raise ValueError('Original world DDS differs from its export receipt.')
    if not info.single_2d:
        raise ValueError('World DDS must have one authored 2D image, not an array/cube.')
    format_id = info.marker.hex() if info.format is None else info.format
    return path, dict(slot=slot, source_reference=reference, source_sha256=digest, format=format_id)


def write_world_depth(folder, vsm):
    defines = b'#define RESOURCE_VSM 1\n' if vsm else b''
    vertex = compile_hlsl(HERE / 'world-opaque-depth-vs.hlsl', 'vs_5_0', preamble=defines)
    pixel = compile_hlsl(HERE / 'rigid-vsm-ps.hlsl', 'ps_5_0') if vsm else None
    identity = shader_identity(vertex, pixel)
    sub = folder / ('vsm' if vsm else 'depth')
    sub.mkdir()
    # POSITION float3 matches the measured world-profile position bit, unlike
    # the rigid-model packed uint2 position route. Reuse existing serialization.
    return write_shaderset(sub, 'world-opaque:' + identity, pixel, vertex, depth_inputs=1)


def import_compatible_world(data, source_json, root, destination, package_name, material_name):
    if not compatible_world_profile(data):
        raise ValueError('Source state is outside the declared-compatible world surface recipe.')
    shader = source_shader(root, data)
    source_abi = inspect_shader_abi(shader)
    surface = surface_profile(data)
    roles = {slot: WORLD_ROLES[slot] for slot in data['$textures']}
    translucent = bool(number(data['blendStateMask']) & 1)
    vertex_masks = {
        x['used_mask']
        for stage in source_abi['stages']
        if stage['stage'] == 'pixel'
        for variant in stage['variants']
        if variant['kind'] == 'standard'
        for x in variant['abi']['inputs']
        if x['semantic'] == 'TEXCOORD' and x['index'] == 3
    }
    if len(vertex_masks) > 1 or vertex_masks - {0, 7, 8, 15}:
        raise ValueError('World variants disagree on vertex modulation.')
    modulation = next(iter(vertex_masks), 0)
    if surface in ('layered', 'alpha_layer'):
        layered_vertex_tint(source_abi)
    target_roles = roles | ({'3': 'specularTexture'} if '3' in roles else {})
    fields = source_fields(
        source_abi,
        roles,
        require_responsive=surface != 'unlit_trans',
        require_shadow='19' not in roles,
    )
    cut = 'alphatestreference' in fields
    source_buffer = source_json.with_suffix('.uber').read_bytes()
    textures, texture_receipts = {}, []
    for slot in roles:
        textures[slot], receipt = original_texture(root, data['$textures'][slot], slot)
        texture_receipts.append(receipt)
    destination = destination.resolve()
    if destination.exists():
        raise FileExistsError('Choose a fresh world material output directory.')
    destination.parent.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix='.world-material-', dir=destination.parent) as temp:
        folder = Path(temp)
        staged = folder / 'project'
        defines = ['MAPPED_FOG']
        if roles == ROLES and not translucent and not cut:
            defines.append('TF2_PROBE')
        # Blend layers and animated UVs are independent shader features.
        distortion = '18' in roles
        water = '19' in roles
        if water and not distortion:
            raise ValueError('Second distortion texture requires a primary distortion input')
        if surface in ('layered', 'alpha_layer'):
            defines.append(surface.upper())
        if distortion:
            defines.append('WATER' if water else 'UV_DISTORT')
        if '22' in roles and surface not in ('layered', 'alpha_layer'):
            defines.append('ALPHA_LAYER')
        if '15' in roles and distortion:
            defines.append('DISTORTION_NORMAL')
        if '17' in roles:
            defines.append('EMISSION_MULTIPLY')
        if surface in ('unlit', 'unlit_trans'):
            defines.append('UNLIT')
        if surface == 'unlit_trans':
            defines.append('UNLIT_TRANS')
        if translucent:
            defines.append('ALBEDO_ALPHA')
        if modulation & 7:
            defines.append('VERTEX_TINT')
        if modulation & 8 and surface not in ('layered', 'alpha_layer'):
            defines.append('VERTEX_ALPHA')
        for slot, flag in [
            ('4', 'EMISSION'),
            ('11', 'AO'),
            ('12', 'CAVITY'),
            ('13', 'OPACITY_MAP'),
            ('14', 'DETAIL_COLOR'),
            ('15', 'DETAIL_NORMAL'),
        ]:
            if slot in roles and not distortion:
                defines.append(flag)
        if cut:
            defines.append('ALBEDO_CUT')
        if 'uv1rotscalex' in fields:
            if not distortion:
                defines.append('UV1')
            if 'uv2rotscalex' in fields:
                defines.append('UV2')
            if 'uv3rotscalex' in fields:
                defines.append('UV3')
        flags = ''.join(f'#define RESOURCE_WLD_{name} 1\n' for name in defines).encode()
        wrapper = write_world_color(
            folder,
            cut=cut,
            extra_flags=flags,
            material_texture_count=max(8, max(map(int, roles)) + 1),
            translucent=translucent,
        )
        target_abi = inspect_shader_abi(wrapper)
        alpha_fields = {
            'usealphamodulateemissive': 'modulateemissive',
            'usealphamodulatespecular': 'modulatespecular',
            'tsaamotionalphathreshold': 'motionalphathreshold',
            'tsaamotionalpharamp': 'motionalpharamp',
            'dofopacityluminancescale': 'focusluminance',
        }
        extra_fields = {}
        if 'uv1rotscalex' in fields:
            extra_fields.update(DETAIL_FIELDS)
        if '22' in roles:
            extra_fields['layerblendramp'] = 'layerblendramp'
        if cut:
            extra_fields['alphatestreference'] = 'alphathreshold'
        if '4' in roles:
            extra_fields['emissivetint'] = 'emissiontint'
        if translucent:
            extra_fields.update(alpha_fields)
        for index in (2, 3):
            prefix = f'uv{index}'
            if prefix + 'rotscalex' in fields:
                for source, target in [('rotscalex', 'rotx'), ('rotscaley', 'roty'), ('translate', 'translate')]:
                    extra_fields[prefix + source] = prefix + target
        if distortion:
            extra_fields['uvdistortionintensity'] = 'distortionintensity'
        if water:
            extra_fields.update(
                uvdistortion2intensity='distortion2intensity', tsaadepthalphathreshold='depthalphathreshold'
            )
        constants, mapping, defaults = translate_constants(source_buffer, fields, target_abi, extra_fields)
        if surface == 'alpha_layer':
            # Source contract never alpha-divides specular; the existing target backend's
            # switch is explicitly enabled, using reflected target placement.
            target_field = next(
                (
                    f
                    for stage in target_abi['stages']
                    for variant in stage['variants']
                    if variant['kind'] == 'standard'
                    for buf in variant['abi']['constant_buffers']
                    if buf['registers'] == [{'first': 0, 'count': 1}]
                    for f in buf['fields']
                    if canonical(f['name']) == 'modulatespecular'
                ),
                None,
            )
            if target_field is None:
                raise ValueError('Target world backend lacks the modulateSpecular material constant.')
            constants = bytearray(constants)
            struct.pack_into('<f', constants, target_field['offset'], 1.0)
            constants = bytes(constants)
            defaults.append(
                dict(field='modulateSpecular', value=1.0, behavior='Source shader does not divide specular by alpha')
            )
        state = color_state(data, number(data['depthStencilFlags']) == 0x17)
        state.update({'$textures': target_roles, '$textureTypes': target_roles})
        two_sided = bool(number(data['glueFlags']) & 0x80)
        # Render-state bitfields are independent of texture/shader-family selection.
        state.update(
            {
                key: data[key]
                for key in (
                    'glueFlags',
                    'glueFlags2',
                    'rasterizerFlags',
                    'depthStencilFlags',
                    'blendStateMask',
                    'samplers',
                )
            }
        )
        if translucent:
            # TF|2 MRT0..2 map directly. S3 MRT4 carries the primary color blend,
            # with S3-only auxiliary outputs retaining their backend defaults.
            blend = TRANSLUCENT_BLEND.copy()
            blend[:3] = data['blendStates'][:3]
            blend[4] = data['blendStates'][0]
            state['blendStates'] = blend
        manifest = save_project(staged, package_name, material_name, state, constants, wrapper, textures)
        build = json.loads(manifest.read_text(encoding="utf-8"))
        original_entry = build['files'].pop()
        assets = staged / 'assets'
        primary_path = (assets / original_entry['_path']).with_suffix('.json')
        primary = json.loads(primary_path.read_text(encoding="utf-8"))

        def add_shader(path):
            route = f'shaderset/{path.stem}.rpak'
            target = (assets / route).with_suffix('.msw')
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(path.read_bytes())
            build['files'].append({'_type': 'shds', '_path': route, '$guid': path.stem})
            return path.stem

        sets = {}
        if not translucent:
            for vsm in (False, True):
                depth = (
                    write_world_cut_depth(folder, vsm=vsm, mask=False, vertex_alpha=bool(modulation & 8))
                    if cut
                    else write_world_depth(folder, vsm)
                )
                sets[vsm] = add_shader(depth)
        links = {}
        for field, suffix, raster in (DEPTH_PASSES if sets else ()):
            vsm = suffix == 'vsm'
            name = f'{material_name}_depth_{suffix}'
            route = f'material/{name}_wldc.rpak'
            value = (
                SOURCE_STATE
                | ZERO_LINKS
                | {
                    'name': name,
                    'shaderType': 'wldc',
                    'shaderSet': sets[vsm],
                    'features': '0xAC1A5D6F',
                    'glueFlags': '0x10200090' if vsm else '0x10200010',
                    'rasterizerFlags': raster,
                    'blendStates': BLEND if vsm else ['0x0'] * 8,
                    'samplers': '0x1D0300' if cut else '0x300',
                    'width': 0,
                    'height': 0,
                    'depth': 0,
                    'surfaceProp': data.get('surfaceProp', 'default'),
                    'surfaceProp2': data.get('surfaceProp2', ''),
                    '$textures': {},
                    '$textureTypes': {},
                    'textureSlotCount': 0,
                }
            )
            if two_sided:
                value['rasterizerFlags'] = hex(number(raster) & ~4)
            if cut:
                value.update(width=primary['width'], height=primary['height'], textureSlotCount=8)
                value['$textures'] = {'0': primary['$textures']['0']}
                value['$textureTypes'] = {'0': target_roles['0']}
            path = (assets / route).with_suffix('.json')
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(json.dumps(value, indent=2), encoding="utf-8")
            path.with_suffix('.uber').write_bytes(constants if cut else bytes(544))
            build['files'].append({'_type': 'matl', '_path': route})
            links[field] = route
        primary.update(links)
        if sets and (number(data['depthStencilFlags']) == 0x17 or number(data.get('$colpassMaterial', 0)) != 0):
            name = material_name + '_colpass'
            route = f'material/{name}_wldc.rpak'
            child = (
                primary
                | color_state(data, False)
                | links
                | {
                    'name': name,
                    '$textures': primary['$textures'],
                    '$textureTypes': target_roles,
                    'glueFlags2': primary['glueFlags2'],
                    'textureSlotCount': primary['textureSlotCount'],
                    'rasterizerFlags': '0x2' if two_sided else '0x6',
                    'width': primary['width'],
                    'height': primary['height'],
                }
            )
            path = (assets / route).with_suffix('.json')
            path.write_text(json.dumps(child, indent=2), encoding="utf-8")
            path.with_suffix('.uber').write_bytes(constants)
            build['files'].append({'_type': 'matl', '_path': route})
            primary['$colpassMaterial'] = route
        primary_path.write_text(json.dumps(primary, indent=2), encoding="utf-8")
        build['files'].append(original_entry)
        build.update(assetsDir=str(destination / 'assets'), outputDir=str(destination / 'output'))
        manifest.write_text(json.dumps(build, indent=2), encoding="utf-8")
        receipt = dict(
            schema='resource-compatible-world-material-v1',
            policy='compatible',
            source_json_sha256=sha256(source_json.read_bytes()).hexdigest(),
            source_shader_sha256=source_abi['source_sha256'],
            source_shader_contract=source_abi['shader_contract_digest'],
            target_shader_sha256=target_abi['source_sha256'],
            source_uber_sha256=sha256(source_buffer).hexdigest(),
            source_uber_bytes=224,
            target_uber_bytes=544,
            constants=mapping,
            declared_defaults=defaults,
            textures=texture_receipts,
            source_pixel_executed=False,
            pixel_equivalence_verified=False,
            runtime_verified=False,
            target_profile='s3-native32-world-' + surface + '-compatible',
            runtime_bindings=({'gameTime': {'source_b2_byte': 300, 'target_b2_byte': 0}} if distortion else {}),
            source_surface=surface,
            source_material=data.get('name'),
            native_compiler_classification={
                'source_glue_flags': data['glueFlags'],
                'source_glue_flags2': data['glueFlags2'],
                'target_glue_flags': primary['glueFlags'],
                'target_glue_flags2': primary['glueFlags2'],
            },
            target_vertex_input_flags='0x79000211' if modulation else '0x79000201',
            vertex_alpha_used=bool(modulation & 8),
            vertex_color_used=bool(modulation & 7),
            notes=[
                'Uses the existing original S3 world lighting/shadow-atlas/structured-light/MRT backend.',
                'Source DDS bytes, declared texture roles and mapped consumed constants are preserved.',
                'Unconsumed source fields are retained by the source receipt and do not affect admitted source '
                'variants.',
                'Strict pixel equivalence, native runtime acceptance and lighting parity remain unverified.',
            ],
        )
        (staged / 'conversion.json').write_text(json.dumps(receipt, indent=2), encoding="utf-8")
        publish_project(staged, destination)
    return destination / 'build.json'
