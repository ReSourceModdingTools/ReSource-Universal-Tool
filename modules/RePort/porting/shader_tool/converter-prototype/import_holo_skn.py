"""Convert additive TF|2 SKN holograms to the S3 SKNP hologram ABI."""

from dataclasses import dataclass, replace
from hashlib import sha256
import math
from pathlib import Path
import struct
from rut_scratch import TemporaryDirectory

from import_cut_depth_skn import ZERO_LINKS
from material_creator import save_project
from shader_contract import material_shader
from shader_identity import shader_identity
from windows_shader_compiler import compile_hlsl
from sknp_instancing import color_stages, compile_variant

HERE = Path(__file__).resolve().parent
COMMON_ROLES = {
    "0": "albedoTexture",
    "1": "unavailable",
    "2": "unavailable",
    "3": "unavailable",
    "4": "emissiveTexture",
    "11": "unavailable",
    "12": "unavailable",
    "14": "detailTexture",
}
COMMON_SLOTS = {"0": "0", "1": "1", "2": "2", "3": "3", "4": "4", "11": "5", "12": "6", "14": "8"}


@dataclass(frozen=True)
class HologramLayout:
    guid: int
    shader: str
    contract: str
    label: str
    emissive_multiply: bool = False
    entity_tint: bool = False
    binds_cavity: bool = True
    translucent: bool = False
    afterburner: bool = False
    opacity_map: bool = False
    shield: str = ""
    distort_opacity: bool = False

    @property
    def roles(self):
        roles = dict(COMMON_ROLES)
        roles.update(
            {
                "17": "emissiveMultiplyTexture",
                "13": "opacityMultiplyTexture",
                "18": "uvDistortionTexture",
                "19": "uvDistortion2Texture",
            }
        )
        return {slot: roles[slot] for slot in self.slots}

    @property
    def slots(self):
        if self.shield:
            slots = {"0": "0", "4": "4", "19": "12"}
            if self.shield.startswith(("back", "flame")):
                slots["18"] = "11"
            if self.shield not in ("back", "amped", "amped-detail", "hud"):
                slots["17"] = "10"
            if self.shield == "amped-detail":
                slots["14"] = "8"
            if self.shield == "vortex" or self.shield.startswith("flame"):
                slots["13"] = "7"
            return slots
        slots = (
            {"0": "0"}
            if self.afterburner
            else {slot: target for slot, target in COMMON_SLOTS.items() if self.binds_cavity or slot != "12"}
        )
        if self.emissive_multiply:
            slots["17"] = "10"
        if self.translucent or self.opacity_map:
            slots["13"] = "7"
        if self.distort_opacity:
            slots["19"] = "12"
        return slots


