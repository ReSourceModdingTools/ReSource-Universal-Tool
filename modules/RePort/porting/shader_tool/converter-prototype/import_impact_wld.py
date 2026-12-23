"""Original TF2 AO/opacity and unlit impact-decal pixel contracts on S3 RGDU."""

from pathlib import Path
from tempfile import TemporaryDirectory
from import_projected_decal import write_rgdu, SHARED_STATE
from import_wld_decal import SOURCE_BLEND, TARGET_BLEND, ZERO_LINKS
from import_opaque_fix import texture_for_slot
from import_translucent_skn import AO_DECAL, translucent_constants
from import_unlit_trans_skn import UnlitLayout, unlit_trans_constants
from skn_translucent_shader import compile_translucent_pixel
from sknp_instancing import compile_variant
from windows_shader_compiler import compile_hlsl
from shader_contract import material_shader
from material_creator import save_project

HERE = Path(__file__).resolve().parent
ROUTE = ("WLD", "RGDU", "Original AO/opacity or unlit projected impact decal")


def profile(data):
    try:
        identity = int(data.get('shaderSet', '0'), 0)
    except (ValueError, TypeError):
        return None
    roles = AO_DECAL.source_roles if '13' in data.get('$textures', {}) else {'0': 'albedoTexture'}
    entry = (None, roles)
    if data.get('shaderType') != 'wld':
        return None
    if set(data.get('$textures', {})) != set(entry[1]) or data.get('blendStates') != SOURCE_BLEND:
        return None
    if data.get('glueFlags') != ('0x72000003' if roles == AO_DECAL.source_roles else '0x10000003'):
        return None
    if any(data.get(k) != v for k, v in (SHARED_STATE | ZERO_LINKS).items()):
        return None
    return identity, entry


def import_impact_wld(data, source_json, root, destination, package_name, material_name):
    selected = profile(data)
    if not selected:
        raise ValueError('Unsupported original impact-decal shader/state contract.')
    identity, (digest, roles) = selected
    root = Path(root).resolve()
    shader, digest = material_shader(root, data)
    # The shared translator checks every source scalar and the unchanged UBER layout.
    if roles == AO_DECAL.source_roles:
        constants = translucent_constants(source_json.with_suffix('.uber').read_bytes(), 544)
        pixel = compile_translucent_pixel(ao=True, opacity_map=True, vertex_alpha=True)
        instance = compile_translucent_pixel(ao=True, opacity_map=True, vertex_alpha=True, instanced=True)
        mapping = AO_DECAL.slots
        count = 8
    else:
        layout = UnlitLayout(
            identity,
            shader.name,
            digest,
            'Original unlit projected impact',
            masked=False,
            vertex_alpha=True,
            vertex_tint=True,
            motion=True,
            fog=True,
        )
        constants = unlit_trans_constants(source_json.with_suffix('.uber').read_bytes(), layout)
        flags = (
            b'#define RESOURCE_UNLIT_VERTEX_ALPHA 1\n#define RESOURCE_UNLIT_VERTEX_TINT 1\n'
            b'#define RESOURCE_UNLIT_MOTION 1\n'
        )
        pixel = compile_hlsl(HERE / 'skinned-unlit-translucent-ps.hlsl', 'ps_5_0', preamble=flags)
        instance = compile_variant(
            HERE / 'skinned-unlit-translucent-ps.hlsl', 'ps_5_0', preamble=flags
        )
        mapping = {'0': '0'}
        count = 1
    textures = {
        mapping[slot]: texture_for_slot(root, value, slot, extended=True, allow_bc1_normal=True, allow_r8g8_normal=True)
        for slot, value in data['$textures'].items()
    }
    output_roles = {mapping[slot]: role for slot, role in roles.items()}
    state = dict(
        SHARED_STATE | ZERO_LINKS,
        shaderType='rgdu',
        width=0,
        height=0,
        depth=0,
        glueFlags='0x56000023',
        blendStates=TARGET_BLEND,
        features='0x1F5A92BD',
        surfaceProp=data.get('surfaceProp', 'default'),
        surfaceProp2='',
    )
    state['$textures'] = output_roles
    state['$textureTypes'] = output_roles
    with TemporaryDirectory(prefix='resource-impact-decal-') as tmp:
        wrapper = write_rgdu(Path(tmp), pixel=pixel, instanced_pixel=instance, texture_count=count)
        return save_project(destination, package_name, material_name, state, constants, wrapper, textures)
