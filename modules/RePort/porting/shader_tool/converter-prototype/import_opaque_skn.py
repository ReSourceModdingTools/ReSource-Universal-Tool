"""Standalone opaque SKN-to-SKNP rule for verified skinned opaque material layouts."""
from dataclasses import dataclass
from hashlib import sha256
import json
import math
from pathlib import Path
import struct

from convert_shader import SKIN_DEPTH_CONTRACT, SKIN_VSM_CONTRACT, convert_depth
from import_opaque_fix import AO_CAVITY, EMISSIVE, FOUR_MAP, MATERIAL_LAYOUT, texture_for_slot, write_json
from material_creator import ASSET_NAME, OPAQUE_TEXTURE_ROLES, PACKAGE_NAME, add_pass_material, save_project, publish_project
from rut_scratch import TemporaryDirectory
from shader_contract import material_shader, contract_digest, shader_contract
from source_lighting_features import source_lighting_flags
from shader_identity import shader_identity
from windows_shader_compiler import compile_hlsl
from sknp_instancing import color_stages, compile_variant

HERE = Path(__file__).resolve().parent
SOURCE_GUID = 0xBD04CCCC982F8C15
SOURCE_SHADER = "uberAoCavEmitSamp2222222_skn.msw"
SOURCE_COLOR_CONTRACTS = {
    "40dcb2f1d706e49929279c3ddc9672124d02786f409c494d51c24148eb5327db",  # base common
    "29e9e485f827799a248d8eaab5cc063b26c17d7e9c6d2d4391337189613fbc11",  # common(11)
}
SOURCE_PASS_LINKS = {
    "$depthShadowMaterial": "0xa4728358c3b043ca",
    "$depthPrepassMaterial": "0x370baba9d9147f3d",
    "$depthVSMMaterial": "0x12dce94708487f8c",
    "$depthShadowTightMaterial": "0x0",
    "$textureAnimation": "0x0",
}
TWO_SIDED_PASS_LINKS = SOURCE_PASS_LINKS | {"$depthPrepassMaterial": "0x42dcd1a01290537c"}
COLOR_ROLES = {**OPAQUE_TEXTURE_ROLES, "4": "emissiveTexture", "5": "aoTexture", "6": "cavityTexture"}
TARGET_SLOTS = {"0": "0", "1": "1", "2": "2", "3": "3", "4": "4", "11": "5", "12": "6"}
DEPTH_PASSES = (
    ("$depthShadowMaterial", "shadow", "0x10200080", "0x22", SKIN_DEPTH_CONTRACT),
    ("$depthPrepassMaterial", "prepass", "0x10200000", "0x6", SKIN_DEPTH_CONTRACT),
    ("$depthVSMMaterial", "vsm", "0x10200080", "0x2", SKIN_VSM_CONTRACT),
    ("$depthShadowTightMaterial", "shadow_tight", "0x10200080", "0x42", SKIN_DEPTH_CONTRACT),
)
CONSTANT_FIELDS = ((96, 356, 12), (160, 372, 12), (172, 196, 4), (188, 220, 4))
AO_ONLY_FLAGS = b"#define RESOURCE_COLOR_AO 1\n#define RESOURCE_TF_RGB_AO 1\n"
AO_ONLY_SLOTS = {slot: target for slot, target in TARGET_SLOTS.items() if slot not in ("4", "12")}
AO_ONLY_ROLES = {slot: COLOR_ROLES[slot] for slot in AO_ONLY_SLOTS.values()}


@dataclass(frozen=True)
class SkinLayout:
    guid: int
    shader: str
    contracts: frozenset
    slots: dict
    roles: dict
    pixel_count: int
    flags: bytes
    label: str
    vertex_color: bool = False