HOLO_LAYOUTS = (
    HologramLayout(
        0xE9C83085D45127EB,
        "uberUnlitAoCavEmitDetAefAddUv1sUv1atUv2sUv2atUV300001002Samp22222222_skn.msw",
        "2394e082c7964d1d1af5245f7f4264127f40f0e5c4602af448d5351b0f05e451",
        "Additive hologram",
    ),
    HologramLayout(
        0x33F94A5B3D317D4C,
        "uberUnlitAoCavEmitEmulDetAefAddUv1sUv1atUv2sUv2atUV3000010002Samp222222222_skn.msw",
        "807438feff1ab72ed314284efe9054c5d9b4fb41a66c3af0f026e53dff9b09c9",
        "Additive hologram with emissive multiply",
        True,
    ),
    HologramLayout(
        0x8E2D74D597C5C1C1,
        "uberUnlitAoCavEmitEmulDetEntcolmeAefAddUv1sUv1atUv2sUv2atUV3000010002Samp222222222_skn.msw",
        "39eb1077064ff8d9e14c115623b580361b63659d2b00acaebb91826517a328b7",
        "Additive hologram with entity-tinted emissive multiply",
        True,
        entity_tint=True,
    ),
    HologramLayout(
        0x8BCF5D6B8860033F,
        "uberUnlitAoEmitEmulDetAefAddUv1sUv1atUv2sUv2atUV300001002Samp22222222_skn.msw",
        "807438feff1ab72ed314284efe9054c5d9b4fb41a66c3af0f026e53dff9b09c9",
        "Additive hologram with emissive multiply",
        True,
        binds_cavity=False,
    ),
    HologramLayout(
        0x345728216234B50F,
        "uberUnlitAoCavEmitOpamDetAefTransUv1sUv1atUv2sUv2atUV3000010002Samp222222222_skn.msw",
        "d432fae78fd277ef1967e821cddb0b023d1d258c8a21aa7162b3b557d437f007",
        "Opacity-mapped translucent hologram",
        translucent=True,
    ),
    HologramLayout(
        0xCFA32CC1E542F36F,
        "uberUnlitVcoltVcolaOpamEntcolmdAddUv1atUV201Samp22_skn.msw",
        "a7efffa3d6db47fa80511bed8368cddd878de7fcc2ea4baaf668406dbb603658",
        "Additive model glow with animated opacity",
        afterburner=True,
        opacity_map=True,
    ),
    HologramLayout(
        0x81CB0F66AC8290A0,
        "uberUnlitVcoltVcolaEntcolmdAddSamp2_skn.msw",
        "ccf23b722d92b8dad5e2271769d8d2f12f3e0621f701642b9d02474ca85460ec",
        "Additive model glow",
        afterburner=True,
    ),
    HologramLayout(
        0x2C3989B50D1CA67F,
        "uberUnlitVcoltVcolaEmitEntcolmeEntcolmdAdfEefAddUvd1Uvd2Uv1sUv1dUv1atUV30102Samp2222_skn.msw",
        "940f3534340cfbf9d56653911cb80d43b49dc8e3643d1ede3fb5380a360c1c99",
        "Additive shield with two UV distortions",
        shield="back",
    ),
    HologramLayout(
        0x1E00C0F183A665D2,
        "uberUnlitVcoltVcolaEmitEmulEntcolmeEntcolmdAdfEefTransUvd2Uv1sUv1dUv1atUv2sUv2dUv2atUV31210Samp2222_skn.msw",
        "387d543d027e1c5264f06222fa1490f33d37fc40f7334c498463e688d369298a",
        "Translucent shield with UV distortion",
        translucent=True,
        shield="front",
    ),
    HologramLayout(
        0xEDC959132B8B19BB,
        "uberUnlitVcoltVcolaEmitEmulEntcolmeEntcolmdAdfEefAddUvd2Uv1sUv1dUv1atUv2sUv2dUv2atUV31210Samp2222_skn.msw",
        "0d581dcd6ceb8c51518a291a77902ff30e42e370a83a1a35a85ab121562348c6",
        "Additive shield front with UV distortion",
        shield="front",
    ),
    HologramLayout(
        0xA19294A8EB5BC1C4,
        "uberUnlitVcoltVcolaEmitEmulEntcolmeEntcolmdTransUvd2Uv1sUv1dUv1atUv2sUv2dUv2atUV31210Samp2222_skn.msw",
        "a7b1ce272acad251a9d9b1cdb4a4e173701320db42775bedfb6a5c474e4a9f1e",
        "Translucent shield with UV distortion and no edge fade",
        translucent=True,
        shield="front-no-fade",
    ),
    HologramLayout(
        0x2DB61A4E1568C913,
        "uberUnlitVcoltVcolaEmitEmulEntcolmeEntcolmdAdfEefAddUvd1Uvd2Uv1sUv1dUv1atUv2dUv2atUV401203Samp22222_skn.msw",
        "4718c94d497b794264e031b4f0180f1532be0c7a2963fe57d722c5bc643d5969",
        "Additive shield with two distortions and an emissive mask",
        shield="back-mask",
    ),
    HologramLayout(
        0xE25CC8094F8338AD,
        "uberUnlitVcoltVcolaOpamEntcolmdAddUvd2Uv1sUv1dUv1atUV2011Samp222_skn.msw",
        "892d0f941fd46d0e35ad5e8741c1d08bf6ebe95442b08b7c7e0c6714f6d1a8fe",
        "Additive model glow with distorted animated opacity",
        afterburner=True,
        opacity_map=True,
        distort_opacity=True,
    ),
    HologramLayout(
        0x33E736AC22365284,
        "uberUnlitVcoltVcolaEmitDetEntcolmeEntcolmdAefEefAddUvd2Uv1atUv2dUv2atUv3atUV41230Samp2222_skn.msw",
        "5158c8568d10939e49c3900bb5cadaa0121b05d2478a034d1cc559a76038e98c",
        "Amped shield with detail overlay and UV distortion",
        shield="amped-detail",
    ),
    HologramLayout(
        0x20007E378FD690E1,
        "uberUnlitVcoltVcolaEmitEntcolmeEntcolmdAefEefAddUvd2Uv1atUv2dUv2atUV3120Samp222_skn.msw",
        "23abc21468e78604dde876c63bbe3662fffdd178d06f01554609b3c91f5ed256",
        "Amped shield with UV distortion",
        shield="amped",
    ),
    HologramLayout(
        0x6DFCC61F61180B9F,
        "uberUnlitVcoltVcolaEmitEmulOpamEntcolmeEntcolmdAefEefAddUvd2Uv1dUv1atUv2dUv2atUV312210Samp22222_skn.msw",
        "19316003b7d96fd90f335ea704cdcb8a37e3c2b3d70e8f2a4a62a6f82dc8ad03",
        "Opacity-mapped additive Vortex shield",
        shield="vortex",
    ),
    HologramLayout(
        0x21E95A098E94112,
        "uberUnlitVcoltVcolaEmitEmulOpamEntcolmeEntcolmdAddUvd1Uvd2Uv1dUv1atUv2dUv2atUV3111121Samp222222_skn.msw",
        "80852b66a3a07ad23b4d1eccb8813aac8b8a5fae6c8d69780ee0ab599ad1a4cd",
        "Additive flame with animated opacity and dual distortion",
        shield="flame",
    ),
    HologramLayout(
        0xABD90B8BCD707586,
        "uberUnlitVcoltVcolaEmitEmulOpamEntcolmeEntcolmdAefAddUvd1Uvd2Uv1dUv1atUv2dUv2atUV3111121Samp222222_skn.msw",
        "62fe00c6019c468bab6086c9816eae75fe7d7ccc17407dcec64370b6c7c89fda",
        "Additive flame shield with alpha edge fade",
        shield="flame-edge",
    ),
    HologramLayout(
        0x5B7508668BB269A9,
        "uberUnlitVcoltVcolaEmitEntcolmeEntcolmdAddUvd2DofaifUv1sUv1dUv1atUv2sUv2dUv2atUV3120Samp222_skn.msw",
        "3bf06d57c982050791b3f5c5aeb4348eefade7881713a1741c21ed6365398e07",
        "Additive HUD shield with an in-focus overlay",
        shield="hud",
    ),
)
# The fixed/skinned flame-edge siblings have identical complete pixel stages,
# Uber bytes, textures and draw states. Their source vertex contracts remain
# separately pinned; RGDC uses the existing float-position vertex adapter.
FIX_FLAME_GUID = 0x7AFA44D246647B4B
FIX_FLAME = replace(
    next(item for item in HOLO_LAYOUTS if item.shield == 'flame-edge'),
    guid=FIX_FLAME_GUID,
    shader='0x7AFA44D246647B4B.msw',
    contract='654efc96ac51e23ce534f446d528eabd242596397970bf022b0a0ec30d4cd329',
)
HOLO_LAYOUTS = (*HOLO_LAYOUTS, FIX_FLAME)
FLOAT_HOLO_ROUTE = ('FIX', 'RGDC', 'Native flame shield for float-position geometry')
SOURCE_STATE = {
    "shaderType": "skn",
    "glueFlags2": "0x0",
    "blendStateMask": "0x5",
    "uberBufferFlags": "0x0",
    "features": "0x40D33E8F",
    "samplers": "0x1D0300",
    **ZERO_LINKS,
}
SOURCE_BLEND = ["0xF0138086", "0x138286", "0xF0008286", "0x138086", "0x0", "0x0", "0x0", "0x0"]
TARGET_BLEND = ["0xF0138086", "0x138286", "0xF0008286", "0x0", "0xF0138086", "0x0", "0x0", "0x0"]
# Source fields shared by both holograms. Their unreferenced padding can vary.
SOURCE_TRANS_BLEND = ["0xF0138286", "0xF0138286", "0xF0008286", "0x138286"] + ["0x0"] * 4
TARGET_TRANS_BLEND = ["0xF0138286", "0xF0138286", "0xF0008286", "0xF0000000", "0xF0138286", "0x0", "0x80500002", "0x0"]
UBER_MAP = ((0, 0, 48), (96, 356, 12), (108, 144, 20), (128, 164, 4), (160, 372, 12), (180, 212, 12), (192, 204, 4))


