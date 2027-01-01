"""Standalone opaque FIX-to-RGDP rules for the verified material layouts."""

from dataclasses import dataclass
from hashlib import sha256
import json
import math
from pathlib import Path
import re
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[5] / 'foundation/scripts'))
import rut_job_log  # noqa: E402

import dds_header
from convert_shader import DEPTH_CONTRACT, VSM_CONTRACT, convert_depth
from material_creator import ASSET_NAME, MATERIAL_STATE_FIELDS, OPAQUE_TEXTURE_ROLES, PACKAGE_NAME, add_pass_material, save_project, publish_project
from rut_scratch import TemporaryDirectory
# analyze, pass_features and shader_contract are re-exported for importers of this module.
from shader_contract import material_shader, analyze, pass_features, shader_contract  # noqa: F401
from source_lighting_features import source_lighting_flags
from shader_identity import shader_identity
from windows_shader_compiler import compile_hlsl
from sknp_instancing import color_stages, compile_variant

HERE = Path(__file__).resolve().parent
SOURCE_GUID = "0xe65a5f64bb90a55"
COLOR_CONTRACT = "11a9c8a698440449cfd461db91191e0dbe8385a570d0d06b0a2008b7065946b8"
MATERIAL_LAYOUT = "fe7dac05240c23206f68c9d7ab91cc3951d6aad56ce84d3e776c3200b52b0011"
PASS_FIELDS = {
    "$depthShadowMaterial": "0x39C739E9928E555C",
    "$depthPrepassMaterial": "0x67D89B36EDCDDF6E",
    "$depthVSMMaterial": "0x43A9D8D429698B9F",
    "$depthShadowTightMaterial": "0x0",
    "$textureAnimation": "0x0",
}
PASS_LINK_FIELDS = (*PASS_FIELDS, "$colpassMaterial")
DEPTH_PASSES = (
    ("$depthShadowMaterial", "shadow", "0x10200080", "0x22", DEPTH_CONTRACT),
    ("$depthPrepassMaterial", "prepass", "0x10200000", "0x6", DEPTH_CONTRACT),
    ("$depthVSMMaterial", "vsm", "0x10200080", "0x2", VSM_CONTRACT),
)


@dataclass(frozen=True)
class FixLayout:
    guid: str
    shader: str
    contract: str
    slots: dict
    roles: dict
    fields: tuple
    buffer_size: int
    pixel_count: int
    preamble: bytes = b""
    constants_contract: str = MATERIAL_LAYOUT
    alternate_constants_contracts: tuple[str, ...] = ()
    vertex_color: bool = False
    inferred_roles: bool = False
    # Alternate full MSW contract with measured float3 NORMAL / float4 TANGENT
    # variants alongside packed inputs. Pixel roles and Uber offsets are shared.
    native_float_contract: str | None = None

    @property
    def contracts(self):
        return (self.contract, self.native_float_contract) if self.native_float_contract else (self.contract,)