SEVEN_MAP_SKIN = SkinLayout(
    SOURCE_GUID,
    SOURCE_SHADER,
    frozenset(SOURCE_COLOR_CONTRACTS),
    TARGET_SLOTS,
    COLOR_ROLES,
    7,
    b"#define RESOURCE_SKIN_COLOR 1\n",
    "Seven-map opaque color",
)
SKIN_LAYOUTS = (
    SEVEN_MAP_SKIN,
    SkinLayout(
        0x78770D4C64604199,
        "uberSamp2222_skn.msw",
        frozenset(
            {
                "7861efc33f089a326d6d69093e9c7d30e7451b622c5e1353e674d08310b5c733",
                "1633566e2cf3a540b2bc8f8cb9d603fcde0cd38da8e9b622e7f2b008378f7546",
            }
        ),
        FOUR_MAP.slots,
        FOUR_MAP.roles,
        4,
        FOUR_MAP.preamble,
        "Four-map opaque color",
    ),
    SkinLayout(
        0x34A7BB3C163A8139,
        "uberAoCavSamp222222_skn.msw",
        frozenset(
            {
                "3ea28353482aeea19fb748dc6a5c9c825be9aa920353caaa82af9f3ea03e09ea",
                "12a852405e74a1c9c180e234e9cb4567f7bccb30774fc0e0af39d1cfc2423f7b",
            }
        ),
        AO_CAVITY.slots,
        AO_CAVITY.roles,
        7,
        AO_CAVITY.preamble,
        "Opaque color with AO and cavity",
    ),
    SkinLayout(
        0x1EE7EE3B8CC8D095,
        "uberEmitEntcolmeSamp22222_skn.msw",
        frozenset(
            {
                "ad4668046d49217dd2c2c76ee4b74e11a279a429349773ca5f00a615dfb2be77",
                "85399523b795e8a782f968656af9e2463e699b206350481c0accc63f9d0aa5b2",
            }
        ),
        EMISSIVE.slots,
        EMISSIVE.roles,
        5,
        EMISSIVE.preamble,
        "Opaque color with entity-tinted emissive",
    ),
    SkinLayout(
        0x3CD317CCBC8CB490,
        "uberEmitSamp22222_skn.msw",
        frozenset(
            {
                "6754beb7bd0ebf579c537d0d85eadf6207be56aa7584363e94da9fdff8f9fe1f",
                "5f5bc2b2de0281e95f54915b370ff4933090c44dd2022f48725e08c50244ebf6",
            }
        ),
        EMISSIVE.slots,
        EMISSIVE.roles,
        5,
        b"#define RESOURCE_COLOR_EMISSIVE 1\n",
        "Opaque color with emissive",
    ),
    SkinLayout(
        0xC3ACAF7F1DC7F389,
        "uberAoCavEmitEntcolmeSamp2222222_skn.msw",
        frozenset(
            {
                "cc118f530004ba88825e04b78d714cee1cb82a77bef57edfd3588d54b9331bb2",
                "7e7508f6cf251917526ccb40915cb1f41451eeb97477419852686eca4da6a47f",
            }
        ),
        TARGET_SLOTS,
        COLOR_ROLES,
        7,
        AO_CAVITY.preamble + EMISSIVE.preamble,
        "Seven-map opaque color with entity-tinted emissive",
    ),
    SkinLayout(
        0x2A685D3FB8F6E094,
        "uberAoSamp22222_skn.msw",
        frozenset(
            {
                "b067c9abb5c756abb79c82664ac299e7a54c2e2743e36d3bb05c3d495909b603",
                "07712c449b5e6d2f3ab2a5b0be8f364759c031a0d046cad2c79a21cb0742f420",
            }
        ),
        AO_ONLY_SLOTS,
        AO_ONLY_ROLES,
        6,
        AO_ONLY_FLAGS,
        "Opaque color with AO",
    ),
    SkinLayout(
        0x5E6F518703E65750,
        "uberAoEmitEntcolmeSamp222222_skn.msw",
        frozenset(
            {
                "b19856d6d910727b2455a861511009327f88dbd16e3c93d613ff3cfec4ed4269",
                "d72ada0010fbcda49bb19ab1a71b3cbb1d993c1eece6c3eaecd18c35e67e7c43",
            }
        ),
        {**AO_ONLY_SLOTS, "4": "4"},
        {**AO_ONLY_ROLES, "4": "emissiveTexture"},
        6,
        AO_ONLY_FLAGS + EMISSIVE.preamble,
        "Opaque color with AO and entity-tinted emissive",
    ),
    SkinLayout(
        0xE351A97DDEC1E08C,
        "uberAoEmitSamp222222_skn.msw",
        frozenset(
            {
                "b6158c0bb757b659c350879f59203176f9bb8ddcf84d29be1ca049a107ddc318",
                "e8983b91d27ef3cf5636bd5c4cde72023b786c6cae32cab63e173a0b373386f6",
            }
        ),
        {**AO_ONLY_SLOTS, "4": "4"},
        {**AO_ONLY_ROLES, "4": "emissiveTexture"},
        6,
        AO_ONLY_FLAGS + b"#define RESOURCE_COLOR_EMISSIVE 1\n",
        "Opaque color with AO and emissive",
    ),
    SkinLayout(
        0xEF93230A71C8E8E4,
        "uberVcolaoSamp2222_skn.msw",
        frozenset(
            {
                "84696b695e1c9a76fa66f4e4412339e22e4c9e39dd6457f8d24906dc3f7a1521",
                "2abd13c5b95a6bae687018b63b739d695b223e21d202b66e18c2a40ade9efa0c",
            }
        ),
        FOUR_MAP.slots,
        FOUR_MAP.roles,
        4,
        b"#define RESOURCE_VERTEX_COLOR_AO 1\n",
        "Opaque color with vertex AO",
        vertex_color=True,
    ),
    SkinLayout(
        0xD95C294146488100,
        "uberVcoltSamp2222_skn.msw",
        frozenset(
            {
                "fb21365b85209f1d1de7f1aa8fec8368a0b3df603d1424e5600b6977bca9e84b",
                "6ca0dada378508e1bec714080445cf9ae0bc4740c9cf9bf52c49436711b63e5e",
            }
        ),
        FOUR_MAP.slots,
        FOUR_MAP.roles,
        4,
        b"#define RESOURCE_VERTEX_COLOR_TINT 1\n",
        "Opaque color with vertex tint",
        vertex_color=True,
    ),
    SkinLayout(
        0xA41554B11419CF50,
        "uberVcolaoEmitSamp22222_skn.msw",
        frozenset({"84421082f5a487ff2145f0c2f7dbb2b61e3f4379108d61df26432abde3aee742"}),
        EMISSIVE.slots,
        EMISSIVE.roles,
        5,
        b"#define RESOURCE_VERTEX_COLOR_AO 1\n#define RESOURCE_COLOR_EMISSIVE 1\n",
        "Opaque color with vertex AO and emissive",
        vertex_color=True,
    ),
    SkinLayout(
        0x9EBE4785507AD885,
        "uberVcoltAoCavSamp222222_skn.msw",
        frozenset({"43c53235e9337cfc72394f5e31baafbc2f596050ef3cb45fae5603896d6dabef"}),
        AO_CAVITY.slots,
        AO_CAVITY.roles,
        7,
        AO_CAVITY.preamble + b"#define RESOURCE_VERTEX_COLOR_TINT 1\n",
        "Opaque color with vertex tint, AO and cavity",
        vertex_color=True,
    ),
    SkinLayout(
        0x66B92D248517B872,
        "uberVcoltEmitEntcolmeSamp22222_skn.msw",
        frozenset({"ebc056f291abb6052bd0d2cf191b1807052a9380e553a0b64589bef9d3dfa3d0"}),
        EMISSIVE.slots,
        EMISSIVE.roles,
        5,
        EMISSIVE.preamble + b"#define RESOURCE_VERTEX_COLOR_TINT 1\n",
        "Opaque color with vertex tint and entity-tinted emissive",
        vertex_color=True,
    ),
    SkinLayout(
        0xEAD4C610C4C56FB8,
        "uberVcoltAoSamp22222_skn.msw",
        frozenset({"6a1f938d5a8d56c8f3f58124d4859a4ab552a34fcd5b355109d596aa3b6109f7"}),
        AO_ONLY_SLOTS,
        AO_ONLY_ROLES,
        6,
        AO_ONLY_FLAGS + b"#define RESOURCE_VERTEX_COLOR_TINT 1\n",
        "Opaque color with vertex tint and AO",
        vertex_color=True,
    ),
    SkinLayout(
        0xF1C84558B2DB4BF0,
        "uberVcolaoAoCavSamp222222_skn.msw",
        frozenset({"7d60fc7807a743a941b4128c6effb5979e1fa6e0d2e7dd6d4927d218a4d8a34a"}),
        AO_CAVITY.slots,
        AO_CAVITY.roles,
        7,
        AO_CAVITY.preamble + b"#define RESOURCE_VERTEX_COLOR_AO 1\n",
        "Opaque color with vertex AO, AO and cavity",
        vertex_color=True,
    ),
    SkinLayout(
        0x4B286BF8A8C8338E,
        "uberVcolaoAoCavEmitEntcolmeSamp2222222_skn.msw",
        frozenset({"c01ca23ec5bc84cbb7ba58dc8094a6ac15b61865895622d8821f84e75d2c0488"}),
        TARGET_SLOTS,
        COLOR_ROLES,
        7,
        AO_CAVITY.preamble + EMISSIVE.preamble + b"#define RESOURCE_VERTEX_COLOR_AO 1\n",
        "Opaque color with vertex AO, AO, cavity and entity-tinted emissive",
        vertex_color=True,
    ),
    SkinLayout(
        0xDDCDF8C08DE6CA73,
        "uberVcoltEmitSamp22222_skn.msw",
        frozenset({"ee441fc8e88dafe427543aad36cb6e48b453944287aa8b4d1f638ab675a03d07"}),
        EMISSIVE.slots,
        EMISSIVE.roles,
        5,
        b"#define RESOURCE_VERTEX_COLOR_TINT 1\n#define RESOURCE_COLOR_EMISSIVE 1\n",
        "Opaque color with vertex tint and emissive",
        vertex_color=True,
    ),
    SkinLayout(
        0x82E6BDF741EB644E,
        "uberVcoltCavSamp22222_skn.msw",
        frozenset({"e26dc188a2bf36bd65cbd99c83ce987325726ba08e809840ca462b68555cc122"}),
        {**FOUR_MAP.slots, "12": "6"},
        {**FOUR_MAP.roles, "6": "cavityTexture"},
        7,
        b"#define RESOURCE_VERTEX_COLOR_TINT 1\n#define RESOURCE_COLOR_CAVITY 1\n",
        "Opaque color with vertex tint and cavity",
        vertex_color=True,
    ),
    SkinLayout(
        0x1E9CFA45D12E01B6,
        "uberAoEmitEntcolmeEntcolmdSamp222222_skn.msw",
        frozenset({"9804a692dc7f7d9827c17a805fe643ef46961c08072d869bf58a18f17ab7c25d"}),
        {**AO_ONLY_SLOTS, "4": "4"},
        {**AO_ONLY_ROLES, "4": "emissiveTexture"},
        6,
        AO_ONLY_FLAGS + EMISSIVE.preamble + b"#define RESOURCE_TF_ENTITY_DIFFUSE 1\n",
        "Opaque color with AO and entity-tinted diffuse and emissive",
    ),
    SkinLayout(
        0x446904D48DEB119F,
        "uberEmitEmulEefUv1sUv1atUV2000001Samp222222_skn.msw",
        frozenset({"f4aa3932d28533f6f5b4e7f12ccca3824e5c8bf5e2bbde30f95bb168dafd544c"}),
        EMISSIVE.slots | {"17": "10"},
        EMISSIVE.roles | {"10": "emissiveMultiplyTexture"},
        11,
        b"#define RESOURCE_COLOR_EMISSIVE 1\n#define RESOURCE_EMISSIVE_MULTIPLY 1\n"
        b"#define RESOURCE_EMISSIVE_SCREEN_EDGE 1\n",
        "Opaque color with screen-space emissive multiply and edge fade",
    ),
    SkinLayout(
        0xD8788F2718F49EBD,
        "uberEmitEmulUv1atUV2000001Samp222222_skn.msw",
        frozenset({"72faf1696041cb029e11631faccc4c31b1d4136117fd2d9184ae9ee738cabb4c"}),
        EMISSIVE.slots | {"17": "10"},
        EMISSIVE.roles | {"10": "emissiveMultiplyTexture"},
        11,
        b"#define RESOURCE_COLOR_EMISSIVE 1\n#define RESOURCE_EMISSIVE_MULTIPLY 1\n",
        "Opaque color with animated emissive multiply",
    ),
)


