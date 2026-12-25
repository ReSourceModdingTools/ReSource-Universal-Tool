"""Convert verified translucent SKN materials to SKNP."""

from dataclasses import dataclass, replace
from functools import lru_cache
from itertools import product
import math
from pathlib import Path
import struct
from tempfile import TemporaryDirectory

from import_opaque_fix import texture_for_slot
from import_opaque_skn import write_skin_color_wrapper
from import_wld_decal import FLOAT_FIELDS
from material_creator import OPAQUE_PASS_FIELDS, OPAQUE_TEXTURE_ROLES, save_project
from shader_contract import material_shader
from skn_translucent_shader import compile_translucent_pixel
from windows_shader_compiler import compile_hlsl
from resource_model.identity import asset_guid
from sknp_instancing import compile_variant

HERE = Path(__file__).resolve().parent
SHARED_STATE = {
    "glueFlags2": "0x100000",
    "blendStateMask": "0x5",
    "depthStencilFlags": "0x7",
    "uberBufferFlags": "0x0",
    "samplers": "0x1D0300",
}
SOURCE_BLEND = ["0xF0138286", "0xF0138286", "0xF0008286", "0x138286"] + ["0x0"] * 4
TARGET_BLEND = ["0xF0138286", "0xF0138286", "0xF0008286", "0x0", "0xF0138286", "0x0", "0x80500002", "0x0"]
SOURCE_ADDITIVE_BLEND = ["0xF0138086", "0x138286", "0xF0008286", "0x138086"] + ["0x0"] * 4
TARGET_ADDITIVE_BLEND = ["0xF0138086", "0x138286", "0xF0008286", "0x0", "0xF0138086", "0x0", "0x0", "0x0"]
ZERO_LINKS = dict.fromkeys((*OPAQUE_PASS_FIELDS, "$textureAnimation"), "0x0")
MASKED_ROLES = {**OPAQUE_TEXTURE_ROLES, "13": "opacityMultiplyTexture"}
MASKED_SLOTS = {slot: slot for slot in OPAQUE_TEXTURE_ROLES} | {"13": "7"}


@dataclass(frozen=True)
class TranslucentLayout:
    guid: int
    wrapper: str
    contracts: frozenset[str]
    opacity_map: bool
    source_roles: dict[str, str]
    slots: dict[str, str]
    states: frozenset[tuple[str, str]]
    pixel_count: int
    additive: bool = False
    vertex_alpha: bool = False
    alpha_discard: bool = False
    premultiplied: bool = False
    vertex_tint: bool = False
    entity_fade: bool = False
    feedback: bool = True
    # The source slots that are read with the material's uv1 transform.
    uv1_slots: frozenset[str] = frozenset()


MASKED = TranslucentLayout(
    0x6CBEA6FE48218FAA,
    "uberOpamTransSamp22222_skn.msw",
    frozenset(
        {
            "ef6cc1ad62fdbcd7bdbf9365289b5a41366d9af37dccc4424f7233337fdba483",
            "3de9cb6f11a6f1f1a2e16645f0d19a25be4c326c8d5299de5c1d7cfcb0661d29",
        }
    ),
    True,
    MASKED_ROLES,
    MASKED_SLOTS,
    frozenset(
        {
            ("0x56000023", "0x16"),
            ("0x56000022", "0x6"),
            ("0x560000a2", "0x2"),
            ("0x56000023", "0x6"),
            ("0x56000122", "0x6"),
            ("0x560001a2", "0x2"),
        }
    ),
    8,
)
UNMASKED = TranslucentLayout(
    0x19E02A31E52F8354,
    "uberTransSamp2222_skn.msw",
    frozenset(
        {
            "4eb51cb3add3e9cd567c11ef216676719d5b36309180ed5a794fcfed3e428ba5",
            "2d3e44087354c8bfc6808c21266c57ea885f30058fe08f7de4a4967c45cc8c8a",
        }
    ),
    False,
    OPAQUE_TEXTURE_ROLES,
    {slot: slot for slot in OPAQUE_TEXTURE_ROLES},
    frozenset({("0x56000022", "0x6"), ("0x560000a2", "0x2"), ("0x56000023", "0x16"), ("0x56000023", "0x6")}),
    4,
)