DEFAULT_FIELDS = ((96, 356, 12), (172, 196, 4), (188, 220, 4))
EMISSIVE_FIELDS = (*DEFAULT_FIELDS, (160, 372, 12))
BASE_SLOTS = {slot: slot for slot in OPAQUE_TEXTURE_ROLES}
AO_SLOTS = {**BASE_SLOTS, "11": "5", "12": "6"}
AO_ROLES = {**OPAQUE_TEXTURE_ROLES, "5": "aoTexture", "6": "cavityTexture"}
EMISSIVE_ROLES = {**OPAQUE_TEXTURE_ROLES, "4": "emissiveTexture"}
AO_FLAGS = b"#define RESOURCE_COLOR_AO_CAVITY 1\n#define RESOURCE_TF_RGB_AO 1\n"
AO_ONLY_FLAGS = b"#define RESOURCE_COLOR_AO 1\n#define RESOURCE_TF_RGB_AO 1\n"
AO_ONLY_SLOTS = {**BASE_SLOTS, "11": "5"}
AO_ONLY_ROLES = {**OPAQUE_TEXTURE_ROLES, "5": "aoTexture"}
EMISSIVE_FLAG = b"#define RESOURCE_COLOR_EMISSIVE 1\n"
ENTITY_EMISSIVE_FLAG = b"#define RESOURCE_TF_ENTITY_EMISSIVE 1\n"
# Exact observed alternatives for shaders that do not read c8.x or c12.y.
ZERO_C8_X_UBER = "f58e7d1c6141b4f6271cef72b3fe66498951d72d431652553b560d6a06699986"
ZERO_C12_Y_UBER = "153cb49c2ff7f5077e7eb60df60268620bb98bb85d404eb71ea639c79d807817"
UNUSED_FIELD_UBERS = (ZERO_C8_X_UBER, ZERO_C12_Y_UBER)
FOUR_MAP = FixLayout(
    SOURCE_GUID,
    "uberSamp2222_fix.msw",
    COLOR_CONTRACT,
    BASE_SLOTS,
    OPAQUE_TEXTURE_ROLES,
    DEFAULT_FIELDS,
    512,
    4,
    native_float_contract="3f074f212476ce5b3ee0d5d51dbc328684492ba5aafb357d093317286ab7fc84",
)
SEVEN_MAP = FixLayout(
    "0x5259835d8c44a14d",
    "uberAoCavEmitSamp2222222_fix.msw",
    "421d8f281ae1c07ae2101e4968fb0fd5bd40ac9f9f7137d9ab86a4771dc2c484",
    {**AO_SLOTS, "4": "4"},
    AO_ROLES | EMISSIVE_ROLES,
    EMISSIVE_FIELDS,
    544,
    7,
    AO_FLAGS + EMISSIVE_FLAG,
    alternate_constants_contracts=UNUSED_FIELD_UBERS,
    native_float_contract="ec68bb9c4a14861b00d1ef4b20b0e39b60c4696ed2aeac1680d54755b8bb6f3b",
)
AO_CAVITY = FixLayout(
    "0x477a8f31b5963070",
    "uberAoCavSamp222222_fix.msw",
    "4561925b6f0882381652e042b54dd265a1cf9ee514046481aaf98f27405905cc",
    AO_SLOTS,
    AO_ROLES,
    DEFAULT_FIELDS,
    544,
    7,
    AO_FLAGS,
    alternate_constants_contracts=UNUSED_FIELD_UBERS,
    native_float_contract="a3980a22e01fbcd3160159c2a39910a5f92c1bea31ad33c833ebefa54ce7a6f8",
)
EMISSIVE = FixLayout(
    "0x4fb4ddc8a18230c6",
    "uberEmitEntcolmeSamp22222_fix.msw",
    "557dfa8fa5eff481cec2591dcb12ebc2bc92f94178dd136ed0b20e962982737e",
    {**BASE_SLOTS, "4": "4"},
    EMISSIVE_ROLES,
    EMISSIVE_FIELDS,
    544,
    5,
    EMISSIVE_FLAG + ENTITY_EMISSIVE_FLAG,
    alternate_constants_contracts=(ZERO_C8_X_UBER,),
)
PLAIN_EMISSIVE = FixLayout(
    "0x6da00759ddadc0a3",
    "uberEmitSamp22222_fix.msw",
    "6ea60cc22c5285d9454dc412954d58250af40ec412f7db7defc4953e04fe9991",
    EMISSIVE.slots,
    EMISSIVE.roles,
    EMISSIVE_FIELDS,
    544,
    5,
    EMISSIVE_FLAG,
    alternate_constants_contracts=UNUSED_FIELD_UBERS,
    native_float_contract="561c9460e673a4996b891ff73f02efc2308a58e05f79b196b342d1426400731f",
)
SEVEN_MAP_ENTITY = FixLayout(
    "0x586783f71e99553d",
    "uberAoCavEmitEntcolmeSamp2222222_fix.msw",
    "57fbb81fcd1b07952332bc44b374e98a5128202cebfef39c090960459e67effd",
    SEVEN_MAP.slots,
    SEVEN_MAP.roles,
    EMISSIVE_FIELDS,
    544,
    7,
    SEVEN_MAP.preamble + ENTITY_EMISSIVE_FLAG,
    alternate_constants_contracts=UNUSED_FIELD_UBERS,
    native_float_contract="0ea2586d3e9a8412d92abd6a70baca70c4805f9d1c4f194b16ac6783ba961ebe",
)
AO_ONLY = FixLayout(
    "0x3b6d8aea65b81d7b",
    "uberAoSamp22222_fix.msw",
    "4e0ce92a1d78dc6881349e10ba1212c728bec50f3934e9598afaecfeba5b8cb8",
    AO_ONLY_SLOTS,
    AO_ONLY_ROLES,
    DEFAULT_FIELDS,
    544,
    6,
    AO_ONLY_FLAGS,
    alternate_constants_contracts=(ZERO_C12_Y_UBER,),
    native_float_contract="3116eb2f7d038eb78620984f2f8992db35417088b21f71a800e7f77f7aec430e",
)
AO_EMISSIVE = FixLayout(
    "0x77bf8ce940ba64d8",
    "uberAoEmitSamp222222_fix.msw",
    "72cdd2393754c6184c2c7aed888efe305aca27bafcd6b5aea247f359a8e84bf9",
    AO_ONLY_SLOTS | {"4": "4"},
    AO_ONLY_ROLES | {"4": "emissiveTexture"},
    EMISSIVE_FIELDS,
    544,
    6,
    AO_ONLY_FLAGS + EMISSIVE_FLAG,
    alternate_constants_contracts=(ZERO_C12_Y_UBER,),
    native_float_contract="c37c0595a510066f8f7637035a5fa36a619efe4641d05559600a16f6f4006ddd",
)
AO_ENTITY_EMISSIVE = FixLayout(
    "0xf29043e61ddbb162",
    "uberAoEmitEntcolmeSamp222222_fix.msw",
    "f97fdbad59a5f940d849774594d6f2e51219bc9f5981dd6726f0c44714da7af1",
    AO_EMISSIVE.slots,
    AO_EMISSIVE.roles,
    EMISSIVE_FIELDS,
    544,
    6,
    AO_EMISSIVE.preamble + ENTITY_EMISSIVE_FLAG,
    alternate_constants_contracts=(ZERO_C12_Y_UBER,),
)
# Measured source rigid vertex-color programs. The complete stage/permutation
# contracts include the source VS gamma decoding and PS vertex-color use.
VERTEX_AO = FixLayout(
    "0xbf4e3e6a0337a5d3",
    "uberVcolaoSamp2222_fix.msw",
    "8a476afc189bce6505d1c2bddffe5705103bdd726e4bc1c485f4a9967df89bcc",
    BASE_SLOTS,
    OPAQUE_TEXTURE_ROLES,
    DEFAULT_FIELDS,
    512,
    4,
    b"#define RESOURCE_VERTEX_COLOR_AO 1\n",
    vertex_color=True,
    inferred_roles=True,
    native_float_contract="2b46f08dd710f6d9e40c5f628f983ddab0b3ebf402e66cdc18387373c5ff8c69",
)
VERTEX_TINT = FixLayout(
    "0x0a2918ce4232896d",
    "uberVcoltSamp2222_fix.msw",
    "886bbd155036f493a47bf2c14a60bab3719107efce7fce93d4faa79170f9cc71",
    BASE_SLOTS,
    OPAQUE_TEXTURE_ROLES,
    DEFAULT_FIELDS,
    512,
    4,
    b"#define RESOURCE_VERTEX_COLOR_TINT 1\n",
    vertex_color=True,
    inferred_roles=True,
    native_float_contract="905f55eb2c11a4f91a4249ba2c2d643b53f2be7d4c646d89b403d0c845efb6cd",
)
# Source-native float POSITION/NORMAL/TANGENT AO+emissive variant.
# Full retained wrapper contract binds all PS/VS programs and permutations;
# source Uber translation is identical to AO_EMISSIVE (224-byte contract).
AO_EMISSIVE_NATIVE_FLOAT = FixLayout(
    "0xb3a4bfca3f39914a",
    "uberAoEmitSamp222222_nativefloat_fix.msw",
    "14df6f6768dbe3d49314b0196a278f0791434c28d76d283e209ac1b5718b5ee7",
    AO_EMISSIVE.slots,
    AO_EMISSIVE.roles,
    EMISSIVE_FIELDS,
    544,
    6,
    AO_EMISSIVE.preamble,
    alternate_constants_contracts=AO_EMISSIVE.alternate_constants_contracts,
    inferred_roles=True,
)
FIX_LAYOUTS = (
    FOUR_MAP,
    VERTEX_AO,
    VERTEX_TINT,
    SEVEN_MAP,
    AO_CAVITY,
    EMISSIVE,
    PLAIN_EMISSIVE,
    SEVEN_MAP_ENTITY,
    AO_ONLY,
    AO_EMISSIVE,
    AO_ENTITY_EMISSIVE,
    AO_EMISSIVE_NATIVE_FLOAT,
)
TWO_SIDED_PREPASS = "0x13CBB1318A867773"


