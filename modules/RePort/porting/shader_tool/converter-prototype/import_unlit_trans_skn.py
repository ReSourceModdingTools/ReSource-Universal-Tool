"""Convert source-derived unlit translucent SKN card stages to the SKNP ABI."""

from dataclasses import dataclass
from hashlib import sha256
import math
from pathlib import Path
import struct
from rut_scratch import TemporaryDirectory

from import_translucent_skn import (
    SHARED_STATE,
    SOURCE_ADDITIVE_BLEND,
    SOURCE_BLEND,
    TARGET_ADDITIVE_BLEND,
    TARGET_BLEND,
    ZERO_LINKS,
)
from import_wld_decal import FLOAT_FIELDS
from material_creator import save_project
from shader_contract import material_shader
from shader_identity import shader_identity
from windows_shader_compiler import compile_hlsl
from sknp_instancing import color_stages, compile_variant

HERE = Path(__file__).resolve().parent
ALBEDO = {"0": "albedoTexture"}
OPACITY = {"13": "opacityMultiplyTexture"}
PANEL_ROLES = {"1": "normalTexture", "2": "glossTexture", "3": "specTexture"}
# The engine gives these to a cockpit glass: a copy of the scene, and how opaque each of its panels is.
SCENE_PANEL_INPUTS = {"CockpitScreenTexture", "CockpitScreenMaskTexture"}
CROSSHAIR_ROLES = {"1": "unavailable", "2": "unavailable", "3": "unavailable", "4": "emissiveTexture"}


@dataclass(frozen=True)
class UnlitLayout:
    guid: int
    shader: str
    contract: str
    label: str
    masked: bool = True
    fog: bool = True
    motion: bool = False
    focus_alpha_only: bool = False
    crosshair: bool = False
    additive: bool = False
    animated: bool = False
    vertex_alpha: bool = False
    vertex_tint: bool = False
    unused_slots: tuple = ()
    entity_tint: bool = False
    emissive_masked: bool = False
    smoke: bool = False
    godray: bool = False
    scene_panel: bool = False

    @property
    def roles(self):
        return (
            ALBEDO
            | (OPACITY if self.masked else {})
            | (CROSSHAIR_ROLES if self.crosshair else {})
            | dict.fromkeys(self.unused_slots, "unavailable")
            | ({"4": "emissiveTexture"} if self.emissive_masked else {})
            | ({"14": "detailTexture"} if self.smoke else {})
            | (PANEL_ROLES if self.scene_panel else {})
        )