def choose_skin_layout(data):
    matches = [layout for layout in SKIN_LAYOUTS if matches_skin_layout(data, layout)]
    from shader_contract import surface_layout

    return surface_layout(data, matches)


def recognizes_opaque_skn(data):
    return choose_skin_layout(data) is not None


def matches_skin_layout(data, layout):
    """Select a shader/texture ABI independently of opaque render-state variants."""
    try:
        fields = (
            'features',
            'samplers',
            'glueFlags',
            'glueFlags2',
            'rasterizerFlags',
            'depthStencilFlags',
            'blendStateMask',
            'uberBufferFlags',
        )
        values = {key: int(str(data[key]), 0) for key in fields}
        blend = [int(str(value), 0) for value in data['blendStates']]
        textures = data.get('$textures')
        roles = {slot: layout.roles[target] for slot, target in layout.slots.items()}
        return (
            data.get('shaderType') == 'skn'
            and values['glueFlags'] & 0x56000000 == 0x56000000
            and isinstance(textures, dict)
            and textures.keys() == layout.slots.keys()
            and data.get('$textureTypes') in (None, roles)
            and all(0 <= value < 1 << 32 for value in values.values())
            and len(blend) in (4, 8)
            and all(0 <= value < 1 << 32 for value in blend)
            and not (values['blendStateMask'] & 1)
        )
    except (KeyError, TypeError, ValueError):
        return False


