"""Convert verified opaque SKN detail-mask materials to the S3 SKNP interface."""

from dataclasses import replace
import math
from pathlib import Path
import struct

import dds_header
from import_opaque_fix import AO_CAVITY, EMISSIVE, texture_for_slot
from import_opaque_skn import (
    AO_ONLY_ROLES,
    AO_ONLY_SLOTS,
    COLOR_ROLES,
    CONSTANT_FIELDS,
    TARGET_SLOTS,
    SkinLayout,
    color_state,
    matches_skin_layout,
    save_skin_graph,
    write_skin_color_wrapper,
)
from material_creator import ASSET_NAME, PACKAGE_NAME
from shader_contract import material_shader
from skn_detail_shader import compile_detail_pixel
from sknp_instancing import compile_variant
from source_lighting_features import source_lighting_flags
from windows_shader_compiler import compile_hlsl

HERE = Path(__file__).resolve().parent
SLOTS = {**TARGET_SLOTS, "14": "8", "16": "7"}
# Native S3 labels slot 7 opacityMultiplyTexture. In detail PS0, it weights the overlay.
ROLES = {**COLOR_ROLES, "7": "opacityMultiplyTexture", "8": "detailTexture"}
SOURCE_ROLES = {
    **{slot: COLOR_ROLES[target] for slot, target in TARGET_SLOTS.items()},
    "14": "detailTexture",
    "15": "detailNormalTexture",
    "16": "detailMaskTexture",
}
DETAIL_LAYOUT = SkinLayout(
    0x7BF4EC4B9632A03,
    "uberAoCavEmitDetovrDtmUV2000000010Samp222222222_skn.msw",
    frozenset(
        {
            "fcfe87d6e386cc729bcbeafc8a99098645d15b8758e709e31da568b8fcef40c1",
            "0744c97fc1c9622d4824890999493e7cd78eddd8dc74b47e97b42aa51cae3251",
        }
    ),
    SLOTS,
    ROLES,
    9,
    b"",
    "Opaque detail overlay with emissive",
)
DETAIL_WITHOUT_EMISSIVE = SkinLayout(
    0x98EA4745D8801A9B,
    "uberAoCavDetovrDtmUV200000010Samp22222222_skn.msw",
    frozenset(
        {
            "6cf1405c870ad80141e29381e415a2545d227fa14a9f9da49618d0eb3e022379",
            "38fc7551f36bfb215bfe167713412601d3736a109b2f2b1494d07ff473f6ec01",
        }
    ),
    {slot: target for slot, target in SLOTS.items() if slot != "4"},
    {slot: role for slot, role in ROLES.items() if slot != "4"},
    9,
    b"",
    "Opaque detail overlay without emissive",
)
DETAIL_WITH_ENTITY_EMISSIVE = SkinLayout(
    0x4CFB9F15FD2DE909,
    "uberAoCavEmitDetovrDtmEntcolmeUV2000000010Samp222222222_skn.msw",
    frozenset(
        {
            "c6f3cb8d76d7979310b07db691d0e9348ef737ab30d311656e3fd6ba87906da9",
            "942e81cca7743c5f49add016b467244fa4c6cafaeaa7a6358c0cc3bfa39f9b5a",
        }
    ),
    SLOTS,
    ROLES,
    9,
    b"",
    "Opaque detail overlay with entity-tinted emissive",
)
DETAIL_WITHOUT_CAVITY = SkinLayout(
    0x9F317C75E835DC6,
    "uberAoEmitDetovrDtmEntcolmeUV200000010Samp22222222_skn.msw",
    frozenset(
        {
            "9df54c8c7c30890c942d60b6b15cf553f1affcb9d65b704ac92adce5d7b246fd",
            "65390cf2762b71b39663b71afea5c4086e41ec229fc842a40f47613bd09c9734",
        }
    ),
    {slot: target for slot, target in SLOTS.items() if slot != "12"},
    {slot: role for slot, role in ROLES.items() if slot != "6"},
    9,
    b"",
    "Opaque detail overlay with AO and entity-tinted emissive",
)
DETAIL_AO_EMISSIVE = replace(
    DETAIL_WITHOUT_CAVITY,
    guid=0x510A2E67F1882BAD,
    shader="uberAoEmitDetovrDtmUV200000010Samp22222222_skn.msw",
    contracts=frozenset({"396ef0f3a71450d1a77c5a64fb85b1d67faf296094f8c3bfb9308ffcdd3d2879"}),
    label="Opaque detail overlay with AO and emissive",
)
DETAIL_AO_ONLY = replace(
    DETAIL_AO_EMISSIVE,
    guid=0xEEB1D5206B7C6629,
    shader="uberAoDetovrDtmUV20000010Samp2222222_skn.msw",
    contracts=frozenset({"3c407c38d836cd9f94550e320ce84d6059844f66766688cdd06d8b36142c0ab3"}),
    slots={slot: target for slot, target in DETAIL_AO_EMISSIVE.slots.items() if slot != "4"},
    roles={slot: role for slot, role in DETAIL_AO_EMISSIVE.roles.items() if slot != "4"},
    label="Opaque detail overlay with AO",
)
DETAIL_ENTITY_EMISSIVE_ONLY = replace(
    DETAIL_WITHOUT_CAVITY,
    guid=0x7484CAB89F6B2797,
    shader="uberEmitDetovrDtmEntcolmeUV20000010Samp2222222_skn.msw",
    contracts=frozenset({"76fd09d96c01379215fd5465390d89825cc7ad708b6e117c04227bb7d2ef94fa"}),
    slots={slot: target for slot, target in DETAIL_WITHOUT_CAVITY.slots.items() if slot != "11"},
    roles={slot: role for slot, role in DETAIL_WITHOUT_CAVITY.roles.items() if slot != "5"},
    label="Opaque detail overlay with entity emissive only",
)
DETAIL_VERTEX_AO = replace(
    DETAIL_WITHOUT_EMISSIVE,
    guid=0x1955FDE8661A7147,
    shader="uberVcolaoAoCavDetovrDtmUV200000010Samp22222222_skn.msw",
    contracts=frozenset({"dbef1d9445a5c058f9562a6e382e4f313d5d27a937da694f1a222cfe7dd94ac3"}),
    flags=b"#define RESOURCE_VERTEX_COLOR_AO 1\n",
    vertex_color=True,
    label="Opaque detail overlay with vertex AO, AO and cavity",
)
DETAIL_VERTEX_TINT = replace(
    DETAIL_WITHOUT_EMISSIVE,
    guid=0xE232DAB88252184,
    shader="uberVcoltAoCavDetovrDtmUV200000010Samp22222222_skn.msw",
    contracts=frozenset({"4f5f896be55c9cea95b0fb833231a550de68a2aaed5663e5e03fa1f283998484"}),
    flags=b"#define RESOURCE_VERTEX_COLOR_TINT 1\n",
    vertex_color=True,
    label="Opaque detail overlay with vertex tint, AO and cavity",
)
DETAIL_NORMAL_MASKED = SkinLayout(
    0xA8A88CE5DB655554,
    "uberAoCavDtnDtmUV200000010Samp22222222_skn.msw",
    frozenset({"774026de8221f250d0d670e669c6e4612216db61339c67a7e25ebbde0cac7aa3"}),
    AO_CAVITY.slots | {"15": "9", "16": "7"},
    AO_CAVITY.roles | {"9": "detailNormalTexture", "7": "opacityMultiplyTexture"},
    10,
    b"",
    "Detail normal with AO, cavity and mask",
)
DETAIL_NORMAL_EMISSIVE = SkinLayout(
    0xD42D9355296A4AA8,
    "uberEmitDtnUV2000001Samp222222_skn.msw",
    frozenset({"7d49ae0effaf9fa5db5865d7c7065f9734fb4d0fe1e30ed7c4c5d3dc3c7ce132"}),
    EMISSIVE.slots | {"15": "9"},
    EMISSIVE.roles | {"9": "detailNormalTexture"},
    10,
    b"",
    "Detail normal with emissive",
)
DETAIL_NORMAL_COLOR = SkinLayout(
    0x910E15C5D8CFA875,
    "uberAoDetDtnUV20000011Samp2222222_skn.msw",
    frozenset({"f878d8543d3ea615d1560a181e7e507f7086f01d0aa4c4b5fa4a424509fd0579"}),
    AO_ONLY_SLOTS | {"14": "8", "15": "9"},
    AO_ONLY_ROLES | {"8": "detailTexture", "9": "detailNormalTexture"},
    10,
    b"",
    "Detail normal and multiplicative color with AO",
)
DETAIL_LAYOUTS = {
    layout.guid: layout
    for layout in (
        DETAIL_LAYOUT,
        DETAIL_WITHOUT_EMISSIVE,
        DETAIL_WITH_ENTITY_EMISSIVE,
        DETAIL_WITHOUT_CAVITY,
        DETAIL_AO_EMISSIVE,
        DETAIL_AO_ONLY,
        DETAIL_ENTITY_EMISSIVE_ONLY,
        DETAIL_VERTEX_AO,
        DETAIL_VERTEX_TINT,
        DETAIL_NORMAL_MASKED,
        DETAIL_NORMAL_EMISSIVE,
        DETAIL_NORMAL_COLOR,
    )
}
# Deviations in the second and third contracts are the unused source words at 128 and 196.
CONSTANT_CONTRACTS = {
    "21ceba91c02aaebe28687868f589c418fd975dabd5a270634efd543b24e00804",
    "89d1e14183b9cfad9e1bc657d53e4cff938b5540a106e90f171cad5728dae81f",
    "02ccada786fa8970c676c23af7b5f84f50610360b9ff94205b21695584f1b7b0",
    "87018856109f1cfac803e25a5b2079f1240890d2a2a85ba270c650a213a7c442",
}
DETAIL_CONSTANT_FIELDS = ((0, 0, 24), *CONSTANT_FIELDS)