UNLIT_LAYOUTS = (
    UnlitLayout(
        0x1F3497C896B0A7A5,
        "uberUnlitOpamTransNoTsaaUv1atUV210Samp22_skn.msw",
        "1190eff986348c7b33a193aa2a0c001d415713362649754c7f28abfd2fa2c0d1",
        "Unlit opacity-mapped cards",
    ),
    UnlitLayout(
        0xB38A317A59207A01,
        "uberUnlitOpamTransNofogNoTsaaUv1atUV210Samp22_skn.msw",
        "8b1312ad6800b9ec3444f9a400d11b327c3894e640f78ae057c46689b124aeb5",
        "Unlit opacity-mapped cards without fog",
        fog=False,
    ),
    UnlitLayout(
        0xFD5A9F5A82D1AF7A,
        "uberUnlitOpamTransUv1atUV210Samp22_skn.msw",
        "256c7d82cc9ee3c7da2770662364119d11de7d2d9fad7db01de3e9dc1dc11530",
        "Unlit opacity-mapped cards with motion",
        motion=True,
    ),
    UnlitLayout(
        0x59B82B1059679FA8,
        "uberUnlitTransNoTsaaSamp2_skn.msw",
        "76a9b3803563a3d706836a9ed978db9e767cc2b7f5e250c0a8749623caf2d44e",
        "Unlit translucent cards",
        masked=False,
    ),
    UnlitLayout(
        0xCA0DADECD36D15E6,
        "uberUnlitOpamTransDofaifNoTsaaUv1atUV210Samp22_skn.msw",
        "5c686e1fe4d9d3efb7ac1e7d20eca2d0ad4e408f9e07b84b02761fb8120119f1",
        "Unlit opacity-mapped cards with focus-alpha output",
        focus_alpha_only=True,
    ),
    UnlitLayout(
        0x901CBA04B5A71CDD,
        "uberUnlitEmitTransTsaadatSamp22222_skn.msw",
        "6656119ab5be0e97469f8a17df662757e3255f8e0eb3d1c4117169c9d2023bac",
        "Unlit translucent emissive crosshairs",
        masked=False,
        motion=True,
        crosshair=True,
    ),
    UnlitLayout(
        0x3E77B0865A69D278,
        "uberUnlitAddSamp2_skn.msw",
        "3db1382c88b29c609c06217be2ce9f5173e1e0885847bf8b0afe74c38a8d9c5b",
        "Unlit additive color",
        masked=False,
        motion=True,
        additive=True,
    ),
    UnlitLayout(
        0xB2884E94FC365311,
        "uberUnlitAddUv1atUV211Samp22_skn.msw",
        "12da6c1a31c849dff07c3de939f5831d19093992b168188e4c6427f4f8a309ff",
        "Unlit animated additive color",
        masked=False,
        motion=True,
        additive=True,
        animated=True,
        unused_slots=("3",),
    ),
    UnlitLayout(
        0x3F938C33D41DF61C,
        "uberUnlitOpamAddNoTsaaUv1atUV210Samp22_skn.msw",
        "38e2c6762d3e566cc12747bc60ffa0c6ca6254cd015a6bab684a596ad4c52023",
        "Unlit additive opacity-mapped banners",
        additive=True,
    ),
    UnlitLayout(
        0xD213F23ACF6578BF,
        "uberUnlitVcolaTransSamp2222_skn.msw",
        "8b3f2b621077da04ecbc2baed32c229c3387fad606f126ba740e0d2bfaecf110",
        "Unlit translucency with vertex alpha",
        masked=False,
        motion=True,
        vertex_alpha=True,
        unused_slots=("1", "2", "3"),
    ),
    UnlitLayout(
        0xADAF7EAEF1F43508,
        "uberUnlitVcoltVcolaTransSamp2_skn.msw",
        "cbb8c26cc175fac4680c0a397e898dc36440860c514f192ede1ed2ceb674503f",
        "Unlit translucency with vertex tint and alpha",
        masked=False,
        motion=True,
        vertex_alpha=True,
        vertex_tint=True,
    ),
    UnlitLayout(
        0x0ECCA31F1D2CF066,
        "uberUnlitVcoltVcolaEntcolmdTransDofaifSamp2_skn.msw",
        "74d49c6f663307bab5138d953fadf9eb0a475d5dd9fa6695822aa57382232bf6",
        "Unlit vertex and entity tinted marker",
        masked=False,
        motion=True,
        focus_alpha_only=True,
        vertex_alpha=True,
        vertex_tint=True,
        entity_tint=True,
    ),
    UnlitLayout(
        0xE0D1CD44141D06E2,
        "uberUnlitVcolaEmitOpamAddUv1atUV2111Samp222_skn.msw",
        "d52fc68bb42b9d5f03ec5d776bb55d3f12e65650d5551fd8a37a855b5a06808a",
        "Unlit additive emissive screen",
        motion=True,
        additive=True,
        vertex_alpha=True,
        emissive_masked=True,
    ),
    UnlitLayout(
        0x4CF748D9E32A3AF3,
        "uberUnlitUiVcoltVcolaDetTransNofogEPMATUv1atUv2atUV312Samp22_skn.msw",
        "5f6372944a4c52d25b2f00b8158d02b2f113c8d501ecc9fca2d216df14580e36",
        "Unlit scrolling smoke detail",
        masked=False,
        fog=False,
        animated=True,
        vertex_alpha=True,
        vertex_tint=True,
        smoke=True,
    ),
    UnlitLayout(
        0x4875A6DC44733861,
        "uberUnlitVcoltVcolaAdfAefAddNoCocNoTsaaSamp2_skn.msw",
        "7cbf7f08e5dd3c9477461dd43de029550d3470aa080ff9fc16789c96a3c988fd",
        "Unlit additive godray with distance and edge fade",
        masked=False,
        additive=True,
        vertex_alpha=True,
        vertex_tint=True,
        godray=True,
    ),
    UnlitLayout(
        0x4E4C25665B62C238,
        "",
        "",
        "Cockpit glass that shows the scene behind it",
        masked=False,
        scene_panel=True,
    ),
)
# Any of these glueFlags bits takes a material out of the opaque pass.
TRANSLUCENT_PASS = 0xF
SCENE_PANEL = next(layout for layout in UNLIT_LAYOUTS if layout.scene_panel)
SOURCE_STATE = (
    SHARED_STATE
    | ZERO_LINKS
    | {
        "shaderType": "skn",
        "features": "0x40D33E8F",
        "glueFlags": "0x10000002",
        "rasterizerFlags": "0x6",
        "blendStates": SOURCE_BLEND,
    }
)


def scene_panel_profile(data):
    """The glass layout when the material's own shader reads the scene copy and the panel mask of the engine.

    Its render state and its material textures are those of an opaque surface; only the shader tells them apart.
    """
    from shader_contract import programs

    report = getattr(data, "interface", None)
    if not report or data.get("shaderType") != "skn":
        return None
    names = {resource["name"] for program in programs(report, "pixel") for resource in program["resources"]}
    return SCENE_PANEL if SCENE_PANEL_INPUTS <= names else None


