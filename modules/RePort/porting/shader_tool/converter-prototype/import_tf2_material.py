"""Convert supported TF|2 materials using original local exports only."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[5] / 'foundation/scripts'))
import rut_job_log  # noqa: E402

import dds_header
from import_impact_wld import ROUTE as IMPACT_WLD_ROUTE, profile as impact_wld_profile, import_impact_wld
from skinned_frame_policy import owner_frame

from dataclasses import dataclass, replace
import json
import math
from pathlib import Path, PurePosixPath
import struct
from rut_scratch import TemporaryDirectory

from convert_shader import (
    DEPTH_CONTRACT,
    SKIN_DEPTH_CONTRACT,
    SKIN_VSM_CONTRACT,
    VSM_CONTRACT,
    compile_particle_pixel,
    compile_particle_vertex,
    convert_depth,
    convert_unlit,
)
from material_creator import save_project
from import_animated_spline_vmt import (
    ANIMATED_SPLINE_ROUTES,
    animated_spline_route,
    muzzle_profile,
    save_animated_project,
)
from import_animated_billboard_vmt import ANIMATED_BILLBOARD_ROUTES, animated_billboard_route
from import_basic_vmt import BASIC_SHADERS, BASIC_VMT_ROUTES, basic_profile, import_basic_vmt
from import_layered_skn import import_layered_skn, layered_profile
from import_unlit_trans_skn import UNLIT_LAYOUTS as UNLIT_TRANS_LAYOUTS, import_unlit_trans_skn, scene_panel_profile, unlit_trans_profile
from import_unlit_skn import LAYOUTS as UNLIT_LAYOUTS, import_unlit_skn, unlit_profile
from import_unlit_fix import LAYOUTS as UNLIT_FIX_LAYOUTS, import_unlit_fix, unlit_fix_profile
from import_holo_skn import HOLO_LAYOUTS, holo_profile, import_holo_skn, FIX_FLAME, FLOAT_HOLO_ROUTE
from import_cut_color_skn import (
    CUT_LAYOUTS,
    cut_color_profile,
    import_cut_color_skn,
    FLOAT_CUT_ROUTE,
    float_cut_profile,
)
from import_cut_depth_skn import cut_depth_profile, import_cut_depth_skn
from import_cut_depth_wld import ROUTE as WLD_CUT_DEPTH_ROUTE, cut_depth_wld_profile, import_cut_depth_wld
from import_cut_color_wld import ROUTE as WLD_CUT_COLOR_ROUTE, cut_color_wld_profile, import_cut_color_wld
from import_float_rgdc import ROUTE as FIX_FLOAT_RGDC_ROUTE, import_float_rgdc, recognizes_float_rgdc
from import_projected_decal import ROUTE as WLD_PROJECTED_ROUTE, import_projected_decal, recognizes_projected_decal
from import_detail_skn import DETAIL_LAYOUTS, choose_detail_skn_layout, import_detail_skn
from import_opaque_fix import (
    AO_CAVITY,
    AO_EMISSIVE,
    AO_ENTITY_EMISSIVE,
    AO_ONLY,
    EMISSIVE,
    FOUR_MAP,
    PLAIN_EMISSIVE,
    SEVEN_MAP,
    SEVEN_MAP_ENTITY,
    import_opaque_fix,
    select_fix_layout,
)
from import_opaque_skn import SKIN_LAYOUTS, choose_skin_layout, import_opaque_skn
from import_spline_vmt import (
    SPLINE_VMT_ROUTES,
    basic_spline_profile,
    import_spline_vmt,
    original_texture,
    spline_profile,
    vtf_to_dds,
)
from import_refract_vmt import REFRACT_VMT_ROUTES, import_refract_vmt, refract_profile
from particle_vmt import (
    base_texture_reference,
    card_channels,
    drawn_as,
    parse_spritecard,
    read_particle_vmt,
    texture_transform,
)
from import_skinned_decal import SKINNED_DECAL_ROUTES, SKNP_ROUTE, import_skinned_decal, recognizes_skinned_decal
from import_translucent_skn import import_translucent_skn, translucent_profile, FLOAT_TRANSLUCENT_ROUTE
from import_wld_decal import import_wld_decal, recognizes_wld_decal
from import_compatible_wld import ROUTE as WLD_COMPATIBLE_ROUTE, compatible_world_profile, import_compatible_world
from import_compatible_fix import ROUTE as FIX_COMPATIBLE_ROUTE, compatible_fix_profile, import_compatible_fix
from import_uifix import LAYOUTS as UIFIX_LAYOUTS, uifix_profile, import_uifix
from shader_contract import (
    material_shader,
    analyze,
    pass_features,
    contract_digest,
    shader_contract,
    verified_shaderset,
    guid_value,
)
from shader_identity import shader_identity
from windows_shader_compiler import compile_hlsl
from write_shaderset import write_shaderset

HERE = Path(__file__).resolve().parent
SOURCE_LAYOUT = "ac6f284f1637894cbbab21bf452c2111b707802f17abbce17899556f75740084"
SOURCE_SHADERSET = 0x4BE06814653C1AB1
SOURCE_WRAPPER = "uberUnlitVcoltVcolaAddSamp2_gen.msw"
DEPTH_SOURCE_SHADERSET = 0xFB00002C768B9C0F
DEPTH_SOURCE_CONSTANTS = "f9d13b0c8c4b4e575a093a9c3712464332d16e6dced849285628e330692fa9f3"
COMPANIONS = (
    "$depthShadowMaterial",
    "$depthPrepassMaterial",
    "$depthVSMMaterial",
    "$depthShadowTightMaterial",
    "$colpassMaterial",
    "$textureAnimation",
)


def _converter_layouts():
    """Every admitted layout table owned by the loaded material converters."""
    import sys

    folder = Path(__file__).resolve().parent
    seen = set()
    for module in list(sys.modules.values()):
        source = getattr(module, "__file__", None)
        if not source or Path(source).resolve().parent != folder:
            continue
        for table in vars(module).values():
            if not isinstance(table, (tuple, list, dict)) or id(table) in seen:
                continue
            seen.add(id(table))
            for layout in table.values() if isinstance(table, dict) else table:
                if hasattr(layout, "guid") and hasattr(layout, "roles"):
                    yield layout


def layout_slot_roles(data):
    """Export slot roles of the converter layout that owns this shaderSet and slot set.

    Returns None when no layout, or more than one distinct role contract, fits.
    """
    source = guid_value(data.get("shaderSet"))
    slots = set((data.get("$textures") or {}).keys())
    if source is None or not slots:
        return None
    found = set()
    for layout in _converter_layouts():
        if guid_value(layout.guid) != source:
            continue
        roles = layout.roles
        if not isinstance(roles, dict):
            continue
        # Roles are keyed by source slot, or by shader target through layout.slots.
        mapping = getattr(layout, "slots", None)
        if set(roles) != slots and isinstance(mapping, dict) and set(mapping.values()) <= set(roles):
            roles = {slot: roles[target] for slot, target in mapping.items()}
        if set(roles) == slots:
            found.add(tuple(sorted(roles.items())))
    return dict(found.pop()) if len(found) == 1 else None


def find_export_root(path):
    for parent in path.parents:
        if (parent / "material").is_dir() and (parent / "shaderset").is_dir():
            return parent
    raise ValueError("Keep the exported material, shaderset, and texture folders together.")


@rut_job_log.tracked('texture', name=1, note=lambda path, *a, **k: rut_job_log.dds(path))
def source_texture(root, route):
    if not isinstance(route, str):
        raise ValueError("Expected an exported TF|2 texture path.")
    relative = Path(route.replace("\\", "/"))
    if relative.suffix.lower() != ".rpak":
        raise ValueError("Expected a texture reference ending in .rpak.")
    texture = (root / relative).with_suffix(".dds").resolve()
    if not texture.is_relative_to(root):
        raise ValueError("Texture reference escapes the source export folder.")
    validate_particle_texture(texture)
    return texture


def validate_particle_texture(texture):
    info = dds_header.read(texture)
    if not info.single_2d or info.format != 72:
        raise ValueError("This GEN rule requires a single-layer BC1 sRGB 2D DDS.")


def build_constants(source):
    if len(source) != 224:
        raise ValueError("The supported TF|2 material has a 224-byte UBER buffer.")
    return build_ptcu_constants(struct.unpack_from("<4f", source, 96))


def build_ptcu_constants(tint):
    if (
        len(tint) != 4
        or not all(math.isfinite(value) and 0 <= value <= 3.4028234663852886e38 for value in tint)
        or tint[3] > 1
    ):
        raise ValueError("Expected finite nonnegative float32 tint and normalized alpha.")
    result = bytearray(128)
    struct.pack_into("<f", result, 36, 1.0)
    struct.pack_into("<2f", result, 48, 1.0, 1.0)
    struct.pack_into("<4f", result, 80, *tint)
    return bytes(result)


def target_material(source):
    # PTCU state for the verified additive particle output convention.
    return {
        "shaderType": "ptcu",
        "width": 0,
        "height": 0,
        "depth": 0,
        "glueFlags": "0x86",
        "glueFlags2": "0x0",
        "blendStates": ["0xF0138086", "0x138286", "0xF0008286", "0x0", "0xF0138086", "0x0", "0x0", "0x0"],
        "blendStateMask": "0x7",
        "depthStencilFlags": "0x7",
        "rasterizerFlags": "0x2",
        "uberBufferFlags": "0x4",
        "features": "0x75C8DF6F",
        "samplers": "0x1D02",
        "surfaceProp": source.get("surfaceProp", "default"),
        "surfaceProp2": source.get("surfaceProp2", ""),
        "$textures": {"0": "albedo"},
        "$textureTypes": {"0": "albedoTexture"},
        **dict.fromkeys(COMPANIONS, "0x0"),
    }


def create_particle_material(texture, destination, package_name, material_name, *, tint, fog="height", clip=False):
    validate_particle_texture(texture)
    constants = build_ptcu_constants(tint)
    pixel = compile_particle_pixel(fog)
    vertex = compile_particle_vertex(clip)
    identity = f"authored-ptcu:{fog}:{int(clip)}:{shader_identity(pixel, vertex)}"
    with TemporaryDirectory() as temp:
        wrapper = write_shaderset(Path(temp), identity, pixel, vertex)
        return save_project(
            destination, package_name, material_name, target_material({}), constants, wrapper, {"0": texture}
        )


CARD_ROUTE = ("SpriteCard VMT", "PTCU", "Additive billboard with vertex fog")
CARD_NO_Z_ROUTE = ("SpriteCard VMT", "PTCU", "Additive billboard with vertex fog and no depth test")
CARD_DEPTH_ROUTE = ("SpriteCard VMT", "PTCU", "Additive billboard with vertex fog and depth feather")
CARD_UNFOGGED_ROUTE = ("SpriteCard VMT", "PTCU", "Unfogged additive billboard with no depth test")
CARD_UNFOGGED_Z_ROUTE = ("SpriteCard VMT", "PTCU", "Unfogged additive billboard with depth test")
CARD_ALPHA_ROUTE = ("SpriteCard VMT", "PTCU", "Translucent billboard with vertex fog")
CARD_ALPHA_NO_Z = ("SpriteCard VMT", "PTCU", "Translucent billboard with vertex fog and no depth test")
CARD_ALPHA_UNFOGGED_NO_Z = ("SpriteCard VMT", "PTCU", "Unfogged translucent billboard with no depth test")
CARD_ALPHA_DEPTH_ROUTE = ("SpriteCard VMT", "PTCU", "Translucent billboard with vertex fog and depth feather")
CARD_ALPHA_RED_ROUTE = ("SpriteCard VMT", "PTCU", "Translucent billboard with opacity from red and no depth test")
CARD_RAMP_ALPHA = ("SpriteCard VMT", "PTCU", "Unfogged translucent billboard with color ramp")
CARD_RAMP_FOG_ALPHA = ("SpriteCard VMT", "PTCU", "Translucent billboard with color ramp and vertex fog")
CARD_RAMP_FOG_ALPHA_DEPTH = ("SpriteCard VMT", "PTCU", "Translucent billboard with color ramp and depth feather")
CARD_RAMP_ADD = ("SpriteCard VMT", "PTCU", "Additive billboard with color ramp")
CARD_RAMP_DEPTH = ("SpriteCard VMT", "PTCU", "Additive billboard with color ramp and depth feather")
CARD_ALPHA_ROUTES = (
    CARD_ALPHA_ROUTE,
    CARD_ALPHA_DEPTH_ROUTE,
    CARD_ALPHA_RED_ROUTE,
    CARD_RAMP_ALPHA,
    CARD_RAMP_FOG_ALPHA,
    CARD_RAMP_FOG_ALPHA_DEPTH,
    CARD_ALPHA_NO_Z,
    CARD_ALPHA_UNFOGGED_NO_Z,
)
CARD_NO_FOG_ROUTES = (CARD_UNFOGGED_ROUTE, CARD_UNFOGGED_Z_ROUTE, CARD_RAMP_ALPHA, CARD_ALPHA_UNFOGGED_NO_Z)
CARD_DEPTH_ROUTES = (CARD_DEPTH_ROUTE, CARD_ALPHA_DEPTH_ROUTE, CARD_RAMP_DEPTH, CARD_RAMP_FOG_ALPHA_DEPTH)
CARD_NO_DOF_ROUTES = {
    route: (route[0], route[1], f"{route[2]}, DOF and TSAA disabled")
    for route in (
        CARD_ROUTE,
        CARD_NO_Z_ROUTE,
        CARD_DEPTH_ROUTE,
        CARD_ALPHA_DEPTH_ROUTE,
        CARD_ALPHA_ROUTE,
        CARD_RAMP_FOG_ALPHA_DEPTH,
    )
}
CARD_OVERLAY_ROUTES = {
    route: (route[0], route[1], f"{route[2]}, no depth test")
    for route in (
        CARD_DEPTH_ROUTE,
        CARD_ALPHA_DEPTH_ROUTE,
        CARD_RAMP_ALPHA,
        CARD_RAMP_FOG_ALPHA,
        CARD_RAMP_FOG_ALPHA_DEPTH,
        CARD_RAMP_ADD,
        CARD_RAMP_DEPTH,
    )
}
CARD_SUPPRESSED_FOG_ROUTES = {
    CARD_ROUTE: ("SpriteCard VMT", "PTCU", "Additive billboard with fog disabled"),
    CARD_NO_Z_ROUTE: ("SpriteCard VMT", "PTCU", "Additive billboard with fog and depth test disabled"),
}
CARD_ALPHA_BLEND = ["0xF0138286", "0xF0138286", "0xF0008286", "0xF0000000", "0xF0138286", "0x0", "0x80500002", "0x0"]


@dataclass(frozen=True)
class BillboardProfile:
    reference: PurePosixPath
    route: tuple[str, str, str]
    brightness: float = 1
    feather: float = 0
    fade_start: float = 10
    fade_end: float = 20
    ramp: PurePosixPath | None = None
    min_size: float = 0
    max_size: float = 20
    add_self: float = 0
    no_dof: bool = False
    suppress_fog: bool = False
    responsive_motion: bool = False
    motion_threshold: float = 0.01
    motion_ramp: float = 10
    motion_mode: int = 0x4000
    blend_frames: bool = True
    cutoff: float = 0.001
    fog_amount: float = 1
    ignore_z: bool = False
    color_from_alpha: bool = False
    alpha_from_red: bool = False
    dof_scale: float = 1
    dof_threshold: float = 1
    transform: tuple[tuple[float, ...], tuple[float, float]] | None = None

    @property
    def display_route(self):
        if self.ignore_z and self.route in CARD_OVERLAY_ROUTES:
            return CARD_OVERLAY_ROUTES[self.route]
        if self.suppress_fog:
            return CARD_SUPPRESSED_FOG_ROUTES.get(self.route, self.route)
        return CARD_NO_DOF_ROUTES.get(self.route, self.route) if self.no_dof else self.route


def card_route(*, additive, ramp, depth, ignore_z, fog, alpha_from_red):
    """The label of a combination of switches. The switches themselves are in the profile."""
    if ramp:
        if additive:
            return CARD_RAMP_DEPTH if depth else CARD_RAMP_ADD
        return CARD_RAMP_FOG_ALPHA_DEPTH if depth else CARD_RAMP_FOG_ALPHA if fog else CARD_RAMP_ALPHA
    if depth:
        return CARD_DEPTH_ROUTE if additive else CARD_ALPHA_DEPTH_ROUTE
    if additive:
        if ignore_z:
            return CARD_NO_Z_ROUTE if fog else CARD_UNFOGGED_ROUTE
        return CARD_ROUTE if fog else CARD_UNFOGGED_Z_ROUTE
    if ignore_z:
        return CARD_ALPHA_RED_ROUTE if alpha_from_red else CARD_ALPHA_NO_Z if fog else CARD_ALPHA_UNFOGGED_NO_Z
    return CARD_ALPHA_ROUTE


def billboard_profile(vmt, parsed=None):
    """Read every SpriteCard setting by itself: each switch has its own effect, in any combination with the others."""
    reference, options = parsed if parsed is not None else parse_spritecard(vmt)
    options = options.copy()

    def flag(key, default="0"):
        value = options.pop(key, default)
        if value not in ("0", "1"):
            raise ValueError(f"SpriteCard {key} must be 0 or 1.")
        return value == "1"

    def number(key, default, low=0.0, high=math.inf):
        value = float(options.pop(key, default))
        if not math.isfinite(value) or not low <= value <= high:
            raise ValueError(f"SpriteCard {key} is out of range.")
        return value

    if flag("$splinetype"):
        raise ValueError("A SpriteCard billboard has no spline.")
    no_dof, no_tsaa = flag("$disabledof"), flag("$disabletsaa")
    if flag("$nodoftsaa"):
        no_dof = no_tsaa = True
    if no_dof != no_tsaa:
        raise ValueError("This SpriteCard route requires DOF and TSAA to be disabled together.")
    responsive, fully = flag("$tsaaresponsive"), flag("$tsaafullyresponsive")
    motion_threshold = number("$tsaamotionalphathreshold", ".1", high=1)
    motion_ramp = number("$tsaamotionalpharamp", "1")
    # The renderer always gives the particle's colour and alpha and draws both sides, so these say what already happens.
    # Every output is multiplied by alpha.
    for key in ("$vertexcolor", "$vertexalpha", "$nocull", "$muloutputbyalpha", "$no_fullbright"):
        if not flag(key, "1"):
            raise ValueError(f"SpriteCard {key} 0 has no conversion.")
    flag("$translucent")  # A card that is not additive blends by alpha with or without it.
    additive, ignore_z, alpha_from_red = flag("$additive"), flag("$ignorez"), flag("$texalphafromcolor")
    suppress_fog, fog = flag("$nofog"), number("$vertexfogamount", "0", high=1)
    depth = number("$depthblend", "0") != 0  # a switch: the distance is $depthblendscale
    distance = number("$depthblendscale", "20")
    if depth and not distance:
        raise ValueError("SpriteCard $depthblendscale must be above 0.")
    fade_start, fade_end = number("$startfadesize", "10"), number("$endfadesize", "20")
    min_size, max_size = number("$minsize", "0"), number("$maxsize", "20")
    if fade_start >= fade_end or min_size > max_size:
        raise ValueError("A SpriteCard size range ends before it starts.")
    ramp, transform = options.pop("$ramptexture", None), options.pop("$basetexturetransform", None)
    profile = BillboardProfile(
        reference,
        card_route(
            additive=additive,
            ramp=ramp is not None,
            depth=depth,
            ignore_z=ignore_z,
            fog=fog > 0,
            alpha_from_red=alpha_from_red,
        ),
        brightness=number("$overbrightfactor", "1"),
        feather=1 / distance if depth else 0,
        fade_start=fade_start,
        fade_end=fade_end,
        ramp=base_texture_reference(ramp) if ramp is not None else None,
        min_size=min_size,
        max_size=max_size,
        add_self=number("$addself", "0"),
        no_dof=no_dof,
        suppress_fog=suppress_fog,
        responsive_motion=responsive or fully,
        motion_threshold=motion_threshold,
        motion_ramp=motion_ramp,
        motion_mode=(0x2000 if responsive else 0) | (0x4000 if fully else 0),
        blend_frames=flag("$blendframes", "1"),
        cutoff=number("$alphatestreference", ".001", high=1),
        fog_amount=fog,
        ignore_z=ignore_z,
        color_from_alpha=flag("$texcolorfromalpha"),
        alpha_from_red=alpha_from_red,
        dof_scale=number("$dofopacityscaler", "1"),
        dof_threshold=number("$dofopacityscalerthreshold", "1"),
        transform=texture_transform(transform) if transform is not None else None,
    )
    if options:
        raise ValueError("Unsupported SpriteCard settings: " + ", ".join(sorted(options)) + ".")
    return profile


def billboard_uber(profile):
    route = profile.route
    buffer = bytearray(128)
    fog = profile.fog_amount if not profile.suppress_fog and route not in CARD_NO_FOG_ROUTES else 0
    fog_color = int(route in CARD_ALPHA_ROUTES)
    struct.pack_into(
        "<8f",
        buffer,
        0,
        profile.min_size,
        profile.max_size,
        profile.fade_start,
        profile.fade_end,
        99600,
        0.0025,
        fog,
        fog_color,
    )
    struct.pack_into("<3fI", buffer, 32, profile.feather, profile.brightness, profile.add_self, 0xFFFFFFFF)
    struct.pack_into("<2f2I", buffer, 48, profile.dof_scale, profile.dof_threshold, 0xFFFFFFFF, 0xFFFFFFFF)
    struct.pack_into("<4f", buffer, 64, profile.cutoff, 0.9, 10, 0)
    if profile.responsive_motion:
        struct.pack_into("<2fI", buffer, 68, profile.motion_threshold, profile.motion_ramp, profile.motion_mode)
    for offset in (88, 112):
        struct.pack_into("<f", buffer, offset, -0.0)
    if profile.transform is not None:
        struct.pack_into("<6f", buffer, 80, *profile.transform[0], *profile.transform[1])
    return bytes(buffer)


def import_billboard_vmt(source, destination, package_name, material_name, profile, *, animation=False):
    route = profile.route
    texture = original_texture(source, profile.reference)
    from particle_atlas_sheet import has_sheet, convert_sheet, shader_preamble

    original = texture.read_bytes()
    atlas_rects = ()
    if has_sheet(original):
        image, txan, atlas_rects = convert_sheet(original, name=texture)
        animation = True
    else:
        image = vtf_to_dds(original, name=texture)
    alpha = route in CARD_ALPHA_ROUTES
    depth = route in CARD_DEPTH_ROUTES
    no_fog = route in CARD_NO_FOG_ROUTES and not profile.responsive_motion  # the motion layout has fog
    intensity_only = struct.unpack_from('<I', original, 52)[0] == 8  # A8: the only channel is alpha, kept in red
    options = {
        "DEPTH_FEATHER": depth,
        "NO_FOG": no_fog,
        "TRANSLUCENT": alpha,
        "ALPHA_FROM_RED": profile.alpha_from_red,
        "COLOR_RAMP": profile.ramp is not None,
        "RAMP_ADDSELF": bool(profile.add_self),
        "UV_TRANSFORM": profile.transform is not None,
        "NO_DOF": profile.no_dof,
        "MOTION": profile.responsive_motion,
        "NO_FRAME_BLEND": not profile.blend_frames,
        **card_channels(profile.color_from_alpha, intensity_only, profile.ramp is not None),
    }
    preamble = "".join(f"#define RESOURCE_SPRITE_{name} 1\n" for name, active in options.items() if active).encode(
        "ascii"
    )
    if atlas_rects:
        preamble += shader_preamble(atlas_rects)
    varyings = 0x0000400472000011 if no_fog else 0x0000404472000011
    if profile.responsive_motion:
        varyings = 0x0000444472000011
    pixel = compile_hlsl(HERE / "sprite-card-pixel.hlsl", "ps_5_0", preamble=preamble)
    vertex = compile_hlsl(HERE / "sprite-card-vertex.hlsl", "vs_5_0", preamble=preamble)
    identity = f"particle-vmt-billboard:{shader_identity(pixel, vertex)}"
    state = target_material({}) | {
        "glueFlags": f"0x{0x8082 | (0 if alpha else 4) | (0x20000 if depth else 0):X}",
        "blendStateMask": "0xB" if depth else "0x7",
        "depthStencilFlags": "0x0" if profile.ignore_z else "0x7",
    }
    if alpha:
        state["blendStates"] = list(CARD_ALPHA_BLEND)  # copied: patched below for responsive motion
    if profile.responsive_motion:
        state["blendStates"][1] = "0xF0138286"
    with TemporaryDirectory(prefix="resource-billboard-") as temp:
        folder = Path(temp)
        dds = folder / "original.dds"
        dds.write_bytes(image)
        from batch_work_cache import made_dds

        made_dds(dds, 'vtf sheet' if atlas_rects else 'vtf', original)
        textures = {"0": dds}
        if profile.ramp is not None:
            ramp = folder / "ramp.dds"
            ramp.write_bytes(vtf_to_dds(original_texture(source, profile.ramp).read_bytes()))
            made_dds(ramp, 'vtf', original_texture(source, profile.ramp).read_bytes())
            textures["1"] = ramp
            state["$textures"]["1"] = "ramp"
            state["$textureTypes"]["1"] = "colorRampTexture"
            self_blend_state = profile.add_self and not profile.responsive_motion
            state.update(
                samplers="0xD02" if self_blend_state else "0x502",
                features="0xCB4CB220" if self_blend_state else "0xC3898BC5",
            )
        wrapper = write_shaderset(
            folder, identity, pixel, vertex, particle_varyings=varyings, particle_textures=len(textures)
        )
        if animation:
            return save_animated_project(
                destination, package_name, material_name, state, billboard_uber(profile), wrapper, textures, txan
            )
        return save_project(destination, package_name, material_name, state, billboard_uber(profile), wrapper, textures)


def import_depth(data, source_json, destination, package_name, material_name):
    state = data.get("glueFlags"), data.get("rasterizerFlags")
    skinned = data["shaderType"] == "skn"
    vsm = bool(int(str(data["blendStates"][0]), 0) >> 28)
    if skinned:
        contract, filename = (
            (SKIN_VSM_CONTRACT, "uberDepthVsm_skn.msw") if vsm else (SKIN_DEPTH_CONTRACT, "uberDepth_skn.msw")
        )
    else:
        contract, filename = (VSM_CONTRACT, "uberDepthVsm_fix.msw") if vsm else (DEPTH_CONTRACT, "uberDepth_fix.msw")
    blend = [int(str(word), 0) for word in data["blendStates"]]
    guid = int(str(data["shaderSet"]), 0)
    if (
        not all(0 <= int(str(word), 0) < 1 << 32 for word in state)
        or data.get("$textures") != {}
        or data.get("$textureTypes") != {}
        or any(data.get(key, "0x0") != "0x0" for key in COMPANIONS)
        or data.get("depthStencilFlags") != "0x17"
        or data.get("blendStateMask") != "0x4"
        or len(blend) not in (4, 8)
        or any(not 0 <= word < 1 << 32 for word in blend)
    ):
        raise ValueError("The source does not match a supported textureless depth material.")
    source_buffer = source_json.with_suffix(".uber").read_bytes()
    if len(source_buffer) != 224:
        raise ValueError("The source depth material has an unsupported constants layout.")
    root = find_export_root(source_json)
    wrapper = material_shader(root, data, filename)[0]
    target = {
        "shaderType": "sknp" if skinned else "rgdp",
        "width": 0,
        "height": 0,
        "depth": 0,
        "glueFlags": state[0],
        "glueFlags2": "0x100000",
        "blendStates": ["0xF0000000" if vsm else "0x0"] * 8,
        "blendStateMask": "0x4",
        "depthStencilFlags": "0x17",
        "rasterizerFlags": state[1],
        "uberBufferFlags": "0x0",
        "features": "0x599E71A8",
        "samplers": "0x300",
        "surfaceProp": data.get("surfaceProp", "default"),
        "surfaceProp2": data.get("surfaceProp2", ""),
        "$textures": {},
        "$textureTypes": {},
        **dict.fromkeys(COMPANIONS, "0x0"),
    }
    with TemporaryDirectory() as temp:
        output = convert_depth(
            wrapper, contract_digest(shader_contract(wrapper)), skinned=skinned, vsm=vsm, output=Path(temp) / "shaders"
        )
        report = json.loads((output / "conversion.json").read_bytes())
        (variant,) = report["variants"]
        # These rigid depth programs do not read material b0.
        return save_project(
            destination, package_name, material_name, target, bytes(544), output / variant["shaderset"], {}
        )


FIX_COLOR_ROUTES = {
    FOUR_MAP.guid: ("FIX", "RGDP", "Four-map opaque color"),
    "0xbf4e3e6a0337a5d3": ("FIX", "RGDP", "Rigid vertex AO color"),
    "0x0a2918ce4232896d": ("FIX", "RGDP", "Rigid vertex tint color"),
    SEVEN_MAP.guid: ("FIX", "RGDP", "Seven-map opaque emissive and AO/cavity color"),
    AO_CAVITY.guid: ("FIX", "RGDP", "Opaque color with AO and cavity"),
    EMISSIVE.guid: ("FIX", "RGDP", "Opaque color with entity-tinted emissive"),
    PLAIN_EMISSIVE.guid: ("FIX", "RGDP", "Opaque color with emissive"),
    SEVEN_MAP_ENTITY.guid: ("FIX", "RGDP", "Opaque color with AO, cavity and entity-tinted emissive"),
    AO_ONLY.guid: ("FIX", "RGDP", "Opaque color with AO"),
    AO_EMISSIVE.guid: ("FIX", "RGDP", "Opaque color with AO and emissive"),
    AO_ENTITY_EMISSIVE.guid: ("FIX", "RGDP", "Opaque color with AO and entity-tinted emissive"),
}
SKN_COLOR_ROUTES = {layout.guid: ("SKN", "SKNP", layout.label) for layout in SKIN_LAYOUTS}
SKN_DETAIL_ROUTES = {guid: ("SKN", "SKNP", layout.label) for guid, layout in DETAIL_LAYOUTS.items()}
SKN_TRANSLUCENT_ROUTES = {
    True: ("SKN", "SKNP", "Translucent color with opacity map"),
    False: ("SKN", "SKNP", "Translucent color"),
}
SKN_LAYERED_ROUTE = ("SKN", "SKNP", "Layered translucent glass")
SKN_ADDITIVE_ROUTE = ("SKN", "SKNP", "Additive lit color")
SKN_UNLIT_TRANS_ROUTES = {layout.guid: ("SKN", "SKNP", layout.label) for layout in UNLIT_TRANS_LAYOUTS}
SKN_UNLIT_ROUTES = {layout.guid: ("SKN", "SKNP", layout.label) for layout in UNLIT_LAYOUTS}
SKN_HOLO_ROUTES = {layout.guid: ("SKN", "SKNP", layout.label) for layout in HOLO_LAYOUTS}
SKN_CUT_COLOR_ROUTES = {layout.guid: ("SKN", "SKNP", layout.label) for layout in CUT_LAYOUTS}
SKN_CUT_DEPTH_ROUTE = ("SKN", "SKNP", "Alpha-cut depth, shadow and VSM")
FIX_TWO_SIDED_ROUTE = ("FIX", "RGDP", "Two-sided opaque color")
FIX_COLPASS_ROUTE = ("FIX", "RGDP", "Opaque equal-depth color companions")
WLD_DECAL_ROUTE = ("WLD", "WLDU", "Opacity-mapped world decal (Blood1 layout)")
REFLECTED_SKIN = ('SKN', 'SKNP', 'Opaque skin from shader bindings')
REFLECTED_FIX = ('FIX', 'RGDC', 'Rigid surface from shader bindings')


def depth_route(family):
    target = 'SKNP' if family == 'skn' else 'RGDP'
    label = 'Skinned' if family == 'skn' else 'Rigid'
    return family.upper(), target, label + ' depth companions'


def _opaque_depth_route(data):
    family = data.get('shaderType')
    if family not in ('wld', 'fix') or data.get('$textures') != {} or data.get('version') != 12:
        return None
    from import_cut_depth_skn import ZERO_LINKS

    try:
        # Depth state, no material texture dependencies and no subordinate passes.
        if (
            int(str(data['depthStencilFlags']), 0) != 0x17
            or int(str(data['glueFlags']), 0) & 0x10200000 != 0x10200000
            or any(int(str(data.get(field) or 0), 0) for field in ZERO_LINKS)
        ):
            return None
    except (ValueError, KeyError):
        return None
    return OPAQUE_WORLD_DEPTH if family == 'wld' else OPAQUE_RIGID_DEPTH


def _opaque_depth_project(data, source_json, destination, package_name, material_name):
    from shader_contract import analyze, source_path, programs, pass_features
    from import_float_rgdc import depth_state, depth_wrapper
    from import_compatible_wld import write_world_depth
    from import_cut_color_wld import BLEND
    from import_cut_depth_skn import SOURCE_STATE, ZERO_LINKS
    from material_creator import save_project
    from rut_scratch import TemporaryDirectory
    from pathlib import Path

    shader = source_path(find_export_root(source_json), data)
    abi = analyze(shader)
    skin, vsm, _ = pass_features(abi)
    if skin or not all(any(x['semantic'].upper() == 'POSITION' for x in v['inputs']) for v in programs(abi, 'vertex')):
        raise ValueError('Opaque depth requires a rigid position input')
    if any(
        (o['semantic'].upper() != ('SV_TARGET' if vsm else 'SV_COVERAGE') or o['index'] != 0)
        for p in programs(abi, 'pixel')
        for o in p['outputs']
    ):
        raise ValueError('Depth shader has an incompatible output')
    if bool(int(str(data['blendStates'][0]), 0) >> 28) != vsm:
        raise ValueError('Depth output conflicts with blend write mask')
    if len(source_json.with_suffix('.uber').read_bytes()) != 224:
        raise ValueError('Malformed source depth material buffer')
    with TemporaryDirectory() as temp:
        if data['shaderType'] == 'wld':
            wrapper = write_world_depth(Path(temp), vsm)
            state = (
                SOURCE_STATE
                | ZERO_LINKS
                | dict(
                    shaderType='wldc',
                    features='0xAC1A5D6F',
                    glueFlags='0x10200090' if vsm else '0x10200010',
                    rasterizerFlags=data['rasterizerFlags'],
                    blendStates=BLEND if vsm else ['0x0'] * 8,
                    samplers='0x300',
                    width=0,
                    height=0,
                    depth=0,
                )
            )
            state.update({'$textures': {}, '$textureTypes': {}})
        else:
            wrapper = depth_wrapper(Path(temp), vsm)
            state = depth_state(data['glueFlags'], data['rasterizerFlags'], vsm)
        state.update(surfaceProp=data.get('surfaceProp', 'default'), surfaceProp2=data.get('surfaceProp2', ''))
        return save_project(destination, package_name, material_name, state, bytes(544), wrapper, {})


OPAQUE_WORLD_DEPTH = ('WLD', 'WLDC', 'Textureless world depth')
OPAQUE_RIGID_DEPTH = ('FIX', 'RGDC', 'Textureless rigid depth')
PANEL_ROUTE = ('GEN', 'RGDU', 'Reflected panel with vertex modulation')
SUPPORTED_MATERIAL_ROUTES = (
    PANEL_ROUTE,
    OPAQUE_WORLD_DEPTH,
    OPAQUE_RIGID_DEPTH,
    IMPACT_WLD_ROUTE,
    *(layout.route for layout in UIFIX_LAYOUTS),
    ("GEN", "PTCU", "Unlit additive particles"),
    *(layout.route for layout in UNLIT_FIX_LAYOUTS),
    *SPLINE_VMT_ROUTES,
    *ANIMATED_SPLINE_ROUTES,
    *ANIMATED_BILLBOARD_ROUTES,
    *BASIC_VMT_ROUTES,
    *REFRACT_VMT_ROUTES,
    CARD_ROUTE,
    CARD_NO_Z_ROUTE,
    CARD_DEPTH_ROUTE,
    CARD_UNFOGGED_ROUTE,
    CARD_UNFOGGED_Z_ROUTE,
    *CARD_ALPHA_ROUTES,
    CARD_RAMP_ADD,
    CARD_RAMP_DEPTH,
    *CARD_NO_DOF_ROUTES.values(),
    *CARD_SUPPRESSED_FOG_ROUTES.values(),
    *CARD_OVERLAY_ROUTES.values(),
    depth_route('fix'),
    *FIX_COLOR_ROUTES.values(),
    FIX_TWO_SIDED_ROUTE,
    FIX_COLPASS_ROUTE,
    FIX_FLOAT_RGDC_ROUTE,
    FLOAT_CUT_ROUTE,
    FLOAT_TRANSLUCENT_ROUTE,
    FLOAT_HOLO_ROUTE,
    depth_route('skn'),
    *SKN_COLOR_ROUTES.values(),
    *SKN_DETAIL_ROUTES.values(),
    *SKN_TRANSLUCENT_ROUTES.values(),
    SKN_LAYERED_ROUTE,
    SKN_ADDITIVE_ROUTE,
    *SKN_UNLIT_TRANS_ROUTES.values(),
    *SKN_UNLIT_ROUTES.values(),
    *SKN_HOLO_ROUTES.values(),
    *SKN_CUT_COLOR_ROUTES.values(),
    SKN_CUT_DEPTH_ROUTE,
    *SKINNED_DECAL_ROUTES,
    WLD_DECAL_ROUTE,
    WLD_CUT_DEPTH_ROUTE,
    WLD_CUT_COLOR_ROUTE,
    WLD_PROJECTED_ROUTE,
    WLD_COMPATIBLE_ROUTE,
    FIX_COMPATIBLE_ROUTE,
    REFLECTED_SKIN,
    REFLECTED_FIX,
)
WLD_IMPORTERS = {
    IMPACT_WLD_ROUTE: import_impact_wld,
    WLD_DECAL_ROUTE: import_wld_decal,
    WLD_CUT_DEPTH_ROUTE: import_cut_depth_wld,
    WLD_CUT_COLOR_ROUTE: import_cut_color_wld,
    WLD_PROJECTED_ROUTE: import_projected_decal,
    WLD_COMPATIBLE_ROUTE: import_compatible_world,
}
GEOMETRY_ROUTES = {
    "rgdc": (FIX_FLOAT_RGDC_ROUTE, recognizes_float_rgdc),
    **{route[1].lower(): (route, recognizes_skinned_decal) for route in SKINNED_DECAL_ROUTES},
}


def panel_inputs(data):
    from shader_contract import programs, material_roles

    abi = getattr(data, 'interface', None)
    if not abi or data.get('shaderType') != 'gen' or not data.get('$textures'):
        return None
    if any(int(str(data.get(k) or 0), 0) for k in COMPANIONS):
        return None
    if not int(str(data.get('blendStateMask') or 0), 0) & 1:
        return None
    if material_roles(abi, data['$textures']) != {'0': 'albedoTexture'}:
        return None
    for v in programs(abi, 'vertex'):
        channels = {(x['semantic'].upper(), x['index']): x['mask'] for x in v['inputs']}
        if any(
            channels.get(k, 0) & mask != mask
            for k, mask in [(('POSITION', 0), 7), (('COLOR', 0), 15), (('TEXCOORD', 0), 3)]
        ):
            return None
    pixels = list(programs(abi, 'pixel'))
    if not pixels or any({r['first'] for r in ps['resources'] if r['kind'] == 2} != {0} for ps in pixels):
        return None
    fields = {}
    for ps in pixels:
        for buf in ps['constant_buffers']:
            if buf.get('name') != 'CBufUberStatic':
                continue
            for field in buf['fields']:
                if not field['used']:
                    continue
                key = field['name'].lower().removeprefix('c_')
                shape = (field['offset'], field['bytes'])
                if fields.setdefault(key, shape) != shape:
                    return None
    if set(fields) - {'albedotint', 'opacity', 'usealphamodulatespecular', 'usealphamodulateemissive'}:
        return None
    return fields if 'albedotint' in fields and 'opacity' in fields else None


def import_panel(data, source, destination, package_name, material_name):
    from import_compatible_wld import original_texture
    from port_vmt_vgui import _wrapper
    from material_creator import save_project

    fields = panel_inputs(data)
    original = source.with_suffix('.uber').read_bytes()
    constants = bytearray(544)
    for field, dst, size in [('albedotint', 356, 12), ('opacity', 144, 4)]:
        offset, width = fields[field]
        if width != size or offset + width > len(original):
            raise ValueError('Malformed panel constants')
        if not all(map(math.isfinite, struct.unpack_from('<%df' % (size // 4), original, offset))):
            raise ValueError('Nonfinite panel constants')
        constants[dst : dst + width] = original[offset : offset + width]
    texture = original_texture(find_export_root(source), data['$textures']['0'], '0')[0]
    state = {
        k: data[k]
        for k in ('glueFlags', 'glueFlags2', 'rasterizerFlags', 'depthStencilFlags', 'samplers', 'blendStateMask')
    }
    blends = list(data['blendStates'])
    if len(blends) < 3:
        raise ValueError('Missing panel blend state')
    state.update(
        shaderType='rgdu',
        width=0,
        height=0,
        depth=0,
        features='0x4CCB97F3',
        surfaceProp=data.get('surfaceProp') or 'default',
        surfaceProp2=data.get('surfaceProp2') or '',
        uberBufferFlags='0x0',
        blendStates=blends[:3] + ['0xF0000000', blends[0], '0x0', '0x80500002', '0x0'],
    )
    state.update(dict.fromkeys(COMPANIONS, '0x0'))
    state['$textures'] = state['$textureTypes'] = {'0': 'albedoTexture'}
    with TemporaryDirectory() as td:
        shader = _wrapper(Path(td), dict(SINGLE_PANEL=1, SCROLL_U=0, SCROLL_V=0, SCROLL_SCALE=1))
        return save_project(destination, package_name, material_name, state, bytes(constants), shader, {'0': texture})


def default_policy(data, policy):
    """Unspecified policy is compatible for WLD sources and strict otherwise (CLI contract)."""
    if policy is None:
        return 'compatible' if isinstance(data, dict) and data.get('shaderType') == 'wld' else 'strict'
    return policy


def material_route(data, *, target=None, policy='strict'):
    """Identify the planned route from JSON metadata before checking companion files."""
    if not isinstance(data, dict):
        raise ValueError("Expected a TF|2 material JSON object.")
    if policy not in ('strict', 'compatible'):
        raise ValueError('Material policy must be strict or compatible.')
    if policy == 'compatible' and target in (None, 'rgdu') and panel_inputs(data):
        return PANEL_ROUTE
    if depth := _opaque_depth_route(data):
        if target is not None and target.casefold() != depth[1].casefold():
            raise ValueError('Depth geometry differs from requested target')
        return depth
    if (layout := uifix_profile(data)) is not None:
        if target not in (None, 'rgdc'):
            raise ValueError('UIFIX requires S3 float-position RGDC geometry.')
        return layout.route
    if (layout := unlit_fix_profile(data)) is not None:
        if target not in (None, 'rgdc'):
            raise ValueError('Rigid unlit distortion requires packed RGDP or float-position RGDC geometry.')
        return layout.route
    if policy == 'compatible' and target in (None, 'rgdc') and compatible_fix_profile(data):
        return FIX_COMPATIBLE_ROUTE
    if target is not None:
        if target == 'rgdc' and holo_profile(data) is FIX_FLAME:
            return FLOAT_HOLO_ROUTE
        if target == "rgdc" and float_cut_profile(data, allow_state_bit2=policy == 'compatible') is not None:
            return FLOAT_CUT_ROUTE
        if target == "rgdc" and translucent_profile(data) is not None:
            return FLOAT_TRANSLUCENT_ROUTE
        route = GEOMETRY_ROUTES.get(target)
        if route is None or not route[1](data):
            if (
                target == 'rgdc'
                and data.get('shaderType') == 'fix'
                and data.get('$textures')
                and data.get('version') == 12
            ):
                return REFLECTED_FIX
            raise ValueError(f"{target.upper()} is not a supported target vertex layout for this material.")
        return route[0]
    if impact_wld_profile(data):
        return IMPACT_WLD_ROUTE
    family = data.get("shaderType")
    if holo_profile(data) is FIX_FLAME:
        return FLOAT_HOLO_ROUTE
    if family == 'fix' and float_cut_profile(data, allow_state_bit2=policy == 'compatible') is not None:
        return FLOAT_CUT_ROUTE
    if layout := unlit_fix_profile(data):
        return layout.route
    if family == "fix" and (layout := select_fix_layout(data)):
        if data["depthStencilFlags"] == "0x5":
            return FIX_COLPASS_ROUTE
        if data["rasterizerFlags"] == "0x2":
            return FIX_TWO_SIDED_ROUTE
        return FIX_COLOR_ROUTES[layout.guid]
    if family == "wld" and recognizes_wld_decal(data):
        return WLD_DECAL_ROUTE
    if cut_depth_wld_profile(data):
        return WLD_CUT_DEPTH_ROUTE
    if cut_color_wld_profile(data):
        return WLD_CUT_COLOR_ROUTE
    if recognizes_projected_decal(data):
        return WLD_PROJECTED_ROUTE
    if policy == 'compatible' and compatible_world_profile(data):
        return WLD_COMPATIBLE_ROUTE
    if recognizes_skinned_decal(data):
        return SKNP_ROUTE
    if layout := scene_panel_profile(data):
        return SKN_UNLIT_TRANS_ROUTES[layout.guid]
    if family == "skn" and (layout := choose_skin_layout(data)):
        return SKN_COLOR_ROUTES[layout.guid]
    if family == "skn" and (layout := choose_detail_skn_layout(data)):
        return SKN_DETAIL_ROUTES[layout.guid]
    if family == "skn" and (profile := translucent_profile(data)):
        return SKN_ADDITIVE_ROUTE if profile[0].additive else SKN_TRANSLUCENT_ROUTES[profile[0].opacity_map]
    if layered_profile(data):
        return SKN_LAYERED_ROUTE
    if layout := unlit_trans_profile(data):
        return SKN_UNLIT_TRANS_ROUTES[layout.guid]
    if layout := unlit_profile(data):
        return SKN_UNLIT_ROUTES[layout.guid]
    if layout := holo_profile(data):
        return SKN_HOLO_ROUTES[layout.guid]
    if layout := cut_color_profile(data):
        return SKN_CUT_COLOR_ROUTES[layout.guid]
    if cut_depth_profile(data):
        return SKN_CUT_DEPTH_ROUTE
    if data.get('$textures') and data.get('version') == 12:
        if family == 'fix':
            return REFLECTED_FIX
        if family == 'skn' and not int(str(data.get('blendStateMask', 0)), 0) & 1:
            return REFLECTED_SKIN
    if family in ("fix", "skn"):
        if not data.get("blendStates") or not data.get("shaderSet"):
            raise ValueError(f"This {family.upper()} color layout is outside the verified conversion routes.")
        if data.get("$textures") != {} or data.get("$textureTypes") != {}:
            raise ValueError("The supported depth materials have no texture slots.")
        return depth_route(family)
    if family != "gen":
        raise ValueError(f"No standalone material rule for shader family {family!r}.")
    if (
        not data.get("shaderSet")
        or not isinstance(data.get("blendStates"), list)
        or data["blendStates"][:1] != ["0xF0138086"]
        or data.get("$textureTypes") != {"0": "albedoTexture"}
        or not isinstance(data.get("$textures"), dict)
        or set(data["$textures"]) != {"0"}
        or any(data.get(key, "0x0") != "0x0" for key in COMPANIONS)
    ):
        raise ValueError("Only the verified unlit additive GEN material with one albedo texture is supported.")
    return next(route for route in SUPPORTED_MATERIAL_ROUTES if route[:2] == ('GEN', 'PTCU'))


def _load_material_json(path):
    """Read a TF|2 material JSON and attach the shader interface of its export, when present."""
    data = json.loads(path.read_bytes())
    if isinstance(data, dict) and data.get('shaderType') in ('fix', 'skn', 'gen') and data.get('$textures'):
        from shader_contract import with_interface

        root = next((p for p in path.parents if (p / 'shaderset').is_dir()), None)
        if root:
            data = with_interface(root, data)
    return data


PARTICLE_TYPES = ('ptcu', 'ptcs')


def wanted_particle_type(target):
    if target is not None and target not in PARTICLE_TYPES:
        raise ValueError('A particle VMT is drawn as a card (ptcu) or as a strip (ptcs).')
    return target


def describe_material_source(path, *, target=None, policy=None):
    if path.suffix.casefold() == ".vmt":
        target = wanted_particle_type(target)
        vmt = read_particle_vmt(path)
        if vmt[0] == "refract":
            profile = refract_profile(path, parsed=drawn_as(vmt, target))
            references = (profile.normal, profile.opacity) if profile.opacity is not None else (profile.normal,)
            return profile.route, path.stem, tuple(map(str, references))
        if vmt[0] in BASIC_SHADERS:
            profile = basic_profile(path, parsed=vmt)
            route = basic_spline_profile(profile).route if target == 'ptcs' else profile.route
            return route, path.stem, (str(profile.reference),)
        parsed = drawn_as(parse_spritecard(path), target)
        if animated := animated_spline_route(path, parsed):
            muzzle = muzzle_profile(path, parsed)
            references = (parsed[0],) if muzzle is None else (parsed[0], muzzle[1])
            return animated, path.stem, tuple(map(str, references))
        if parsed[1].get("$splinetype", "0") == "0":
            profile = billboard_profile(path, parsed)
            references = (profile.reference,) if profile.ramp is None else (profile.reference, profile.ramp)
            route = animated_billboard_route(path, parsed=parsed) or profile.display_route
            return route, path.stem, tuple(map(str, references))
        profile = spline_profile(path, parsed)
        return profile.route, path.stem, (str(profile.reference),)
    data = _load_material_json(path)
    policy = default_policy(data, policy)
    route = material_route(data, target=target, policy=policy)
    # Metadata alone cannot establish that the exported permutation set matches.
    # Reject mismatches during inspection so compatible target resolution can run.
    if route == FIX_FLOAT_RGDC_ROUTE:
        verified_shaderset(find_export_root(path), select_fix_layout(data), data)
    elif route == FLOAT_CUT_ROUTE:
        verified_shaderset(
            find_export_root(path), float_cut_profile(data, allow_state_bit2=policy == "compatible"), data
        )
    return route, data.get("name"), tuple(data["$textures"].values())


def material_geometry_targets(path):
    if path.suffix.casefold() != ".json":
        return ()
    data = _load_material_json(path)
    if not isinstance(data, dict):
        return ()
    if panel_inputs(data):
        return ('rgdu',)
    if uifix_profile(data) is not None:
        return ('rgdc',)
    if holo_profile(data) is FIX_FLAME:
        return ('rgdc',)
    targets = tuple(target for target, (_, recognizes) in GEOMETRY_ROUTES.items() if recognizes(data))
    if not targets and data.get('shaderType') == 'fix' and data.get('$textures') and data.get('version') == 12:
        return ('rgdc',)
    return targets


@rut_job_log.tracked('material', name=3)
@owner_frame
def import_material(
    source_json,
    destination,
    package_name,
    material_name,
    *,
    fog="height",
    clip=False,
    albedo=None,
    target=None,
    policy=None,
    normal_tangent_profile='packed',
):
    if normal_tangent_profile not in ('packed', 'float32'):
        raise ValueError('Unknown native normal/tangent material profile')
    source_json = source_json.resolve()
    if source_json.suffix.casefold() == ".vmt":
        target = wanted_particle_type(target)
        if albedo is not None:
            raise ValueError("Use the original TF|2 VTF files referenced by the particle material.")
        vmt = read_particle_vmt(source_json)
        if vmt[0] == "refract":
            return import_refract_vmt(source_json, destination, package_name, material_name, parsed=drawn_as(vmt, target))
        if vmt[0] in BASIC_SHADERS:
            if target == 'ptcs':
                strip = basic_spline_profile(basic_profile(source_json, parsed=vmt))
                return import_spline_vmt(source_json, destination, package_name, material_name, strip)
            return import_basic_vmt(source_json, destination, package_name, material_name, parsed=vmt)
        parsed = drawn_as(parse_spritecard(source_json), target)
        if parsed[1].get("$splinetype", "0") == "0":
            return import_billboard_vmt(
                source_json,
                destination,
                package_name,
                material_name,
                billboard_profile(source_json, parsed),
                animation=animated_billboard_route(source_json, parsed=parsed) is not None,
            )
        return import_spline_vmt(source_json, destination, package_name, material_name, spline_profile(source_json, parsed))
    data = _load_material_json(source_json)
    policy = default_policy(data, policy)
    route = material_route(data, target=target, policy=policy)
    if route == PANEL_ROUTE:
        if albedo is not None:
            raise ValueError('Use the original panel texture')
        return import_panel(data, source_json, destination, package_name, material_name)
    if route in (OPAQUE_WORLD_DEPTH, OPAQUE_RIGID_DEPTH):
        if albedo is not None:
            raise ValueError('Opaque depth does not accept a material texture')
        return _opaque_depth_project(data, source_json, destination, package_name, material_name)
    source_type, _, _ = route
    if route in (REFLECTED_SKIN, REFLECTED_FIX):
        if albedo is not None:
            raise ValueError('Reflected surfaces require the source texture bindings')
        root = find_export_root(source_json)
        if route == REFLECTED_SKIN:
            from import_opaque_skn import import_reflected_skin

            return import_reflected_skin(data, source_json, root, destination, package_name, material_name)
        from import_compatible_fix import import_reflected_fix

        import_reflected_fix(
            data,
            source_json,
            root,
            destination,
            package_name,
            material_name,
            normal_tangent_profile=normal_tangent_profile,
        )
        return destination / 'build.json'
    if route in tuple(layout.route for layout in UIFIX_LAYOUTS):
        return import_uifix(
            data,
            source_json,
            find_export_root(source_json),
            destination,
            package_name,
            material_name,
            normal_tangent_profile=normal_tangent_profile,
        )
    if normal_tangent_profile == 'float32' and route != FIX_FLOAT_RGDC_ROUTE and data.get('shaderType') != 'skn':
        raise ValueError('Float TBN requires a matching admitted RGDC material route')
    if route == FIX_COMPATIBLE_ROUTE:
        if albedo is not None:
            raise ValueError('Use the exact original rigid surface textures.')
        return import_compatible_fix(
            data, source_json, find_export_root(source_json), destination, package_name, material_name
        )
    if route in tuple(layout.route for layout in UNLIT_FIX_LAYOUTS):
        if albedo is not None:
            raise ValueError("Use the original textures referenced by the rigid unlit material.")
        return import_unlit_fix(
            data,
            source_json,
            find_export_root(source_json),
            destination,
            package_name,
            material_name,
            geometry_target="rgdc" if target == "rgdc" else "rgdp",
        )
    if route in SKINNED_DECAL_ROUTES:
        if albedo is not None:
            raise ValueError("Use the TF|2 textures referenced by the source SKN decal.")
        return import_skinned_decal(
            data,
            source_json,
            find_export_root(source_json),
            destination,
            package_name,
            material_name,
            family=route[1].lower(),
        )
    if route in FIX_COLOR_ROUTES.values() or route in (FIX_TWO_SIDED_ROUTE, FIX_COLPASS_ROUTE, FIX_FLOAT_RGDC_ROUTE):
        if albedo is not None:
            raise ValueError("Use the TF|2 textures referenced by the source FIX material.")
        convert_fix = import_float_rgdc if route == FIX_FLOAT_RGDC_ROUTE else import_opaque_fix
        return convert_fix(
            data,
            source_json,
            find_export_root(source_json),
            destination,
            package_name,
            material_name,
            **({'normal_tangent_profile': normal_tangent_profile} if route == FIX_FLOAT_RGDC_ROUTE else {}),
        )
    if source_type == "WLD":
        if albedo is not None:
            raise ValueError("Use the TF|2 textures referenced by the source WLD material.")
        convert_wld = WLD_IMPORTERS[route]
        return convert_wld(data, source_json, find_export_root(source_json), destination, package_name, material_name)
    if route in SKN_COLOR_ROUTES.values():
        if albedo is not None:
            raise ValueError("Use the TF|2 textures referenced by the source SKN material.")
        return import_opaque_skn(
            data, source_json, find_export_root(source_json), destination, package_name, material_name
        )
    if route in SKN_DETAIL_ROUTES.values():
        if albedo is not None:
            raise ValueError("Use the TF|2 textures referenced by the source SKN detail material.")
        return import_detail_skn(
            data, source_json, find_export_root(source_json), destination, package_name, material_name
        )
    if route in (SKN_ADDITIVE_ROUTE, FLOAT_TRANSLUCENT_ROUTE) or route in SKN_TRANSLUCENT_ROUTES.values():
        if albedo is not None:
            raise ValueError("Use the TF|2 textures referenced by the source translucent SKN material.")
        return import_translucent_skn(
            data,
            source_json,
            find_export_root(source_json),
            destination,
            package_name,
            material_name,
            geometry_target="rgdc" if route == FLOAT_TRANSLUCENT_ROUTE else "sknp",
        )
    if route == SKN_LAYERED_ROUTE:
        if albedo is not None:
            raise ValueError("Use the original TF|2 layered glass textures.")
        return import_layered_skn(
            data, source_json, find_export_root(source_json), destination, package_name, material_name
        )
    if route in SKN_UNLIT_TRANS_ROUTES.values():
        if albedo is not None:
            raise ValueError("Use the original TF|2 unlit translucent textures.")
        return import_unlit_trans_skn(
            data, source_json, find_export_root(source_json), destination, package_name, material_name
        )
    if route in SKN_UNLIT_ROUTES.values():
        if albedo is not None:
            raise ValueError("Use the original TF|2 SKN unlit textures.")
        return import_unlit_skn(
            data, source_json, find_export_root(source_json), destination, package_name, material_name
        )
    if route in SKN_HOLO_ROUTES.values() or route == FLOAT_HOLO_ROUTE:
        if albedo is not None:
            raise ValueError("Use the original TF|2 SKN hologram textures.")
        return import_holo_skn(
            data,
            source_json,
            find_export_root(source_json),
            destination,
            package_name,
            material_name,
            geometry_target='rgdc' if route == FLOAT_HOLO_ROUTE else 'sknp',
        )
    if route in SKN_CUT_COLOR_ROUTES.values() or route == FLOAT_CUT_ROUTE:
        if albedo is not None:
            raise ValueError("Use the original TF|2 SKN cutout textures.")
        return import_cut_color_skn(
            data,
            source_json,
            find_export_root(source_json),
            destination,
            package_name,
            material_name,
            geometry_target="rgdc" if route == FLOAT_CUT_ROUTE else "sknp",
            allow_state_bit2=policy == 'compatible',
        )
    if route == SKN_CUT_DEPTH_ROUTE:
        if albedo is not None:
            raise ValueError("Use the original TF|2 SKN cutout textures.")
        return import_cut_depth_skn(
            data, source_json, find_export_root(source_json), destination, package_name, material_name
        )
    if source_type in ("FIX", "SKN"):
        if albedo is not None:
            raise ValueError("Depth materials have no albedo slot.")
        return import_depth(data, source_json, destination, package_name, material_name)
    root = find_export_root(source_json)
    if albedo is None:
        texture = source_texture(root, data["$textures"]["0"])
    else:
        texture = albedo.resolve(strict=True)
        validate_particle_texture(texture)
    constants = build_constants(source_json.with_suffix(".uber").read_bytes())
    wrapper, digest = material_shader(root, data, SOURCE_WRAPPER)
    if fog not in ("height", "vector"):
        raise ValueError("Select height or vector fog.")
    with TemporaryDirectory() as temp:
        shaders = convert_unlit(wrapper, digest, output=Path(temp) / "shaders")
        report = json.loads((shaders / "conversion.json").read_bytes())
        (match,) = [entry for entry in report["variants"] if entry["fog"] == fog and entry["clip"] == clip]
        return save_project(
            destination,
            package_name,
            material_name,
            target_material(data),
            constants,
            shaders / match["shaderset"],
            {"0": texture},
        )