def skin_constants(source, layout=SEVEN_MAP_SKIN):
    if len(source) != 224:
        raise ValueError("The opaque SKN layout requires a 224-byte TF|2 UBER buffer.")
    animated_fields = ()
    if b'RESOURCE_EMISSIVE_MULTIPLY' in layout.flags:
        animated_fields = ((0, 0, 24),)
        if b'RESOURCE_EMISSIVE_SCREEN_EDGE' in layout.flags:
            animated_fields += ((132, 132, 12),)
    fields = (*CONSTANT_FIELDS, *animated_fields)
    values = (*struct.unpack_from("<3f", source, 96), *struct.unpack_from("<4f", source, 160))
    animated_values = tuple(
        value for start, _, count in animated_fields for value in struct.unpack_from(f"<{count // 4}f", source, start)
    )
    (responsive,) = struct.unpack_from("<I", source, 188)
    if not all(map(math.isfinite, (*values, *animated_values))) or responsive >= (1 << 15):
        raise ValueError("SKN material tint, bias, or responsive flag is outside the supported range.")
    needs_extended_buffer = layout.pixel_count in (7, 11) or ("5" in layout.roles and "4" not in layout.roles)
    target = bytearray(544 if needs_extended_buffer else 512)
    for start, end, count in fields:
        target[end : end + count] = source[start : start + count]
    return bytes(target)