def keeps_scene_in_front(material):
    """Whether this finished material hides what is behind it and shows the scene there, as the glass above does."""
    return (
        material.get("blendStates", ())[:1] == TARGET_BLEND[:1]
        and not int(material["glueFlags"], 16) & TRANSLUCENT_PASS
        and int(material["depthStencilFlags"], 16) == 0x17
    )


def unlit_trans_profile(data):
    if panel := scene_panel_profile(data):
        return panel
    from shader_contract import identified_layout

    matches = [layout for layout in UNLIT_LAYOUTS if _match_layout(data, layout) is not None]
    # Identical material state (e.g. focus-alpha output): the source shader identity decides.
    return identified_layout(data, matches)


def _match_layout(data, layout):
    if layout.scene_panel:
        return None
    state = SOURCE_STATE
    if layout.additive:
        state = state | {
            "blendStates": SOURCE_ADDITIVE_BLEND,
            "glueFlags": "0x10000006" if layout.masked else "0x10000007",
            "rasterizerFlags": "0x6" if layout.masked else "0x16",
        }
    if layout.additive and not layout.masked and layout.motion:
        state = state | {"samplers": "0x50300", "features": "0xFBA63181"}
    if (layout.vertex_alpha and not layout.masked and layout.motion) or layout.smoke:
        state = state | {"glueFlags2": "0x0"}
    if layout.godray:
        state = state | {"glueFlags": "0x10000006", "glueFlags2": "0x2", "rasterizerFlags": "0x6"}
    if layout.entity_tint:
        state = state | {"depthStencilFlags": "0x0", "samplers": "0x50300", "features": "0xFBA63181"}
    if layout.crosshair:
        state = state | {"depthStencilFlags": "0x17"}
        if data.get("rasterizerFlags") == "0x2":
            state = state | {"glueFlags": "0x10000082", "rasterizerFlags": "0x2"}
    if any(data.get(key) != value for key, value in state.items()):
        return None
    textures = data.get("$textures")
    if isinstance(textures, dict) and textures.keys() == layout.roles.keys():
        return layout if data.get("$textureTypes") == layout.roles else None
    return None


def unlit_trans_constants(source, layout):
    if len(source) != 224:
        raise ValueError("Expected the original 224-byte unlit card Uber.")
    target = bytearray(544)
    used = [(old, new, count) for old, new, count in FLOAT_FIELDS if old != 172]
    if layout.masked or layout.animated:
        used.append((0, 0, 6))
    if layout.smoke:
        used.append((24, 24, 6))
    if layout.godray:
        used.extend(((116, 116, 3), (144, 240, 2)))
    if layout.fog:
        used.append((88, 88, 1))
    if layout.emissive_masked:
        used.append((160, 372, 3))
    if layout.crosshair:
        if struct.unpack_from("<f", source, 88)[0] != 1 or struct.unpack_from("<f", source, 128)[0] < 0:
            raise ValueError("Unsupported TF|2 crosshair fog scale or emissive alpha mode.")
        used.extend(((160, 372, 3), (176, 208, 1)))
    if layout.scene_panel:
        # Color = scene + mask * (surface - scene), and the mask of a running panel is 0. The opacity is that mask.
        used = [row for row in used if row[0] != 108]
    for old, new, count in used:
        if not all(map(math.isfinite, struct.unpack_from(f"<{count}f", source, old))):
            raise ValueError("Unlit card Uber contains non-finite shader inputs.")
        target[new : new + count * 4] = source[old : old + count * 4]
    if layout.motion:
        (responsive,) = struct.unpack_from("<I", source, 188)
        if responsive >= 1 << 15:
            raise ValueError("Unlit card responsive bits exceed the motion field.")
        target[220:224] = source[188:192]
    return bytes(target)