def choose_detail_skn_layout(data):
    from shader_contract import identified_layout

    matches = [result for layout in DETAIL_LAYOUTS.values() if (result := _match_layout(data, layout)) is not None]
    return identified_layout(data, matches)


def _match_layout(data, layout):
    try:
        guid = int(str(data.get("shaderSet", "")), 16)
    except ValueError:
        return None
    opaque_glue = {"0x56040020": "0x56000020", "0x560400a0": "0x560000a0"}.get(data.get("glueFlags"))
    if "9" in layout.roles and data.get("glueFlags") == "0x56000020":
        opaque_glue = data["glueFlags"]
    if opaque_glue is None:
        return None
    expected_roles = {slot: SOURCE_ROLES[slot] for slot in layout.slots}
    if data.get("$textureTypes") != expected_roles:
        return None
    # Reuse the opaque render-state and pass checks against the target role alias.
    baseline = data | {
        "glueFlags": opaque_glue,
        "shaderSet": f"0x{guid:016x}",
        "$textureTypes": {slot: layout.roles[target] for slot, target in layout.slots.items()},
    }
    return layout if matches_skin_layout(baseline, layout) else None


def detail_constants(source):
    if len(source) != 224:
        raise ValueError("Expected the original 224-byte SKN detail Uber.")
    target = bytearray(512)
    for old, new, length in DETAIL_CONSTANT_FIELDS:
        target[new : new + length] = source[old : old + length]
    finite = (
        *struct.unpack_from("<6f", source, 0),
        *struct.unpack_from("<3f", source, 96),
        *struct.unpack_from("<4f", source, 160),
    )
    (responsive,) = struct.unpack_from("<I", source, 188)
    if not all(map(math.isfinite, finite)) or responsive >= 1 << 15:
        raise ValueError("Unexpected SKN detail fields.")
    return bytes(target)