def skin_color_wrapper(folder, layout=SEVEN_MAP_SKIN, *, variable_weights=True, lighting_flags=b''):
    pixel = compile_hlsl(
        HERE / "rigid-color-validation/rigid-color-ps.hlsl",
        "ps_5_0",
        preamble=layout.flags + lighting_flags,
    )
    vertex_preamble = b"#define RESOURCE_SKIN_VERTEX_COLOR 1\n" if layout.vertex_color else b""
    vertex_preamble += (
        b"#define RESOURCE_SKIN_VARIABLE_WEIGHTS 1\n"
        if variable_weights
        else b"#define RESOURCE_SKIN_THREE_WEIGHTS 1\n"
    )
    vertex_path = HERE / "skinned-color-validation/skinned-color-vs.hlsl"
    vertex = compile_hlsl(vertex_path, "vs_5_0", preamble=vertex_preamble)
    instanced = (
        compile_variant(
            HERE / "rigid-color-validation/rigid-color-ps.hlsl", "ps_5_0", preamble=layout.flags + lighting_flags
        ),
        compile_variant(vertex_path, "vs_5_0", preamble=vertex_preamble),
    )
    return write_skin_color_wrapper(
        folder, pixel, vertex, layout.pixel_count, vertex_color=layout.vertex_color, instanced=instanced
    )