EXTENDED_ROLES = {"4": "emissiveTexture", "11": "aoTexture", "12": "cavityTexture"}
EXTENDED_SLOTS = {"4": "4", "11": "5", "12": "6"}


def extended_layout(base, guid, wrapper, contract, *source_slots, states=None, **options):
    roles = {slot: EXTENDED_ROLES[slot] for slot in source_slots}
    slots = {slot: EXTENDED_SLOTS[slot] for slot in source_slots}
    return TranslucentLayout(
        guid,
        wrapper,
        frozenset({contract}),
        base.opacity_map,
        base.source_roles | roles,
        base.slots | slots,
        base.states if states is None else frozenset(states),
        max(base.pixel_count, max(int(slot) for slot in slots.values()) + 1),
        **options,
    )


EPG = extended_layout(
    MASKED,
    0xD59FAA2B908CA309,
    "uberAoCavOpamTransSamp2222222_skn.msw",
    "f73953f9ce707dfeb5ed75873453912636075de5f327d695b88f0aeafbab9b8d",
    "11",
    "12",
    feedback=False,
    states={("0x56000122", "0x6")},
)
AO = extended_layout(
    MASKED,
    0xFFC2B070735A25A2,
    "uberAoOpamTransSamp222222_skn.msw",
    "982a4eac6ac3f4759dc6d95040bd0a5b2bd1071c1de8d42cd134d2b43a993640",
    "11",
    states={("0x56000122", "0x6")},
)
EMISSIVE = extended_layout(
    MASKED,
    0x37C608F1B4C65C60,
    "uberEmitOpamTransSamp222222_skn.msw",
    "a8d9702b5e2ddda249c6b5f13cd9bedf62c5f7cdbda9dcbdc998dea22a2b36b6",
    "4",
    states={("0x56000022", "0x6"), ("0x560000a2", "0x2")},
)
UNMASKED_EMISSIVE = extended_layout(
    UNMASKED,
    0xC36188D744D9BF8C,
    "uberEmitTransSamp22222_skn.msw",
    "95f28f47caff60515fbf288ea017b3750279eaee322e10bc28b6848cd1cc9845",
    "4",
    states={("0x56000022", "0x6")},
)
AO_CAVITY_EMISSIVE = extended_layout(
    MASKED,
    0x3F3342B43B70D702,
    "uberAoCavEmitOpamTransSamp22222222_skn.msw",
    "73d7ed3f68ee5f4d2ecc2c33f65c0a7feb7faaf51276cd8b8f612bce07b7da18",
    "4",
    "11",
    "12",
    states={("0x56000022", "0x6")},
)
MASKED_ADDITIVE = TranslucentLayout(
    0x3AE083E41DA4EAF,
    "uberOpamAddSamp22222_skn.msw",
    frozenset({"607f651c7b444f1daa74846fdd33d2f966fe3f96f2cc03995f25617afca0c326"}),
    True,
    MASKED_ROLES,
    MASKED_SLOTS,
    frozenset({("0x560000a6", "0x2"), ("0x56000026", "0x6")}),
    8,
    additive=True,
)
UNMASKED_ADDITIVE = TranslucentLayout(
    0xB944AC5EFB6BF895,
    "uberAddSamp2222_skn.msw",
    frozenset({"c60efb65db98172d7bf8986fe9fe2cfd99e70648ce3c4777c4b7cf92157d9092"}),
    False,
    UNMASKED.source_roles,
    UNMASKED.slots,
    frozenset({("0x56000026", "0x6")}),
    4,
    additive=True,
)
DECAL = TranslucentLayout(
    0xA95A62E024A16C66,
    "uberVcolaOpamDecalTransSamp22222_skn.msw",
    frozenset({"57f571f7cdff0eeaf8f9fd0f3778ff85d3d9e673561cc7b94d462f37dc216f73"}),
    True,
    MASKED_ROLES,
    MASKED_SLOTS,
    frozenset({("0x56000023", "0x16")}),
    8,
    vertex_alpha=True,
)
AO_DECAL = TranslucentLayout(
    0xE4188677FC2AB43F,
    "uberVcolaAoOpamDecalTransSamp222222_skn.msw",
    frozenset({"39c28c4092c6ef0c03f79c7a721c1bc372b3b994bf65cb0d964f72b16b27d2df"}),
    True,
    MASKED_ROLES | {"11": "aoTexture"},
    MASKED_SLOTS | {"11": "5"},
    DECAL.states,
    8,
    vertex_alpha=True,
)
ARCHER = extended_layout(
    MASKED,
    0x9328D64BA910823A,
    "uberAoCavOpamTransTsaadatSamp2222222_skn.msw",
    "3dc12eb011281e6f5399f7ac2bb5cebca0e1c72b47066924b35e748a3cd23844",
    "11",
    "12",
    states={("0x56000022", "0x6")},
    alpha_discard=True,
)
PHANTOM = extended_layout(
    MASKED,
    0x1ABA998115695F82,
    "uberAoCavEmitOpamTransEPMATSamp22222222_skn.msw",
    "b6b23f72878d5f8470fcd6e716254a4afe7ce556e0d311e2921ead00b8d2f04e",
    "4",
    "11",
    "12",
    states={("0x56000022", "0x6")},
    premultiplied=True,
)
BOLT = extended_layout(
    MASKED,
    0x6A2A88DE659657C6,
    "uberVcoltAoOpamTransSamp222222_skn.msw",
    "e8f290a06f7ca67ecb3fa7d20c48efcdae507cc4af2777b8f718fb1a709624c4",
    "11",
    states={("0x56000023", "0x16")},
    vertex_tint=True,
)
ION = extended_layout(
    MASKED,
    0xD3F7E7CDD8D10D8C,
    "uberCavOpamTransSamp222222_skn.msw",
    "aa09f55aaa4505c05b085678f247729f329a280fcd31845be199276cd94ab2bf",
    "12",
    states={("0x56000023", "0x16")},
)
PREDATOR = extended_layout(
    UNMASKED,
    0x4DA03395AF05A7BB,
    "uberVcolaoVcolaAoEntcolmdAefTransSamp22222_skn.msw",
    "ff41c19cf92e95e99edd12c38a2bc18ac26cbee3f2e2508202144aa3f2e9a2f0",
    "11",
    states={("0x56000022", "0x6")},
    vertex_alpha=True,
    entity_fade=True,
)
CHARGE_ICON = extended_layout(
    UNMASKED,
    0xA6A4B9D67DAB5959,
    "uberVcoltVcolaEmitAddSamp22222_skn.msw",
    "d82c588e7abb0f1cbc9ac8fc15e58a1d7eb3fe10231249fac3ed6f534c110df5",
    "4",
    states={("0x56000026", "0x6")},
    additive=True,
    vertex_tint=True,
    vertex_alpha=True,
)
LAYOUTS = (
    DECAL,
    AO_DECAL,
    MASKED_ADDITIVE,
    UNMASKED_ADDITIVE,
    MASKED,
    UNMASKED,
    EPG,
    AO,
    EMISSIVE,
    UNMASKED_EMISSIVE,
    AO_CAVITY_EMISSIVE,
    ARCHER,
    PHANTOM,
    BOLT,
    ION,
    PREDATOR,
    CHARGE_ICON,
)