def matches_layout(data, layout):
    color_pass = str(data.get("$colpassMaterial", ""))
    color_state = re.fullmatch(r"0x[0-9a-f]{1,16}", color_pass, re.IGNORECASE)
    two_sided = data.get("rasterizerFlags") == "0x2"
    linked_passes = PASS_FIELDS | ({"$depthPrepassMaterial": TWO_SIDED_PREPASS} if two_sided else {})
    return (
        data.get("shaderType") == "fix"
        and (
            data.get("$textureTypes") == {slot: layout.roles[target] for slot, target in layout.slots.items()}
            or (layout.inferred_roles and data.get("$textureTypes") is None)
        )
        and isinstance(data.get("$textures"), dict)
        and data["$textures"].keys() == layout.slots.keys()
        and data.get("blendStates") == ["0xF0138004"] * 3 + ["0x138004"] + ["0x0"] * 4
        and color_state is not None
        and data.get("depthStencilFlags") == ("0x17" if int(color_pass, 16) else "0x5")
        and data.get("rasterizerFlags") in ("0x2", "0x6")
        and str(data.get("glueFlags")).lower() == ("0x560000a0" if two_sided else "0x56000020")
        and data.get("glueFlags2") in ("0x0", "0x100000")
        and data.get("blendStateMask") == "0x4"
        and data.get("uberBufferFlags") == "0x0"
        and data.get("features") == "0x40D33E8F"
        and data.get("samplers") == "0x1D0300"
        and all(re.fullmatch(r"0x[0-9a-fA-F]{1,16}", str(data.get(key))) for key in linked_passes)
    )