def holo_profile(data):
    from shader_contract import identified_layout

    matches = [result for layout in HOLO_LAYOUTS if (result := _match_layout(data, layout)) is not None]
    return identified_layout(data, matches)


def _match_layout(data, layout):
    try:
        guid = int(str(data.get("shaderSet", "")), 16)
    except ValueError:
        return None
    expected = SOURCE_STATE | {'shaderType': 'fix'} if layout is FIX_FLAME else SOURCE_STATE
    if layout is None or any(data.get(key) != value for key, value in expected.items()):
        return None
    if data.get("depthStencilFlags") != ("0x0" if layout.shield == "hud" else "0x7"):
        return None
    states = {("0x10000002", "0x6"), ("0x10000082", "0x2")} if layout.translucent else {("0x10000006", "0x6")}
    if layout.shield in ("back-mask", "hud") or layout.shield.startswith("flame"):
        states = {("0x10000086", "0x2")}
    if layout.afterburner:
        states = {("0x10000086", "0x2")}
    if (data.get("glueFlags"), data.get("rasterizerFlags")) not in states:
        return None
    blend = SOURCE_TRANS_BLEND if layout.translucent else SOURCE_BLEND
    textures = data.get("$textures")
    if (
        data.get("blendStates") != blend
        or data.get("$textureTypes") != layout.roles
        or not isinstance(textures, dict)
        or textures.keys() != layout.roles.keys()
    ):
        return None
    return layout