def translucent_profile(data):
    from shader_contract import guid_value, identified_layout

    matches = [result for layout in LAYOUTS if (result := _match_layout(data, layout)) is not None]
    source = guid_value(data.get('shaderSet'))
    if source is not None and all(layout.guid != source for layout, *_ in matches):
        for layout, *state in matches:
            if (variant := uv_variant(layout, source)) is not None:
                return variant, *state
    return identified_layout(data, matches)


def uv_variant(layout, guid):
    """The layout of a shader that differs from a known one only in the UV set of its textures."""
    slots = tuple(sorted(layout.source_roles, key=int))
    found = _uv_sets(layout.wrapper.removesuffix('.msw'), len(slots), guid)
    if found is None:
        return None
    name, sets = found
    uv1 = frozenset(slot for slot, uv in zip(slots, sets) if uv == '1')
    return replace(layout, guid=guid, wrapper=name + '.msw', contracts=frozenset(), uv1_slots=uv1)


@lru_cache(maxsize=None)
def _uv_sets(wrapper, count, guid):
    """The name and UV sets that a shaderSet GUID stands for, or None.

    The GUID is the hash of the shader's name, and the name holds the number of UV sets
    and then the set of each texture in slot order (UV210010 is 2 sets, with the 1st and
    4th texture on uv1). An equal hash therefore proves the UV set of every texture.
    """
    head, samplers, tail = wrapper.rpartition('Samp')
    for sets in product('01', repeat=count):
        name = f'{head}UV2{"".join(sets)}{samplers}{tail}'
        if '1' in sets and asset_guid(f'shaderset/{name}.rpak') == guid:
            return name, sets
    return None