def recognizes_opaque_fix(data):
    return (
        data.get("rasterizerFlags") == "0x6"
        and data.get("depthStencilFlags") == "0x17"
        and matches_layout(data, FOUR_MAP)
    )


def select_fix_layout(data):
    matches = [layout for layout in FIX_LAYOUTS if matches_layout(data, layout)]
    from shader_contract import surface_layout

    return surface_layout(data, matches)


@rut_job_log.tracked('texture', name=1, note=lambda path, *a, **k: rut_job_log.dds(path))
def texture_for_slot(
    root, route, slot, *, extended=False, allow_bc1_normal=False, allow_bc7_spec=False
):
    if not isinstance(route, str):
        raise ValueError(f"Invalid texture reference in slot {slot}.")
    texture = (root / Path(route.replace("\\", "/"))).with_suffix(".dds").resolve()
    if not texture.is_relative_to(root):
        raise ValueError(f"Texture in slot {slot} escapes the TF|2 export folder.")
    info = dds_header.read(texture)
    # Specular and emissive contracts both sample an sRGB float4. BC7 sRGB
    # preserves that sampling contract just as it does for admitted albedo maps.
    if slot in ("0", "3", "4", "11", "12"):
        formats = {72, 99} if extended or allow_bc7_spec else {72}
        if slot == "0":
            formats |= {75, 78}  # BC2 and BC3 are the same sRGB color with an alpha channel.
        formats.add(29)  # And so is RGBA8, not compressed.
    else:
        # The same 2 channels or 1 channel, block compressed or not.
        formats = {83, 49} if slot == "1" else {80, 61}
        if slot == "2" and extended:
            # Some admitted opaque layouts store gloss in the red channel of
            # an sRGB BC1 texture. Preserve its original view and payload;
            # both source and generated shaders read that sampled red value.
            formats.add(72)
        if slot == "1" and allow_bc1_normal:
            formats.add(71)
    valid = info.single_2d and info.format in formats
    if not valid:
        raise ValueError(f"DDS slot {slot} does not match the verified opaque material layout.")
    return texture