def unlit_wrapper(folder, layout):
    flags = []
    if not layout.fog:
        flags.append("RESOURCE_UNLIT_NO_FOG")
    if layout.motion:
        flags.append("RESOURCE_UNLIT_MOTION")
    if layout.masked:
        flags.append("RESOURCE_UNLIT_MASK")
    if layout.animated:
        flags.append("RESOURCE_UNLIT_ANIMATED")
    if layout.additive:
        flags.append("RESOURCE_UNLIT_ADDITIVE")
    if layout.vertex_alpha:
        flags.append("RESOURCE_UNLIT_VERTEX_ALPHA")
    if layout.vertex_tint:
        flags.append("RESOURCE_UNLIT_VERTEX_TINT")
    if layout.entity_tint:
        flags.append("RESOURCE_UNLIT_ENTITY_TINT")
    if layout.smoke:
        flags.append("RESOURCE_UNLIT_SMOKE")
    if layout.godray:
        flags.append("RESOURCE_UNLIT_GODRAY")
    if layout.emissive_masked:
        flags.append("RESOURCE_UNLIT_EMISSIVE_MASKED")
    if layout.focus_alpha_only:
        flags.append("RESOURCE_UNLIT_FOCUS_ALPHA_ONLY")
    if layout.crosshair:
        flags.append("RESOURCE_UNLIT_CROSSHAIR")
    defines = "".join(f"#define {flag} 1\n" for flag in flags).encode("ascii")
    pixel = compile_hlsl(HERE / "skinned-unlit-translucent-ps.hlsl", "ps_5_0", preamble=defines)
    vertex = compile_hlsl(HERE / "skinned-unlit-translucent-vs.hlsl", "vs_5_0", preamble=defines)
    instance_vertex = compile_variant(
        HERE / "skinned-unlit-translucent-vs.hlsl", "vs_5_0", preamble=defines
    )
    instance_pixel = compile_variant(
        HERE / "skinned-unlit-translucent-ps.hlsl", "ps_5_0", preamble=defines
    )
    digest = shader_identity(pixel, vertex, instance_pixel, instance_vertex)
    guid, ps, vs = (
        int.from_bytes(sha256(f"resource:sknp:unlit-card:{digest}:{stage}".encode()).digest()[:8], "little")
        for stage in ("set", "pixel", "vertex")
    )
    # TEXCOORD0.xy and SV_Position, plus the optional world position and previous clip outputs.
    interface_word = (
        0x02000001 | (0x0000030000000000 if layout.fog else 0) | (0x0004000000000000 if layout.motion else 0)
    )
    if layout.vertex_alpha:
        interface_word |= 0x0000004000000000
    if layout.godray:
        interface_word |= 0x100
    vertex_flags = 0x02005212 if layout.godray else 0x02005012 if layout.vertex_alpha else 0x02005002
    pixel_stage, vertex_stage = color_stages(
        pixel, vertex, instance_pixel, instance_vertex, vertex_flags, interface_word, blended=True
    )
    pixel_slots = 9 if layout.smoke else 8 if layout.masked else max(map(int, layout.roles)) + 1
    header = b"MSW\x03\x01" + struct.pack("<QQHHHBBII", ps, vs, pixel_slots, 0, 3, 0, 0, 37, 37 + len(pixel_stage))
    path = folder / f"0x{guid:016X}.msw"
    path.write_bytes(header + pixel_stage + vertex_stage)
    return path


def import_unlit_trans_skn(data, source_json, root, destination, package_name, material_name):
    layout = unlit_trans_profile(data)
    if layout is None:
        raise ValueError("The TF|2 material does not match a supported unlit card.")
    material_shader(root, data, layout.shader)
    constants = unlit_trans_constants(source_json.with_suffix(".uber").read_bytes(), layout)
    remap = {"13": "7", "14": "8"}
    textures = {
        remap.get(slot, slot): (root / route.replace("\\", "/")).with_suffix(".dds").resolve()
        for slot, route in data["$textures"].items()
    }
    if any(not texture.is_relative_to(root) for texture in textures.values()):
        raise ValueError("An unlit card texture escapes the original export folder.")
    roles = {remap.get(slot, slot): role for slot, role in layout.roles.items()}
    blend = TARGET_ADDITIVE_BLEND if layout.additive else TARGET_BLEND
    if layout.crosshair:
        blend = [*TARGET_BLEND[:3], "0xF0000000", *TARGET_BLEND[4:]]
    material = SOURCE_STATE | {
        "shaderType": "sknp",
        "features": "0x1F5A92BD",
        "blendStates": blend,
        "glueFlags": data["glueFlags"],
        "glueFlags2": data["glueFlags2"],
        "samplers": data["samplers"],
        "rasterizerFlags": data["rasterizerFlags"],
        "depthStencilFlags": data["depthStencilFlags"],
        "width": 0,
        "height": 0,
        "depth": 0,
        "$textures": roles,
        "$textureTypes": roles,
        "surfaceProp": data["surfaceProp"],
        "surfaceProp2": data.get("surfaceProp2", ""),
    }
    if layout.scene_panel:
        # The source draws a copy of the scene as an opaque surface, which hides what is behind the glass: a cockpit keeps
        # its hatch closed there. The blended glass leaves the scene itself in place, so it must hide the same things by
        # its depth: it draws with the opaque surfaces and before the rest of its model (studio_skins.draw_first).
        opaque = int(SOURCE_STATE["glueFlags"], 16) & ~TRANSLUCENT_PASS
        material |= {"glueFlags": f"0x{opaque:08X}", "samplers": SHARED_STATE["samplers"]}
    with TemporaryDirectory() as temp:
        wrapper = unlit_wrapper(Path(temp), layout)
        return save_project(destination, package_name, material_name, material, constants, wrapper, textures)