def _match_layout(data, layout):
    try:
        source_guid = int(str(data.get("shaderSet", "")), 16)
    except ValueError:
        return None
    if layout is None or data.get("shaderType") != "skn":
        return None
    textures = data.get("$textures")
    menu_plate = (
        layout is MASKED
        and data.get("samplers") == "0x50300"
        and data.get("glueFlags") == "0x56000023"
        and data.get("rasterizerFlags") == "0x16"
    )
    source_state = SHARED_STATE | {"samplers": "0x50300"} if menu_plate else SHARED_STATE
    if layout.alpha_discard:
        source_state = source_state | {"depthStencilFlags": "0x17"}
    if layout in (PREDATOR, CHARGE_ICON):
        source_state = source_state | {"glueFlags2": "0x0"}
    features = "0xFBA63181" if menu_plate else "0x40D33E8F"
    if not (
        data.get("$textureTypes") == layout.source_roles
        and isinstance(textures, dict)
        and textures.keys() == layout.source_roles.keys()
        and data.get("blendStates") == (SOURCE_ADDITIVE_BLEND if layout.additive else SOURCE_BLEND)
        and data.get("features") == features
        and all(data.get(key) == value for key, value in source_state.items())
        and all(data.get(key) == value for key, value in ZERO_LINKS.items())
    ):
        return None
    state = (data.get("glueFlags"), data.get("rasterizerFlags"))
    if not all(isinstance(value, str) for value in state):
        return None
    exact_optic = None
    if layout.additive or layout in (EPG, ARCHER, PHANTOM):
        return (layout, *state, "0x0", 512) if state in layout.states else None
    if layout.opacity_map and state[1] == '0x6' and int(state[0], 0) & 0x100:
        writes_alpha = bool(int(data['blendStates'][3], 0) >> 28)
        exact_optic = (*state, '0xF0000000' if writes_alpha else '0x0', 544 if writes_alpha else 512)
    if exact_optic is not None:
        return (layout, *exact_optic) if state == exact_optic[:2] else None
    if state in layout.states:
        return layout, *state, "0xF0000000", 544
    return None


def recognizes_translucent_skn(data):
    return translucent_profile(data) is not None


def translucent_constants(source, target_size, layout=None):
    if len(source) != 224:
        raise ValueError("Expected the original 224-byte translucent SKN Uber.")
    result = bytearray(target_size)
    fields = FLOAT_FIELDS + ((160, 372, 3),) if layout is not None and "4" in layout.slots else FLOAT_FIELDS
    if layout is not None and layout.alpha_discard:
        fields += ((176, 208, 1),)
    if layout is not None and layout.entity_fade:
        fields += ((116, 152, 3),)
    for old, new, count in fields:
        if not all(map(math.isfinite, struct.unpack_from(f"<{count}f", source, old))):
            raise ValueError("Translucent SKN constants must be finite.")
        size = count * 4
        result[new : new + size] = source[old : old + size]
    (responsive,) = struct.unpack_from("<I", source, 188)
    (glitch,) = struct.unpack_from("<I", source, 196)
    if responsive >= 1 << 15 or glitch not in (0, 0xFFFFFFFF):
        raise ValueError("Unexpected translucent SKN responsive or unused glitch values.")
    result[220:224] = source[188:192]
    if layout is not None and layout.uv1_slots:
        if not all(map(math.isfinite, struct.unpack_from('<6f', source))):
            raise ValueError('Translucent SKN UV transform must be finite.')
        result[:24] = source[:24]
    return bytes(result)


FLOAT_TRANSLUCENT_ROUTE = ("SKN", "RGDC", "Verified translucent color for float-position geometry")