def write_skin_color_wrapper(folder, pixel, vertex, pixel_count, *, vertex_color=False, instanced=None, blended=False):
    identity = shader_identity(pixel, vertex, *(instanced or ()))
    guid, ps, vs = (
        int.from_bytes(
            sha256(
                f"resource-converter:sknp:{identity}:{pixel_count}:{int(vertex_color)}:{int(blended)}:{stage}".encode()
            ).digest()[:8],
            "little",
        )
        for stage in ("set", "pixel", "vertex")
    )
    flags = 0x0004034002000D01 if vertex_color else 0x0004030002000D01
    count = 0x01000000000000FF
    ps_header = struct.pack("<QIIIIQQ", count, 0, 0, len(pixel), 24, flags, 0)
    vertex_flags = 0x02005212 if vertex_color else 0x02005202
    from skinned_frame_policy import color_input_flags, frame_input_flags

    vertex_flags = color_input_flags(frame_input_flags(vertex_flags), vertex)
    vs_header = struct.pack("<QIIIIQQ", count, 0, 0, len(vertex), 24, vertex_flags, flags)
    if instanced:
        pixel_stage, vertex_stage = color_stages(pixel, vertex, *instanced, vertex_flags, flags, blended=blended)
    else:
        pixel_stage, vertex_stage = ps_header + pixel, vs_header + vertex
    header = b"MSW\x03\x01" + struct.pack("<QQHHHBBII", ps, vs, pixel_count, 0, 3, 0, 0, 37, 37 + len(pixel_stage))
    path = folder / f"0x{guid:016X}.msw"
    path.write_bytes(header + pixel_stage + vertex_stage)
    return path


def color_state(source, layout=SEVEN_MAP_SKIN):
    return {
        **dict.fromkeys((*SOURCE_PASS_LINKS, "$colpassMaterial"), "0x0"),
        "shaderType": "sknp",
        "width": 0,
        "height": 0,
        "depth": 0,
        "glueFlags": source["glueFlags"],
        "glueFlags2": source["glueFlags2"],
        "blendStates": ["0xF0000000"] * 8,
        "blendStateMask": source["blendStateMask"],
        "depthStencilFlags": source["depthStencilFlags"],
        "rasterizerFlags": source["rasterizerFlags"],
        "uberBufferFlags": source["uberBufferFlags"],
        "features": "0x1F5A92BD",
        "samplers": "0x1D0300",
        "surfaceProp": source.get("surfaceProp", "default"),
        "surfaceProp2": source.get("surfaceProp2", ""),
        "$textureTypes": layout.roles,
        "$textures": layout.roles,
    }