def holo_constants(source, layout=None, *, translucent=False):
    if len(source) != 224 or struct.unpack_from("<f", source, 128)[0] != 1:
        raise ValueError("Expected a 224-byte additive hologram Uber with positive emissive alpha modulation.")
    target = bytearray(544)
    fields = UBER_MAP
    if layout is not None and layout.shield:
        fields = (
            (0, 0, 72),
            (72, 120, 16),
            (96, 356, 12),
            (108, 144, 20),
            (128, 164, 24),
            (160, 372, 12),
            (180, 212, 12),
            (192, 204, 4),
        )
    if layout is not None and layout.distort_opacity:
        fields = (*fields, (80, 128, 8))
    for old, new, count in fields:
        if old == 180:
            if struct.unpack_from("<I", source, 188)[0] >= 32768:
                raise ValueError("Hologram responsive bits exceed the motion field.")
            finite_count = 2
        else:
            finite_count = count // 4
        if not all(map(math.isfinite, struct.unpack_from(f"<{finite_count}f", source, old))):
            raise ValueError("Hologram Uber contains non-finite shader inputs.")
        target[new : new + count] = source[old : old + count]
    if layout is not None and layout.translucent and layout.shield and struct.unpack_from("<f", source, 88)[0] != 1:
        raise ValueError("Front shield fog multiplier must match the tested native value.")
    if translucent and (layout is None or not layout.shield):
        (fog,) = struct.unpack_from("<f", source, 88)
        if not math.isfinite(fog):
            raise ValueError("Hologram fog multiplier must be finite.")
        struct.pack_into("<f", target, 172, fog)
    return bytes(target)