def color_wrapper(folder, layout=FOUR_MAP, *, lighting_flags=b''):
    shaders = HERE / "rigid-color-validation"
    pixel = compile_hlsl(shaders / "rigid-color-ps.hlsl", "ps_5_0", preamble=layout.preamble + lighting_flags)
    vertex = compile_hlsl(
        shaders / "rigid-color-vs.hlsl",
        "vs_5_0",
        preamble=b"#define RESOURCE_RIGID_VERTEX_COLOR 1\n" if layout.vertex_color else b"",
    )
    instance_vertex = compile_variant(
        shaders / 'rigid-color-vs.hlsl',
        'vs_5_0',
        preamble=b'#define RESOURCE_RIGID_VERTEX_COLOR 1\n' if layout.vertex_color else b'',
    )
    instance_pixel = compile_variant(
        shaders / 'rigid-color-ps.hlsl', 'ps_5_0', preamble=layout.preamble + lighting_flags
    )
    identity = shader_identity(pixel, vertex, instance_pixel, instance_vertex)
    guid, ps, vs = [
        int.from_bytes(sha256(f"resource-converter:rgdp:{identity}:{stage}".encode()).digest()[:8], "little")
        for stage in ("set", "pixel", "vertex")
    ]
    flags = 0x0004034002000D01 if layout.vertex_color else 0x0004030002000D01
    ps_header, vs_header = color_stages(
        pixel, vertex, instance_pixel, instance_vertex, 0x02000212 if layout.vertex_color else 0x02000202, flags
    )
    header = b"MSW\x03\x01" + struct.pack("<QQHHHBBII", ps, vs, layout.pixel_count, 0, 3, 0, 0, 37, 37 + len(ps_header))
    path = folder / f"0x{guid:016X}.msw"
    path.write_bytes(header + ps_header + vs_header)
    return path


def write_json(path, data):
    path.write_text(json.dumps(data, indent=2) + "\n", encoding="utf-8")