def import_translucent_skn(
    data, source_json, root, destination, package_name, material_name, *, geometry_target="sknp"
):
    if geometry_target not in ("sknp", "rgdc"):
        raise ValueError("Translucent geometry target must be SKNP or RGDC.")
    profile = translucent_profile(data)
    if profile is None:
        raise ValueError("This material does not match a verified translucent SKN contract.")
    layout, glue_flags, rasterizer_flags, fourth_blend_state, target_size = profile
    source, _ = material_shader(root, data, layout.wrapper)
    constants = translucent_constants(source_json.with_suffix(".uber").read_bytes(), target_size, layout)
    textures = {
        layout.slots[slot]: texture_for_slot(
            root, route, slot, extended=True, allow_bc1_normal=True, allow_r8g8_normal=True
        )
        for slot, route in data["$textures"].items()
    }
    return emit_translucent(
        data, destination, package_name, material_name, geometry_target, profile, constants, textures
    )


def emit_translucent(
    data,
    destination,
    package_name,
    material_name,
    geometry_target,
    profile,
    constants,
    textures,
    *,
    lighting_flags=b'',
    normal_tangent_profile='packed',
):
    layout, glue_flags, rasterizer_flags, fourth_blend_state, _ = profile
    roles = {target: layout.source_roles[slot] for slot, target in layout.slots.items()}
    material = {
        **SHARED_STATE,
        **ZERO_LINKS,
        "shaderType": geometry_target,
        "width": 0,
        "height": 0,
        "depth": 0,
        "glueFlags": glue_flags,
        "rasterizerFlags": rasterizer_flags,
        "samplers": data["samplers"],
        "glueFlags2": data["glueFlags2"],
        "depthStencilFlags": data["depthStencilFlags"],
        "blendStates": (
            TARGET_ADDITIVE_BLEND if layout.additive else [*TARGET_BLEND[:3], fourth_blend_state, *TARGET_BLEND[4:]]
        ),
        "features": "0x1F5A92BD",
        "surfaceProp": data["surfaceProp"],
        "surfaceProp2": data.get("surfaceProp2", ""),
        "$textures": roles,
        "$textureTypes": roles,
    }
    with TemporaryDirectory() as temp:
        folder = Path(temp)
        pixel_options = dict(
            lighting_flags=lighting_flags,
            opacity_map=layout.opacity_map,
            ao="11" in layout.slots,
            cavity="12" in layout.slots,
            emissive="4" in layout.slots,
            feedback=layout.feedback,
            additive=layout.additive,
            vertex_alpha=layout.vertex_alpha,
            alpha_discard=layout.alpha_discard,
            premultiplied=layout.premultiplied,
            vertex_tint=layout.vertex_tint,
            entity_fade=layout.entity_fade,
            uv1_maps=[layout.source_roles[slot] for slot in layout.uv1_slots],
        )
        pixel = compile_translucent_pixel(**pixel_options)
        vertex_color = layout.vertex_alpha or layout.vertex_tint
        if geometry_target == "rgdc":
            from import_float_rgdc import compile_float_vertex, float_wrapper

            vertex = compile_float_vertex(
                folder, vertex_color=vertex_color, normal_tangent_profile=normal_tangent_profile
            )
            wrapper = float_wrapper(
                folder,
                pixel,
                vertex,
                layout.pixel_count,
                instanced_pixel=compile_translucent_pixel(instanced=True, **pixel_options),
                instanced_vertex=compile_float_vertex(
                    folder, vertex_color=vertex_color, normal_tangent_profile=normal_tangent_profile, instanced=True
                ),
                blended=True,
                vertex_flags=(0x02000901 if normal_tangent_profile == "float32" else 0x02000201)
                | (0x10 if vertex_color else 0),
                pixel_flags=0x0004034002000D01 if vertex_color else 0x0004030002000D01,
            )
            return save_project(destination, package_name, material_name, material, constants, wrapper, textures)
        flags = b"#define RESOURCE_SKIN_VERTEX_COLOR 1\n" if vertex_color else b""
        vertex_path = HERE / "skinned-color-validation/skinned-color-vs.hlsl"
        vertex = compile_hlsl(vertex_path, "vs_5_0", preamble=flags)
        instanced = (
            compile_translucent_pixel(instanced=True, **pixel_options),
            compile_variant(vertex_path, "vs_5_0", preamble=flags),
        )
        wrapper = write_skin_color_wrapper(
            folder, pixel, vertex, layout.pixel_count, vertex_color=vertex_color, instanced=instanced, blended=True
        )
        return save_project(destination, package_name, material_name, material, constants, wrapper, textures)