def depth_state(glue, raster, contract):
    return {
        **dict.fromkeys((*SOURCE_PASS_LINKS, "$colpassMaterial"), "0x0"),
        "shaderType": "sknp",
        "width": 0,
        "height": 0,
        "depth": 0,
        "glueFlags": glue,
        "glueFlags2": "0x100000",
        "blendStates": ["0xF0000000" if contract == SKIN_VSM_CONTRACT else "0x0"] * 8,
        "blendStateMask": "0x4",
        "depthStencilFlags": "0x17",
        "rasterizerFlags": raster,
        "uberBufferFlags": "0x0",
        "features": "0x599E71A8",
        "samplers": "0x300",
        "surfaceProp": "default",
        "surfaceProp2": "",
        "$textureTypes": {},
        "$textures": {},
    }


def import_reflected_skin(data, source_json, root, destination, package_name, material_name):
    """Build opaque skin shading from pixel bindings and consumed constants."""
    from import_compatible_wld import source_shader, source_fields, translate_constants, EMISSIVE_RIM, ROLES
    from shader_abi import inspect_shader_abi

    shader = source_shader(root, data)
    abi = inspect_shader_abi(shader)
    slots = data['$textures']
    mapping = {k: TARGET_SLOTS[k] for k in slots if k in TARGET_SLOTS}
    if not ROLES.keys() <= mapping.keys() or mapping.keys() != slots.keys():
        raise ValueError('Skin shader uses texture bindings without a target slot')
    source_roles = ROLES | {'4': 'emissiveTexture', '11': 'aoTexture', '12': 'cavityTexture'}
    fields = source_fields(abi, {k: source_roles[k] for k in slots})
    masks = {
        next((i['used_mask'] for i in v['abi']['inputs'] if i['semantic'] == 'TEXCOORD' and i['index'] == 3), 0)
        for stage in abi['stages']
        if stage['stage'] == 'pixel'
        for v in stage['variants']
        if v['kind'] == 'standard'
    }
    if len(masks) != 1 or not fields:
        raise ValueError('Skin shader lacks consistent pixel inputs or material fields')
    mask = masks.pop()
    if mask and mask != 7:
        raise ValueError('Skin shader requires a different vertex modulation mapping')
    flags = b'#define RESOURCE_COMPATIBLE_MODEL 1\n' + source_lighting_flags(shader)
    if mask:
        flags += b'#define RESOURCE_VERTEX_COLOR_TINT 1\n'
    if '4' in slots:
        flags += b'#define RESOURCE_COLOR_EMISSIVE 1\n'
        if EMISSIVE_RIM.keys() <= fields.keys():
            flags += b'#define RESOURCE_EMISSIVE_RIM 1\n'
    if '11' in slots:
        flags += AO_ONLY_FLAGS
    if '12' in slots:
        flags += b'#define RESOURCE_COLOR_CAVITY 1\n'
    layout = SkinLayout(
        int(str(data['shaderSet']), 0),
        shader.name,
        frozenset(),
        mapping,
        {v: COLOR_ROLES[v] for v in mapping.values()},
        max(map(int, mapping.values())) + 1,
        flags,
        'Opaque skin from shader bindings',
        bool(mask),
    )
    textures = {
        mapping[k]: texture_for_slot(root, ref, k, extended=True, allow_bc1_normal=True, allow_bc7_spec=True)
        for k, ref in slots.items()
    }
    with TemporaryDirectory() as folder:
        wrapper = skin_color_wrapper(Path(folder), layout)
        constants, _, _ = translate_constants(
            source_json.with_suffix('.uber').read_bytes(),
            fields,
            inspect_shader_abi(wrapper),
            {'emissivetint': 'emissivetint'} | EMISSIVE_RIM,
        )
        state = color_state(data, layout)
        state['samplers'] = data['samplers']
        return save_skin_graph(
            destination, package_name, material_name, state, constants, textures, shader, lambda _: wrapper
        )


