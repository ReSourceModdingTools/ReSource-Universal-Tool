"""Convert supported TF|2 materials using original local exports only."""

import dds_header
from import_impact_wld import ROUTE as IMPACT_WLD_ROUTE, profile as impact_wld_profile, import_impact_wld
from skinned_frame_policy import owner_frame

from dataclasses import dataclass, replace
from hashlib import sha256
import json
import math
from pathlib import Path, PurePosixPath
import struct
from tempfile import TemporaryDirectory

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
    import_animated_spline_vmt,
    muzzle_profile,
    save_animated_project,
)
from import_animated_billboard_vmt import ANIMATED_BILLBOARD_ROUTES, animated_billboard_route
from import_basic_vmt import BASIC_VMT_ROUTES, basic_profile, import_basic_vmt
from import_layered_skn import import_layered_skn, layered_profile
from import_unlit_trans_skn import UNLIT_LAYOUTS as UNLIT_TRANS_LAYOUTS, import_unlit_trans_skn, unlit_trans_profile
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
from import_spline_vmt import SPLINE_VMT_ROUTES, import_spline_vmt, original_texture, spline_profile, vtf_to_dds
from import_refract_vmt import REFRACT_VMT_ROUTES, import_refract_vmt, refract_profile
from particle_vmt import base_texture_reference, parse_spritecard, read_particle_vmt
from import_skinned_decal import SKINNED_DECAL_ROUTES, SKNU_ROUTE, import_skinned_decal, recognizes_skinned_decal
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
    identity = f"authored-ptcu:{fog}:{int(clip)}:{sha256(pixel + vertex).hexdigest()}"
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
CARD_TINT_FLAGS = {"$translucent": "1", "$vertexcolor": "1", "$vertexalpha": "1"}
CARD_FOG_FLAGS = {"$additive": "1", "$vertexfogamount": "1"}
CARD_ALPHA_FLAGS = {"$translucent": "1", "$vertexfogamount": "1"}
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
CARD_NO_Z_ROUTES = (
    CARD_NO_Z_ROUTE,
    CARD_UNFOGGED_ROUTE,
    CARD_ALPHA_RED_ROUTE,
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
    uber_size: int = 128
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

    @property
    def display_route(self):
        if self.suppress_fog:
            return CARD_SUPPRESSED_FOG_ROUTES[self.route]
        return CARD_NO_DOF_ROUTES[self.route] if self.no_dof else self.route


def billboard_ramp_profile(reference, options, brightness, depth):
    ramp = base_texture_reference(options.pop("$ramptexture"))
    min_size = float(options.pop("$minsize", "0"))
    add_self = float(options.pop("$addself", "0"))
    if not 0 <= min_size <= 1 or not 0 <= add_self <= 2:
        raise ValueError("Unsupported SpriteCard color-ramp size or self-blend.")
    responsive = options.get("$tsaafullyresponsive") == "1"
    if responsive:
        motion = {
            key: options.pop(key, None)
            for key in (
                "$tsaafullyresponsive",
                "$tsaamotionalphathreshold",
                "$tsaamotionalpharamp",
            )
        }
        if motion != {
            "$tsaafullyresponsive": "1",
            "$tsaamotionalphathreshold": "0.01",
            "$tsaamotionalpharamp": "10",
        }:
            raise ValueError("This SpriteCard ramp has no verified responsive motion layout.")
    core = {"$texcolorfromalpha": "1", "$vertexcolor": "1", "$translucent": "1"}
    if depth == "0" and add_self == 0 and options == core:
        return BillboardProfile(reference, CARD_RAMP_ALPHA, brightness, ramp=ramp, min_size=min_size)
    if depth not in ("0", "1"):
        raise ValueError("Unsupported SpriteCard color-ramp depth mode.")
    feather = 0
    if depth == "1":
        distance = float(options.pop("$depthblendscale", "20"))
        if not 1 <= distance <= 1024:
            raise ValueError("The SpriteCard depth feather distance must be between 1 and 1024.")
        feather = 1 / distance
    if add_self == 0 and "$additive" not in options:
        if options.get("$nocull") == "1":
            del options["$nocull"]
        start = float(options.pop("$startfadesize", "10"))
        end = float(options.pop("$endfadesize", "20"))
        expected = core | {"$vertexfogamount": "1"}
        if options in (expected, expected | {"$vertexalpha": "1"}) and 0 <= start < end <= 20:
            route = CARD_RAMP_FOG_ALPHA_DEPTH if depth == "1" else CARD_RAMP_FOG_ALPHA
            return BillboardProfile(reference, route, brightness, feather, start, end, ramp=ramp, min_size=min_size)
    expected = core | CARD_FOG_FLAGS
    if add_self:
        expected |= {"$vertexalpha": "1"}
    arc = depth == "0" and add_self == 2 and options == CARD_FOG_FLAGS | {"$texcolorfromalpha": "1"}
    generic_core = {"$texcolorfromalpha": "1", "$vertexcolor": "1", "$vertexalpha": "1", "$translucent": "1"}
    if options in (generic_core, generic_core | {"$additive": "1"}):
        route = CARD_RAMP_DEPTH if depth == "1" else CARD_RAMP_ADD
        return BillboardProfile(reference, route, brightness, feather, ramp=ramp, min_size=min_size, add_self=add_self)
    if options != expected and not arc:
        raise ValueError("Unsupported SpriteCard color-ramp directives.")
    if responsive and not arc:
        raise ValueError("This SpriteCard ramp has no verified responsive motion layout.")
    route = CARD_RAMP_DEPTH if depth == "1" else CARD_RAMP_ADD
    return BillboardProfile(
        reference,
        route,
        brightness,
        feather,
        ramp=ramp,
        min_size=min_size,
        add_self=add_self,
        responsive_motion=responsive,
    )


def billboard_profile(vmt, parsed=None):
    reference, options = parsed if parsed is not None else parse_spritecard(vmt)
    options = options.copy()
    no_dof = options.pop("$disabledof", "0")
    no_tsaa = options.pop("$disabletsaa", "0")
    combined = options.pop("$nodoftsaa", "0")
    if combined not in ("0", "1"):
        raise ValueError("SpriteCard combined DOF/TSAA disable must be 0 or 1.")
    if combined == "1":
        if no_dof not in ("0", "1") or no_tsaa not in ("0", "1"):
            raise ValueError("SpriteCard DOF/TSAA disable flags must be 0 or 1.")
        no_dof = no_tsaa = "1"
    blend_frames = options.pop("$blendframes", "1")
    if blend_frames not in ("0", "1"):
        raise ValueError("SpriteCard frame blending must be 0 or 1.")
    if (no_dof, no_tsaa) not in (("0", "0"), ("1", "1")):
        raise ValueError("This SpriteCard route requires DOF and TSAA to be disabled together.")
    motion = None
    if '$ramptexture' not in options and any(k in options for k in ('$tsaaresponsive', '$tsaafullyresponsive')):
        responsive = options.pop('$tsaaresponsive', '0')
        fully = options.pop('$tsaafullyresponsive', '0')
        threshold = float(options.pop('$tsaamotionalphathreshold', '.1'))
        ramp = float(options.pop('$tsaamotionalpharamp', '1'))
        if (
            responsive not in ('0', '1')
            or fully not in ('0', '1')
            or not math.isfinite(threshold)
            or not 0 <= threshold <= 1
            or not math.isfinite(ramp)
            or not 0 <= ramp <= 1e6
        ):
            raise ValueError('Invalid SpriteCard TSAA responsiveness controls.')
        motion = dict(
            responsive_motion=responsive == '1' or fully == '1',
            motion_threshold=threshold,
            motion_ramp=ramp,
            motion_mode=(0x2000 if responsive == '1' else 0) | (0x4000 if fully == '1' else 0),
        )
    profile = replace(billboard_profile_for_options(reference, options), blend_frames=blend_frames == "1")
    if motion:
        profile = replace(profile, **motion)
    if no_dof == "1":
        if profile.route not in CARD_NO_DOF_ROUTES or profile.suppress_fog:
            raise ValueError("This SpriteCard layout has no verified DOF/TSAA-disabled shader.")
        return replace(profile, no_dof=True)
    return profile


def billboard_profile_for_options(reference, options):
    brightness = float(options.pop("$overbrightfactor", "1"))
    if not 0 <= brightness <= 64:
        raise ValueError("The SpriteCard overbright factor must be between 0 and 64.")
    depth = options.pop("$depthblend", "0")
    if "$ramptexture" in options:
        return billboard_ramp_profile(reference, options, brightness, depth)
    if depth not in ("0", "1"):
        raise ValueError("Unsupported SpriteCard depth blend mode.")
    if depth == "0":
        tint ={"$vertexcolor": "1", "$vertexalpha": "1"}
        if options == CARD_FOG_FLAGS | CARD_TINT_FLAGS | {"$nofog": "1"}:
            return BillboardProfile(reference, CARD_ROUTE, brightness, suppress_fog=True)
        if options == CARD_FOG_FLAGS | tint | {"$nofog": "1", "$ignorez": "1"}:
            return BillboardProfile(reference, CARD_NO_Z_ROUTE, brightness, suppress_fog=True)
        if options == CARD_FOG_FLAGS | CARD_TINT_FLAGS | {"$muloutputbyalpha": "1"}:
            return BillboardProfile(reference, CARD_ROUTE, brightness)
    if depth == "0":
        sizes = {"$minsize", "$maxsize"}
        remaining = {key: value for key, value in options.items() if key not in sizes}
        if sizes <= options.keys() and remaining == CARD_FOG_FLAGS | CARD_TINT_FLAGS | {"$nocull": "1"}:
            minimum, maximum = float(options["$minsize"]), float(options["$maxsize"])
            if 0 < minimum <= maximum <= 20:
                return BillboardProfile(reference, CARD_ROUTE, brightness, min_size=minimum, max_size=maximum)
    alpha_flags = (CARD_ALPHA_FLAGS, CARD_ALPHA_FLAGS | CARD_TINT_FLAGS)
    # SpriteCard's ordinary non-additive draw blends texture/vertex alpha even
    # without an explicit $translucent key. Keep the original frame/fog options;
    # do not reinterpret a particle card as an opaque world material.
    # Concept reference: Valve's spritecard.cpp SHADOW_STATE blend selection.
    if depth == "0" and options in (
        {"$vertexfogamount": "1"},
        {"$vertexfogamount": "1", "$vertexcolor": "1", "$vertexalpha": "1"},
    ):
        return BillboardProfile(reference, CARD_ALPHA_ROUTE, brightness)
    # Additive blending already selects the translucent pass. The explicit
    # translucent flag does not change it; vertex-color/alpha inputs retain the
    # same renderer ABI used by the existing unqualified additive route.
    additive_flags = (
        CARD_FOG_FLAGS,
        CARD_FOG_FLAGS | CARD_TINT_FLAGS,
        CARD_FOG_FLAGS | {"$vertexcolor": "1", "$vertexalpha": "1"},
        CARD_FOG_FLAGS | {"$translucent": "1"},
    )
    unfogged_flags = {"$additive": "1", "$vertexcolor": "1", "$vertexalpha": "1"}
    if depth == "0" and options in (unfogged_flags, unfogged_flags | {"$translucent": "1"}):
        return BillboardProfile(reference, CARD_UNFOGGED_Z_ROUTE, brightness)
    additive_flags += (CARD_FOG_FLAGS | {"$vertexcolor": "1", "$translucent": "1"},)
    additive_flags += (CARD_FOG_FLAGS | {"$vertexcolor": "1", "$vertexalpha": "1"},)
    if depth == "0" and options == CARD_ALPHA_FLAGS | CARD_TINT_FLAGS | {
        "$texalphafromcolor": "1",
        "$ignorez": "1",
    }:
        return BillboardProfile(reference, CARD_ALPHA_RED_ROUTE, brightness)
    if depth == "0" and (options in alpha_flags or options in tuple(flags | {"$nocull": "1"} for flags in alpha_flags)):
        return BillboardProfile(reference, CARD_ALPHA_ROUTE, brightness)
    if depth == "0" and options == CARD_ALPHA_FLAGS | CARD_TINT_FLAGS | {"$nocull": "1", "$ignorez": "1"}:
        return BillboardProfile(reference, CARD_ALPHA_NO_Z, brightness)
    if depth == "0" and options == CARD_TINT_FLAGS | {"$nocull": "1", "$ignorez": "1"}:
        return BillboardProfile(reference, CARD_ALPHA_UNFOGGED_NO_Z, brightness)
    if depth == "1":
        distance = float(options.pop("$depthblendscale", "20"))
        if not 1 <= distance <= 1024:
            raise ValueError("The SpriteCard depth feather distance must be between 1 and 1024.")
        if options.get("$nocull", "1") == "1":
            options.pop("$nocull", None)
        start = float(options.pop("$startfadesize", "10"))
        end = float(options.pop("$endfadesize", "20"))
        depth_route = None
        if options in additive_flags:
            depth_route = CARD_DEPTH_ROUTE
        elif options in alpha_flags:
            depth_route = CARD_ALPHA_DEPTH_ROUTE
        if depth_route is not None:
            if not 0 <= start < end <= 20:
                raise ValueError("Expected SpriteCard fade start and end between 0 and 20 with start before end.")
            return BillboardProfile(reference, depth_route, brightness, 1 / distance, start, end)
    if depth == "0":
        additive_options = options.copy()
        if additive_options.get("$nocull") == "1":
            del additive_options["$nocull"]
        start = float(additive_options.pop("$startfadesize", "10"))
        end = float(additive_options.pop("$endfadesize", "20"))
        if additive_options in additive_flags and 0 <= start < end <= 20:
            return BillboardProfile(reference, CARD_ROUTE, brightness, fade_start=start, fade_end=end)
    if depth == "0" and options == CARD_FOG_FLAGS | CARD_TINT_FLAGS | {"$ignorez": "1"}:
        return BillboardProfile(reference, CARD_NO_Z_ROUTE, brightness, uber_size=80)
    if depth == "0" and options in (
        CARD_FOG_FLAGS | {"$ignorez": "1"},
        CARD_FOG_FLAGS | {"$ignorez": "1", "$muloutputbyalpha": "1"},
    ):
        return BillboardProfile(reference, CARD_NO_Z_ROUTE, brightness)
    if depth == "0" and options == (CARD_FOG_FLAGS | CARD_TINT_FLAGS | {"$ignorez": "1", "$nocull": "1"}):
        return BillboardProfile(reference, CARD_NO_Z_ROUTE, brightness)
    if depth == "0" and options == {
        "$additive": "1",
        "$vertexfogamount": "0",
        "$vertexcolor": "1",
        "$translucent": "1",
        "$nocull": "1",
        "$ignorez": "1",
    }:
        return BillboardProfile(reference, CARD_UNFOGGED_ROUTE, brightness)
    unfogged = {"$additive": "1", "$muloutputbyalpha": "1", "$ignorez": "1"}
    if depth == "0" and options in (unfogged, unfogged | {"$translucent": "1"}):
        return BillboardProfile(reference, CARD_UNFOGGED_ROUTE, brightness)
    # Native SpriteCard switches compose independently: fog amount, alpha test,
    # self-blend, particle lighting and vertex modulation use the same ABI.
    remaining = options.copy()
    fog = float(remaining.pop("$vertexfogamount", "0"))
    additive = remaining.pop("$additive", "0")
    alpha = remaining.pop("$translucent", "0")
    add_self = float(remaining.pop("$addself", "0"))
    cutoff = float(remaining.pop("$alphatestreference", ".001"))
    minimum = float(remaining.pop("$minsize", "0"))
    maximum = float(remaining.pop("$maxsize", "20"))
    fade_start = float(remaining.pop("$startfadesize", "10"))
    fade_end = float(remaining.pop("$endfadesize", "20"))
    if depth == "0":
        remaining.pop("$depthblendscale", None)  # inactive source permutation parameter
    for key in ("$vertexcolor", "$vertexalpha", "$nocull", "$muloutputbyalpha", "$no_fullbright"):
        value = remaining.pop(key, "1")
        if value != "1":
            raise ValueError("Unsupported SpriteCard boolean " + key)
    if (
        not remaining
        and 0 <= fog <= 1
        and additive in ("0", "1")
        and alpha in ("0", "1")
        and 0 <= add_self <= 2
        and 0 <= cutoff <= 1
    ):
        route = (
            (CARD_DEPTH_ROUTE if additive == "1" else CARD_ALPHA_DEPTH_ROUTE)
            if depth == "1"
            else (CARD_ROUTE if additive == "1" else CARD_ALPHA_ROUTE)
        )
        feather = 1 / distance if depth == "1" else 0
        return BillboardProfile(
            reference,
            route,
            brightness,
            feather,
            add_self=add_self,
            cutoff=cutoff,
            fog_amount=fog,
            min_size=minimum,
            max_size=maximum,
            fade_start=fade_start,
            fade_end=fade_end,
        )
    raise ValueError("This SpriteCard billboard uses settings outside the verified layouts.")


def billboard_uber(profile):
    route = profile.route
    buffer = bytearray(profile.uber_size)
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
    struct.pack_into("<2f2I", buffer, 48, 1, 1, 0xFFFFFFFF, 0xFFFFFFFF)
    struct.pack_into("<4f", buffer, 64, profile.cutoff, 0.9, 10, 0)
    if profile.responsive_motion:
        struct.pack_into("<2fI", buffer, 68, profile.motion_threshold, profile.motion_ramp, profile.motion_mode)
    if len(buffer) == 128:
        for offset in (88, 112):
            struct.pack_into("<f", buffer, offset, -0.0)
    return bytes(buffer)


def import_billboard_vmt(source, destination, package_name, material_name, profile, *, animation=False):
    route = profile.route
    texture = original_texture(source, profile.reference)
    from particle_atlas_sheet import has_sheet, convert_sheet, shader_preamble

    original = texture.read_bytes()
    atlas_rects = ()
    if has_sheet(original):
        image, txan, atlas_rects = convert_sheet(original)
        animation = True
    else:
        image = vtf_to_dds(original, alpha_as_red=profile.ramp is not None)
    alpha = route in CARD_ALPHA_ROUTES
    depth = route in CARD_DEPTH_ROUTES
    no_fog = route in CARD_NO_FOG_ROUTES
    options = {
        "DEPTH_FEATHER": depth,
        "NO_FOG": no_fog,
        "TRANSLUCENT": alpha,
        "ALPHA_FROM_RED": route == CARD_ALPHA_RED_ROUTE,
        "COLOR_RAMP": profile.ramp is not None,
        "RAMP_ADDSELF": bool(profile.add_self),
        "NO_DOF": profile.no_dof,
        "MOTION": profile.responsive_motion,
        "NO_FRAME_BLEND": not profile.blend_frames,
        "ALPHA_IN_RED": struct.unpack_from('<I', original, 52)[0] == 8 and profile.ramp is None,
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
    identity = f"particle-vmt-billboard:{sha256(pixel + vertex).hexdigest()}"
    state = target_material({}) | {
        "glueFlags": f"0x{0x8082 | (0 if alpha else 4) | (0x20000 if depth else 0):X}",
        "blendStateMask": "0xB" if depth else "0x7",
        "depthStencilFlags": "0x0" if route in CARD_NO_Z_ROUTES else "0x7",
    }
    if alpha:
        state["blendStates"] = list(CARD_ALPHA_BLEND)  # copied: patched below for responsive motion
    if profile.responsive_motion:
        state["blendStates"][1] = "0xF0138286"
    with TemporaryDirectory(prefix="resource-billboard-") as temp:
        folder = Path(temp)
        dds = folder / "original.dds"
        dds.write_bytes(image)
        textures = {"0": dds}
        if profile.ramp is not None:
            ramp = folder / "ramp.dds"
            ramp.write_bytes(vtf_to_dds(original_texture(source, profile.ramp).read_bytes()))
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
    from tempfile import TemporaryDirectory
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
        return SKNU_ROUTE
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


def describe_material_source(path, *, target=None, policy=None):
    if path.suffix.casefold() == ".vmt":
        if target is not None:
            raise ValueError("A particle VMT only supports its detected particle target.")
        vmt = read_particle_vmt(path)
        if vmt[0] == "refract":
            profile = refract_profile(path, parsed=vmt)
            references = (profile.normal, profile.opacity) if profile.opacity is not None else (profile.normal,)
            return profile.route, path.stem, tuple(map(str, references))
        if vmt[0] == "basic":
            profile = basic_profile(path, parsed=vmt)
            return profile.route, path.stem, (str(profile.reference),)
        parsed = parse_spritecard(path)
        if animated := animated_spline_route(path):
            muzzle = muzzle_profile(path)
            references = (parsed[0],) if muzzle is None else (parsed[0], muzzle[1])
            return animated, path.stem, tuple(map(str, references))
        if parsed[1].get("$splinetype", "0") == "0":
            profile = billboard_profile(path, parsed)
            references = (profile.reference,) if profile.ramp is None else (profile.reference, profile.ramp)
            route = animated_billboard_route(path, parsed=parsed) or profile.display_route
            return route, path.stem, tuple(map(str, references))
        profile = spline_profile(path)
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
        if target is not None:
            raise ValueError("A particle VMT only supports its detected particle target.")
        if albedo is not None:
            raise ValueError("Use the original TF|2 VTF files referenced by the particle material.")
        vmt = read_particle_vmt(source_json)
        if vmt[0] == "refract":
            return import_refract_vmt(source_json, destination, package_name, material_name, parsed=vmt)
        if vmt[0] == "basic":
            return import_basic_vmt(source_json, destination, package_name, material_name, parsed=vmt)
        if animated_spline_route(source_json):
            return import_animated_spline_vmt(source_json, destination, package_name, material_name)
        parsed = parse_spritecard(source_json)
        if parsed[1].get("$splinetype", "0") == "0":
            return import_billboard_vmt(
                source_json,
                destination,
                package_name,
                material_name,
                billboard_profile(source_json, parsed),
                animation=animated_billboard_route(source_json, parsed=parsed) is not None,
            )
        return import_spline_vmt(source_json, destination, package_name, material_name)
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