def write_hologram_wrapper(folder, layout, *, geometry_target='sknp'):
    preamble = b"#define RESOURCE_HOLOGRAM_EMISSIVE_MULTIPLY 1\n" if layout.emissive_multiply else b""
    if layout.entity_tint:
        preamble += b"#define RESOURCE_HOLOGRAM_ENTITY_TINT 1\n"
    if layout.translucent:
        preamble += b"#define RESOURCE_HOLOGRAM_TRANSLUCENT 1\n"
    if layout.shield:
        preamble += b"#define RESOURCE_MODEL_SHIELD 1\n"
    if layout.shield.startswith("front") or layout.shield == "hud":
        preamble += b"#define RESOURCE_SHIELD_FRONT 1\n"
    if layout.shield in ("front-no-fade", "hud"):
        preamble += b"#define RESOURCE_SHIELD_NO_FADE 1\n"
    if layout.shield == "hud":
        preamble += b"#define RESOURCE_SHIELD_HUD 1\n"
    if layout.shield == "back-mask":
        preamble += b"#define RESOURCE_SHIELD_BACK_MASK 1\n"
    if layout.distort_opacity:
        preamble += b"#define RESOURCE_MODEL_GLOW_DISTORT 1\n"
    if layout.shield in ("amped", "amped-detail", "vortex"):
        preamble += b"#define RESOURCE_SHIELD_VERTEX_UV 1\n#define RESOURCE_SHIELD_ALPHA_EDGE 1\n"
    if layout.shield == "amped-detail":
        preamble += b"#define RESOURCE_SHIELD_DETAIL 1\n"
    if layout.shield == "vortex":
        preamble += b"#define RESOURCE_SHIELD_VORTEX 1\n"
    if layout.shield.startswith("flame"):
        preamble += b"#define RESOURCE_SHIELD_FLAME 1\n"
    if layout.shield == "flame-edge":
        preamble += b"#define RESOURCE_SHIELD_ALPHA_EDGE 1\n"
    if layout.shield == "flame":
        preamble += b"#define RESOURCE_SHIELD_NO_FADE 1\n"
    if layout.afterburner:
        preamble += b"#define RESOURCE_MODEL_GLOW 1\n"
    if layout.opacity_map:
        preamble += b"#define RESOURCE_MODEL_GLOW_OPACITY 1\n"
    pixel_path = HERE / "skinned-hologram-ps.hlsl"
    pixel = compile_hlsl(pixel_path, "ps_5_0", preamble=preamble)
    if geometry_target == 'rgdc':
        if layout is not FIX_FLAME:
            raise ValueError('Only the pinned fixed flame-edge layout supports RGDC holograms')
        from import_float_rgdc import compile_float_vertex, float_wrapper

        vertex = compile_float_vertex(folder, vertex_color=True, hologram=True)
        return float_wrapper(
            folder,
            pixel,
            vertex,
            max(int(slot) for slot in layout.slots.values()) + 1,
            instanced_pixel=compile_variant(pixel_path, 'ps_5_0', preamble=preamble),
            instanced_vertex=compile_float_vertex(folder, vertex_color=True, hologram=True, instanced=True),
            blended=True,
            vertex_flags=0x02000211,
            pixel_flags=0x0004034002000101,
        )
    vertex_flags = b"#define RESOURCE_SKIN_HOLOGRAM 1\n"
    if layout.shield:
        vertex_flags += b"#define RESOURCE_SKIN_VERTEX_COLOR 1\n"
    unlit_vertex = layout.afterburner or layout.shield in ("front-no-fade", "flame", "hud")
    if unlit_vertex:
        vertex_flags = b"#define RESOURCE_SKIN_UNLIT 1\n#define RESOURCE_SKIN_VERTEX_COLOR 1\n"
    vertex_path = HERE / "skinned-color-validation/skinned-color-vs.hlsl"
    vertex = compile_hlsl(vertex_path, "vs_5_0", preamble=vertex_flags)
    instanced_pixel = compile_variant(pixel_path, "ps_5_0", preamble=preamble)
    instanced_vertex = compile_variant(vertex_path, "vs_5_0", preamble=vertex_flags)
    digest = shader_identity(pixel, vertex, instanced_pixel, instanced_vertex)
    guid, ps, vs = (
        int.from_bytes(sha256(f"resource:sknp:hologram:{digest}:{stage}".encode()).digest()[:8], "little")
        for stage in ("set", "pixel", "vertex")
    )
    flags = 0x0004034002000001 if unlit_vertex else 0x0004030002000101
    if layout.shield:
        flags |= 0x4000000000
    vertex_input = 0x02005012 if unlit_vertex else 0x02005212 if layout.shield else 0x02005202
    pixel_slots = max(int(slot) for slot in layout.slots.values()) + 1
    pixel_stage, vertex_stage = color_stages(
        pixel, vertex, instanced_pixel, instanced_vertex, vertex_input, flags, blended=True
    )
    header = b"MSW\x03\x01" + struct.pack("<QQHHHBBII", ps, vs, pixel_slots, 0, 3, 0, 0, 37, 37 + len(pixel_stage))
    path = folder / f"0x{guid:016X}.msw"
    path.write_bytes(header + pixel_stage + vertex_stage)
    return path