def detail_texture(root, route, slot, *, allow_bc7_spec=False):
    if slot == "15":
        return texture_for_slot(root, route, "1", allow_bc1_normal=True)
    if slot not in ("11", "12", "14", "16"):
        return texture_for_slot(root, route, slot, extended=True, allow_bc1_normal=True, allow_bc7_spec=allow_bc7_spec)
    if not isinstance(route, str):
        raise ValueError(f"Invalid texture reference in slot {slot}.")
    path = (root / Path(route.replace("\\", "/"))).with_suffix(".dds").resolve()
    if not path.is_relative_to(root):
        raise ValueError(f"Texture in slot {slot} escapes the TF|2 export folder.")
    info = dds_header.read(path)
    formats = {"14": {71}, "16": {80, 61}}.get(slot, {80})
    if info.single_2d and info.format in formats:
        return path
    if slot in ("11", "12"):
        return texture_for_slot(root, route, slot, extended=True)
    raise ValueError(f"DDS slot {slot} does not match the verified SKN detail layout.")


def import_detail_skn(data, source_json, root, destination, package_name, material_name):
    if not PACKAGE_NAME.fullmatch(package_name) or not ASSET_NAME.fullmatch(material_name):
        raise ValueError("Use valid lowercase package and material asset names.")
    layout = choose_detail_skn_layout(data)
    if layout is None:
        raise ValueError("The source material does not match a verified SKN detail layout.")
    destination = destination.resolve()
    if destination.exists():
        raise FileExistsError(f"Choose a new project folder: {destination}")
    source_shader, _ = material_shader(root, data, layout.shader)
    constants = detail_constants(source_json.with_suffix(".uber").read_bytes())
    # Specular is sampled as an sRGB float4 in each admitted detail contract;
    # BC7 sRGB is valid independently of whether the mesh has vertex colors.
    textures = {
        layout.slots[slot]: detail_texture(root, route, slot, allow_bc7_spec=True)
        for slot, route in data["$textures"].items()
    }
    state = color_state(data, layout)

    def wrapper(folder):
        pixel_options = dict(
            emissive="4" in layout.roles,
            cavity="6" in layout.roles,
            ao="5" in layout.roles,
            entity_emissive=layout in (DETAIL_WITH_ENTITY_EMISSIVE, DETAIL_WITHOUT_CAVITY, DETAIL_ENTITY_EMISSIVE_ONLY),
            vertex_flags=layout.flags + source_lighting_flags(source_shader),
            normal="9" in layout.roles,
            masked="7" in layout.roles,
            color_mode=("multiply" if layout == DETAIL_NORMAL_COLOR else "overlay") if "8" in layout.roles else "none",
        )
        vertex_flags = b"#define RESOURCE_SKIN_VERTEX_COLOR 1\n" if layout.vertex_color else b""
        vertex_path = HERE / "skinned-color-validation/skinned-color-vs.hlsl"
        pixel = compile_detail_pixel(**pixel_options)
        vertex = compile_hlsl(vertex_path, "vs_5_0", preamble=vertex_flags)
        instanced = (
            compile_detail_pixel(**pixel_options, instanced=True),
            compile_variant(vertex_path, "vs_5_0", preamble=vertex_flags),
        )
        return write_skin_color_wrapper(
            folder, pixel, vertex, layout.pixel_count, vertex_color=layout.vertex_color, instanced=instanced
        )

    return save_skin_graph(destination, package_name, material_name, state, constants, textures, source_shader, wrapper)