def import_opaque_skn(data, source_json, root, destination, package_name, material_name):
    if not PACKAGE_NAME.fullmatch(package_name) or not ASSET_NAME.fullmatch(material_name):
        raise ValueError("Use valid lowercase package and material asset names.")
    layout = choose_skin_layout(data)
    if layout is None:
        raise ValueError("The TF|2 material does not match a verified opaque SKN layout.")
    destination = destination.resolve()
    if destination.exists():
        raise FileExistsError(f"Choose a new project folder: {destination}")
    source_shader, _ = material_shader(root, data, layout.shader)
    constants = skin_constants(source_json.with_suffix(".uber").read_bytes(), layout)
    # All admitted opaque SKN contracts sample specular as an sRGB float4.
    # BC7_UNORM_SRGB is another native encoding of that same sampling contract,
    # already supported by the target texture writer; preserve its source bytes.
    bc7_spec = True
    textures = {
        layout.slots[slot]: texture_for_slot(
            root, route, "4" if slot == "17" else slot, extended=True, allow_bc1_normal=True, allow_bc7_spec=bc7_spec
        )
        for slot, route in data["$textures"].items()
    }
    state = color_state(data, layout)
    # S3 decodes the same sampler selector at the material sampler binding.
    state["samplers"] = data["samplers"]
    return save_skin_graph(
        destination,
        package_name,
        material_name,
        state,
        constants,
        textures,
        source_shader,
        lambda folder: skin_color_wrapper(folder, layout, lighting_flags=source_lighting_flags(source_shader)),
    )


def link_passes(assets, build, material_name, main, constants, scratch, depth_builder, depth_material=depth_state):
    """Add the depth and color prepass materials of an opaque material to the project and link them in main.

    The opaque draws of the engine follow these links for every mesh.
    """
    depth_wrappers = {}
    for field, suffix, glue, raster, contract in DEPTH_PASSES:
        if field == "$depthPrepassMaterial" and main["rasterizerFlags"] == "0x2":
            glue, raster = "0x10200080", "0x2"
        if contract not in depth_wrappers:
            depth_wrappers[contract] = depth_builder(scratch / suffix, contract)
        main[field] = add_pass_material(
            assets,
            build,
            f"{material_name}_depth_{suffix}",
            depth_material(glue, raster, contract),
            bytes(544),
            depth_wrappers[contract],
            {},
        )
    if main["depthStencilFlags"] in ("0x17", "0x7"):
        companion = f"material/{material_name}_colpass_{main['shaderType']}.rpak"
        companion_path = (assets / companion).with_suffix(".json")
        write_json(companion_path, main | {"name": f"{material_name}_colpass", "depthStencilFlags": "0x5"})
        companion_path.with_suffix(".uber").write_bytes(constants)
        main["$colpassMaterial"] = companion
        build["files"].append({"_type": "matl", "_path": companion})


def save_skin_graph(
    destination,
    package_name,
    material_name,
    main_state,
    constants,
    textures,
    source_shader,
    build_color_wrapper,
    *,
    depth_builder=None,
    depth_material=depth_state,
):
    destination = destination.resolve()
    destination.parent.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix=".skn-", dir=destination.parent) as temp:
        scratch = Path(temp)
        staged = scratch / "project"
        color_wrapper = build_color_wrapper(scratch)
        manifest = save_project(
            staged, package_name, material_name, main_state, constants, color_wrapper, textures, private=True
        )
        build = json.loads(manifest.read_bytes())
        main_route = build["files"].pop()["_path"]
        main_path = (staged / "assets" / main_route).with_suffix(".json")
        main = json.loads(main_path.read_bytes())
        def native_depth(folder, contract):
            convert_depth(
                source_shader,
                contract_digest(shader_contract(source_shader)),
                skinned=True,
                vsm=contract == SKIN_VSM_CONTRACT,
                output=folder,
            )
            return next(folder.rglob("*.msw"))

        link_passes(staged / "assets", build, material_name, main, constants, scratch, depth_builder or native_depth, depth_material)
        write_json(main_path, main)
        build["files"].append({"_type": "matl", "_path": main_route})
        build.update(assetsDir=str(destination / "assets"), outputDir=str(destination / "output"))
        write_json(manifest, build)
        publish_project(staged, destination)
    return destination / "build.json"