def import_opaque_fix(data, source_json, root, destination, package_name, material_name):
    if not PACKAGE_NAME.fullmatch(package_name) or not ASSET_NAME.fullmatch(material_name):
        raise ValueError("Use valid lowercase package and material asset names.")
    destination = destination.resolve()
    if destination.exists():
        raise FileExistsError(f"Choose a new project folder: {destination}")
    layout = select_fix_layout(data)
    if layout is None:
        raise ValueError("The TF|2 material does not match a verified opaque FIX layout.")
    source_wrapper, source_digest = material_shader(root, data, layout.shader)
    source_buffer = source_json.with_suffix(".uber").read_bytes()
    if len(source_buffer) != 224:
        raise ValueError("The material constants do not match the validated opaque FIX layout.")
    if not all(
        math.isfinite(value)
        for src, _, size in layout.fields
        if src != 188
        for value in struct.unpack_from(f"<{size // 4}f", source_buffer, src)
    ):
        raise ValueError("Opaque material constants must be finite.")
    constants = bytearray(layout.buffer_size)
    for src, dst, size in layout.fields:
        constants[dst : dst + size] = source_buffer[src : src + size]
    textures = {
        layout.slots[slot]: texture_for_slot(root, route, slot, extended=layout is not FOUR_MAP, allow_bc1_normal=True)
        for slot, route in data["$textures"].items()
    }
    state = {key: data[key] for key in MATERIAL_STATE_FIELDS if key in data}
    state.update(
        shaderType="rgdp",
        width=0,
        height=0,
        depth=0,
        blendStates=["0xF0000000"] * 8,
        features="0x1F5A92BD",
        surfaceProp=data.get("surfaceProp", "default"),
        surfaceProp2=data.get("surfaceProp2", ""),
    )
    state.update({"$textures": layout.roles, "$textureTypes": layout.roles, **dict.fromkeys(PASS_LINK_FIELDS, "0x0")})
    destination.parent.mkdir(parents=True, exist_ok=True)

    with TemporaryDirectory(prefix=".fix-", dir=destination.parent) as temp:
        scratch = Path(temp)
        staged = scratch / "project"
        manifest = save_project(
            staged,
            package_name,
            material_name,
            state,
            constants,
            color_wrapper(scratch, layout, lighting_flags=source_lighting_flags(source_wrapper, rigid=True)),
            textures,
            private=True,
        )
        build = json.loads(manifest.read_bytes())
        main_route = build["files"].pop()["_path"]
        color_path = (staged / "assets" / main_route).with_suffix(".json")
        main = json.loads(color_path.read_bytes())
        depth_wrappers = {}
        for field, suffix, glue, raster, contract in DEPTH_PASSES:
            if field == "$depthPrepassMaterial" and data["rasterizerFlags"] == "0x2":
                glue, raster = "0x10200080", "0x2"
            if contract not in depth_wrappers:
                depth = convert_depth(
                    source_wrapper, source_digest, skinned=False, vsm=contract == VSM_CONTRACT, output=scratch / suffix
                )
                (depth_wrappers[contract],) = depth.rglob("*.msw")
            depth_state = {
                **dict.fromkeys(PASS_LINK_FIELDS, "0x0"),
                "shaderType": "rgdp",
                "width": 0,
                "height": 0,
                "depth": 0,
                "glueFlags": glue,
                "glueFlags2": "0x100000",
                "blendStates": ["0xF0000000" if contract == VSM_CONTRACT else "0x0"] * 8,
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
            main[field] = add_pass_material(
                staged / "assets",
                build,
                f"{material_name}_depth_{suffix}",
                depth_state,
                bytes(544),
                depth_wrappers[contract],
                {},
            )
        if int(data["$colpassMaterial"], 16):
            companion = f"material/{material_name}_colpass_rgdp.rpak"
            companion_path = (staged / "assets" / companion).with_suffix(".json")
            write_json(companion_path, main | {"name": f"{material_name}_colpass", "depthStencilFlags": "0x5"})
            companion_path.with_suffix(".uber").write_bytes(constants)
            main["$colpassMaterial"] = companion
            build["files"].append({"_type": "matl", "_path": companion})
        write_json(color_path, main)
        build["files"].append({"_type": "matl", "_path": main_route})
        build.update(assetsDir=str(destination / "assets"), outputDir=str(destination / "output"))
        write_json(manifest, build)
        publish_project(staged, destination)
    return destination / "build.json"