def import_holo_skn(data, source_json, root, destination, package_name, material_name, *, geometry_target='sknp'):
    layout = holo_profile(data)
    if layout is None:
        raise ValueError("The source does not match a verified SKN hologram.")
    if geometry_target != ('rgdc' if layout is FIX_FLAME else 'sknp'):
        raise ValueError('Hologram geometry target disagrees with its pinned source contract')
    material_shader(root, data, layout.shader)
    buffer = holo_constants(source_json.with_suffix(".uber").read_bytes(), layout, translucent=layout.translucent)
    # Compare resolved paths: an unresolved root rejects every valid texture.
    base = Path(root).resolve()
    textures = {
        layout.slots[slot]: (base / route.replace("\\", "/")).with_suffix(".dds").resolve()
        for slot, route in data["$textures"].items()
    }
    if any(not path.is_relative_to(base) for path in textures.values()):
        raise ValueError("A hologram texture escapes the original export directory.")
    roles = {target: layout.roles[source] for source, target in layout.slots.items()}
    material = SOURCE_STATE | {
        "shaderType": geometry_target,
        "features": "0x1F5A92BD",
        "glueFlags": data["glueFlags"],
        "rasterizerFlags": data["rasterizerFlags"],
        "depthStencilFlags": data["depthStencilFlags"],
        "blendStates": TARGET_TRANS_BLEND if layout.translucent else TARGET_BLEND,
        "width": 0,
        "height": 0,
        "depth": 0,
        "$textures": roles,
        "$textureTypes": roles,
        "surfaceProp": data["surfaceProp"],
        "surfaceProp2": data.get("surfaceProp2", ""),
    }
    with TemporaryDirectory() as temp:
        wrapper = write_hologram_wrapper(Path(temp), layout, geometry_target=geometry_target)
        return save_project(destination, package_name, material_name, material, buffer, wrapper, textures)
