"""Import a flat, unlit TF|2 SpriteCard spline and its original static VTF."""

from dataclasses import dataclass
from hashlib import sha256
import math
from pathlib import Path, PurePosixPath
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[5] / 'foundation/scripts'))
import rut_job_log  # noqa: E402
from rut_scratch import TemporaryDirectory  # noqa: E402
from vtf_mips import drawn_mips  # noqa: E402

from material_creator import OPAQUE_PASS_FIELDS, save_project
from particle_vmt import base_texture_reference, card_channels, parse_spritecard, texture_transform
from shader_identity import shader_identity
from windows_shader_compiler import compile_hlsl

SPLINE_VMT_ROUTE = ("SpriteCard VMT", "PTCS", "Unlit translucent spline with additive self-blend")
SPLINE_FOG_ROUTE = ("SpriteCard VMT", "PTCS", "Translucent spline with vertex fog")
SPLINE_ADDITIVE_ROUTE = ("SpriteCard VMT", "PTCS", "Additive spline with vertex fog")
SPLINE_DEPTH_ROUTE = ("SpriteCard VMT", "PTCS", "Translucent spline with vertex fog and depth feather")
SPLINE_HOT_ROUTE = ("SpriteCard VMT", "PTCS", "Unfogged additive spline")
SPLINE_DEPTH_ADD_ROUTE = ("SpriteCard VMT", "PTCS", "Additive spline with vertex fog and depth feather")
SPLINE_DEPTH_MOTION_ROUTE = ("SpriteCard VMT", "PTCS", "Additive spline with depth feather and responsive motion")
SPLINE_DEPTH_HOT_ROUTE = ("SpriteCard VMT", "PTCS", "Unfogged additive spline with depth feather")
SPLINE_VMT_ROUTES = (
    SPLINE_VMT_ROUTE,
    SPLINE_FOG_ROUTE,
    SPLINE_ADDITIVE_ROUTE,
    SPLINE_DEPTH_ROUTE,
    SPLINE_HOT_ROUTE,
    SPLINE_DEPTH_ADD_ROUTE,
    SPLINE_DEPTH_MOTION_ROUTE,
    SPLINE_DEPTH_HOT_ROUTE,
)
ADDITIVE_ROUTES = (
    SPLINE_ADDITIVE_ROUTE,
    SPLINE_HOT_ROUTE,
    SPLINE_DEPTH_ADD_ROUTE,
    SPLINE_DEPTH_MOTION_ROUTE,
    SPLINE_DEPTH_HOT_ROUTE,
)
DEPTH_ROUTES = (SPLINE_DEPTH_ROUTE, SPLINE_DEPTH_ADD_ROUTE, SPLINE_DEPTH_MOTION_ROUTE, SPLINE_DEPTH_HOT_ROUTE)
UNFOGGED_ROUTES = (SPLINE_VMT_ROUTE, SPLINE_HOT_ROUTE, SPLINE_DEPTH_HOT_ROUTE)
SHADERS = Path(__file__).resolve().parent
OPTIONS = {
    "$splinetype",
    "$translucent",
    "$additive",
    "$addself",
    "$overbrightfactor",
    "$vertexfogamount",
    "$nocull",
    "$orientation",
    "$alphatrailfade",
    "$radiustrailfade",
    "$depthblend",
    "$depthblendscale",
    "$vertexalpha",
    "$vertexcolor",
    "$startfadesize",
    "$endfadesize",
    "$ignorez",
    "$texcolorfromalpha",
    "$ramptexture",
    "$muloutputbyalpha",
    "$nofog",
    "$blendframes",
    "$dofopacityscaler",
    "$dofopacityscalerthreshold",
    "$basetexturetransform",
}
RESPONSIVE_BEAM = {
    "$splinetype": "1",
    "$translucent": "1",
    "$nocull": "1",
    "$additive": "1",
    "$overbrightfactor": "6",
    "$vertexfogamount": "1",
    "$depthblend": "1",
    "$depthblendscale": "64",
    "$disabletsaa": "0",
    "$tsaaresponsive": "1",
    "$tsaamotionalphathreshold": "0.1",
    "$tsaamotionalpharamp": "1",
}


@dataclass(frozen=True)
class SplineProfile:
    reference: PurePosixPath
    route: tuple[str, str, str]
    brightness: float = 1.0
    add_self: float = 2.0
    alpha_at_end: float = 1.0
    radius_at_end: float = 1.0
    depth_feather: float = 0.0
    fade_size_start: float = 10.0
    fade_size_end: float = 20.0
    ignore_z: bool = False
    color_from_alpha: bool = False
    motion_mode: int = 0
    motion_threshold: float = 0.1
    motion_ramp: float = 1
    color_ramp: PurePosixPath | None = None
    blend_frames: bool = True
    dof_scale: float = 1
    dof_threshold: float = 1
    vertex_alpha: bool = True
    opacity: float = 1
    transform: tuple[tuple[float, ...], tuple[float, float]] | None = None


def basic_spline_profile(profile):
    """The strip that a trail or rope draws with a Basic material. A strip has no particle lighting."""
    if profile.linear:
        raise ValueError("A Sprite without sRGB reading has no conversion as a trail or rope.")
    if not profile.translucent:
        route = SPLINE_HOT_ROUTE
    else:
        route = SPLINE_FOG_ROUTE if profile.fog else SPLINE_VMT_ROUTE
    return SplineProfile(
        profile.reference,
        route,
        profile.brightness,
        add_self=0,
        vertex_alpha=profile.vertex_alpha,
        opacity=profile.opacity,
        transform=profile.transform,
    )


def spline_profile(vmt, parsed=None):
    reference, values = parse_spritecard(vmt) if parsed is None else parsed
    values = values.copy()
    if values == RESPONSIVE_BEAM:
        return SplineProfile(reference, SPLINE_DEPTH_MOTION_ROUTE, brightness=6.0, add_self=0.0, depth_feather=1 / 64)
    disabled = values.pop('$disabletsaa', '0')
    responsive = values.pop('$tsaaresponsive', '0')
    fully = values.pop('$tsaafullyresponsive', '0')
    threshold = float(values.pop('$tsaamotionalphathreshold', '.1'))
    ramp = float(values.pop('$tsaamotionalpharamp', '1'))
    if disabled != '0' or responsive not in ('0', '1') or fully not in ('0', '1'):
        raise ValueError('This spline profile requires enabled TSAA and boolean responsiveness controls.')
    if not math.isfinite(threshold) or not 0 <= threshold <= 1 or not math.isfinite(ramp) or not 0 <= ramp <= 1e6:
        raise ValueError('Invalid spline motion alpha controls.')
    motion_mode = (0x2000 if responsive == '1' else 0) | (0x4000 if fully == '1' else 0)
    if '$ramptexture' in values:
        values.pop('$minsize', None)
    unsupported = values.keys() - OPTIONS
    if unsupported:
        raise ValueError(f"Unsupported SpriteCard spline directives: {', '.join(sorted(unsupported))}.")
    additive = values.get("$additive", "0")
    color_from_alpha = values.get("$texcolorfromalpha", "0")
    if color_from_alpha not in ("0", "1"):
        raise ValueError("SpriteCard color from alpha must be 0 or 1.")
    if values.get("$splinetype") not in {"1", "2"} or values.get("$translucent", additive) != "1":
        raise ValueError("Expected a translucent or additive SpriteCard with $splinetype 1 or 2.")

    def number(key, default, minimum, maximum):
        value = float(values.get(key, default))
        if not math.isfinite(value) or not minimum <= value <= maximum:
            raise ValueError(f"SpriteCard {key} must be between {minimum:g} and {maximum:g}.")
        return value

    brightness = number("$overbrightfactor", 1, 0, math.inf)
    add_self = number("$addself", 0, 0, math.inf)
    alpha_at_end = number("$alphatrailfade", 1, -1, 1)
    radius_at_end = number("$radiustrailfade", 1, 0, 1)
    fade_size_start = number("$startfadesize", 10, 0, math.inf)
    fade_size_end = number("$endfadesize", 20, fade_size_start, math.inf)
    if values.get("$nocull", "1") != "1" or values.get("$orientation", "0") not in {"0", "4"}:
        raise ValueError("The supported splines are two-sided and use orientation 0 or 4.")
    if any(values.get(flag, "1") != "1" for flag in ("$vertexalpha", "$vertexcolor")):
        raise ValueError("The spline layout requires renderer-provided vertex alpha and color.")
    if values.get("$muloutputbyalpha", "1") != "1" or values.get("$nofog", "0") not in {"0", "1"}:
        raise ValueError("SpriteCard splines multiply their output by alpha, and $nofog is 0 or 1.")
    if values.get("$blendframes", "1") not in {"0", "1"}:
        raise ValueError("SpriteCard frame blending must be 0 or 1.")
    fog = "0" if values.get("$nofog") == "1" else values.get("$vertexfogamount", "0")
    depth = values.get("$depthblend", "0")
    ignore_z = values.get("$ignorez", "0")
    if any(value not in {"0", "1"} for value in (fog, additive, depth, ignore_z)):
        raise ValueError("Expected 0 or 1 for SpriteCard vertex fog, additive, depth feather and depth testing.")
    if "$depthblendscale" in values and depth == "0":
        raise ValueError("SpriteCard depth scale requires enabled depth blend.")
    if depth == "1" and ignore_z == "1":
        raise ValueError("Depth-feathered splines require depth testing.")
    distance = number("$depthblendscale", 20, 0, math.inf)
    if depth == "1" and not distance:
        raise ValueError("SpriteCard $depthblendscale must be above 0.")
    depth_feather = 1 / distance if depth == "1" else 0
    if depth == "1":
        route = SPLINE_DEPTH_ADD_ROUTE if additive == "1" else SPLINE_DEPTH_ROUTE
        if fog == '0':
            if additive != '1':
                raise ValueError('Unfogged depth-feathered non-additive splines require a separate blend profile.')
            route = SPLINE_DEPTH_HOT_ROUTE
    elif additive == "1":
        route = SPLINE_ADDITIVE_ROUTE if fog == "1" else SPLINE_HOT_ROUTE
    elif fog == "1":
        route = SPLINE_FOG_ROUTE
    else:
        route = SPLINE_VMT_ROUTE
    return SplineProfile(
        reference,
        route,
        brightness,
        add_self,
        alpha_at_end,
        radius_at_end,
        depth_feather,
        fade_size_start,
        fade_size_end,
        ignore_z == "1",
        color_from_alpha == "1",
        motion_mode,
        threshold,
        ramp,
        base_texture_reference(values["$ramptexture"]) if "$ramptexture" in values else None,
        values.get("$blendframes", "1") == "1",
        number("$dofopacityscaler", 1, 0, math.inf),
        number("$dofopacityscalerthreshold", 1, 0, math.inf),
        transform=texture_transform(values["$basetexturetransform"]) if "$basetexturetransform" in values else None,
    )


def original_texture(vmt, relative):
    for parent in vmt.resolve().parents:
        if parent.name.casefold() == "materials":
            texture = parent.joinpath(*relative.parts).resolve()
            if texture.is_relative_to(parent) and texture.is_file():
                return texture
            break
    raise ValueError(f"Keep the extracted materials directory and its original {relative} texture together.")


@rut_job_log.tracked('texture', name=lambda data, name='VTF', **k: name, note=lambda data, *a, **k: rut_job_log.dds(data))
def vtf_to_dds(data, *, alpha_as_red=False, name='VTF'):
    """Rewrap the original static mip payloads the game draws in the target texture encoding. name: what the job log calls it."""
    if len(data) < 63 or data[:4] != b"VTF\0":
        raise ValueError("Expected a bounded VTF header.")
    major, minor = struct.unpack_from('<II', data, 4)
    minimum = 80 if minor >= 3 else 65 if minor >= 2 else 63
    if major != 7 or minor > 5 or len(data) < minimum:
        raise ValueError("The particle importer requires VTF version 7.0 through 7.5.")
    header_bytes, width, height, flags, frames = struct.unpack_from("<IHHIH", data, 12)
    image_format = struct.unpack_from("<I", data, 52)[0]
    mip_count = data[56]
    depth = struct.unpack_from("<H", data, 63)[0] if minor >= 2 else 1
    count = struct.unpack_from("<I", data, 68)[0] if minor >= 3 else 0
    # VTF image format to sRGB DXGI format and bytes per 4x4 block.
    formats = {
        0: (29, 0),
        2: (29, 0),
        3: (29, 0),
        8: (61, 0),
        12: (29, 0),
        13: (72, 8),
        14: (75, 16),
        15: (78, 16),
        20: (72, 8),
        34: (83, 16),
        35: (80, 8),
    }
    if alpha_as_red:
        formats = {8: (61, 0)}
        if image_format != 8:
            raise ValueError("This color ramp requires the original A8 intensity texture.")
    if (
        not width
        or not height
        or frames != 1
        or depth != 1
        or flags & 0x4000
        or image_format not in formats
        or not 1 <= mip_count <= max(width, height).bit_length()
        or not minimum + 8 * count <= header_bytes <= len(data)
    ):
        raise ValueError("Expected a static 2D VTF in RGB888, RGBA8888, BGR888, BGRA8888, BC1, BC2, BC3, BC4 or BC5 format.")
    resources = [struct.unpack_from("<3sBI", data, 80 + index * 8) for index in range(count)]
    if minor < 3:
        # Same classic-header layout admitted by our native ReSearch reader.
        # The BC1 thumbnail precedes the smallest high-resolution mip.
        low_format, low_width, low_height = struct.unpack_from('<IBB', data, 57)
        if bool(low_width) != bool(low_height) or (low_width and low_format != 13):
            raise ValueError('Invalid or unsupported classic VTF thumbnail.')
        thumbnail = ((low_width + 3) // 4) * ((low_height + 3) // 4) * 8 if low_width else 0
        resources = [(b'\x30\0\0', 0, header_bytes + thumbnail)]
    if any(tag == b"\x10\0\0" for tag, _, _ in resources):
        raise ValueError(
            "This VTF contains a SpriteCard animation sheet. The static particle route requires a texture without "
            "sheet sequences."
        )
    image = [start for tag, resource_flags, start in resources if tag == b"\x30\0\0" and not resource_flags]
    if len(image) != 1:
        raise ValueError("Expected one VTF high-resolution image resource.")
    position = image[0]
    dxgi, block_bytes = formats[image_format]
    bytes_per_texel = {2: 3, 3: 3, 8: 1}.get(image_format, 4)
    dimensions = [(max(1, width >> level), max(1, height >> level)) for level in range(mip_count)]
    sizes = [
        ((w + 3) // 4) * ((h + 3) // 4) * block_bytes if block_bytes else bytes_per_texel * w * h for w, h in dimensions
    ]
    if position < header_bytes or position + sum(sizes) != len(data):
        raise ValueError("The VTF mip payload size differs from its declared dimensions.")
    smallest_first = []
    for size in reversed(sizes):
        mip = data[position : position + size]
        if image_format in (2, 3, 12):
            # RePackage accepts RGBA8. Keep RGB channels and preserve or supply opaque alpha.
            rgba = bytearray(b"\xff") * (size // bytes_per_texel * 4)
            channels = (0, 1, 2) if image_format == 2 else (2, 1, 0)
            for target, source in enumerate(channels):
                rgba[target::4] = mip[source::bytes_per_texel]
            if bytes_per_texel == 4:
                rgba[3::4] = mip[3::4]
            mip = bytes(rgba)
        smallest_first.append(mip)
        position += size
    mip_count = drawn_mips(flags, mip_count)
    smallest_first = smallest_first[-mip_count:]

    # DDS DX10, Texture2D, one layer. Preserve alpha and all bytes of the drawn mips.
    mip_flags = 0x20000 if mip_count > 1 else 0
    mip_caps = 0x400008 if mip_count > 1 else 0
    image_flags = 0x81007 if block_bytes else 0x100F
    pitch = sizes[0] if block_bytes else width * (1 if image_format == 8 else 4)
    dds_header = struct.pack("<7I", 124, image_flags | mip_flags, height, width, pitch, 0, mip_count)
    dds_header += bytes(44) + struct.pack("<II4s5I", 32, 4, b"DX10", 0, 0, 0, 0, 0)
    dds_header += struct.pack("<5I", 0x1000 | mip_caps, 0, 0, 0, 0)
    dds_dx10 = struct.pack("<5I", dxgi, 3, 0, 1, 0)
    return b"DDS " + dds_header + dds_dx10 + b"".join(reversed(smallest_first))


def spline_uber(profile=None):
    profile = profile or SplineProfile(PurePosixPath("albedo.vtf"), SPLINE_VMT_ROUTE)
    fog = profile.route not in UNFOGGED_ROUTES
    fog_color = profile.route not in ADDITIVE_ROUTES
    constants = bytearray(128)
    struct.pack_into(
        "<8f",
        constants,
        0,
        profile.alpha_at_end,
        profile.radius_at_end,
        profile.fade_size_start,
        profile.fade_size_end,
        99600,
        0.0025,
        fog,
        fog_color,
    )
    struct.pack_into("<3fI", constants, 32, profile.depth_feather, profile.brightness, profile.add_self, 0xFFFFFFFF)
    struct.pack_into("<2f2I", constants, 48, profile.dof_scale, profile.dof_threshold, 0xFFFFFFFF, 0xFFFFFFFF)
    struct.pack_into("<4f", constants, 64, 0.001, 0.9, 10, 0)
    if profile.route == SPLINE_DEPTH_MOTION_ROUTE or profile.motion_mode:
        struct.pack_into(
            "<2fI", constants, 68, profile.motion_threshold, profile.motion_ramp, profile.motion_mode or 0x2000
        )
    # Match the observed disabled UV transform defaults.
    struct.pack_into("<f", constants, 88, -0.0)
    struct.pack_into("<f", constants, 112, -0.0)
    if profile.transform is not None:
        struct.pack_into("<6f", constants, 80, *profile.transform[0], *profile.transform[1])
    return bytes(constants)


def spline_shaderset(
    folder,
    route=SPLINE_VMT_ROUTE,
    *,
    color_ramp=False,
    atlas_rects=(),
    color_from_alpha=False,
    alpha_in_red=False,
    motion=False,
    blend_frames=True,
    vertex_alpha=True,
    opacity=1,
    transform=False,
):
    enabled = {
        "FOG": route not in UNFOGGED_ROUTES,
        "ADDITIVE": route in ADDITIVE_ROUTES,
        "DEPTH": route in DEPTH_ROUTES,
        "COLOR_RAMP": color_ramp,
        "MOTION": route == SPLINE_DEPTH_MOTION_ROUTE or motion,
        "NO_FRAME_BLEND": not blend_frames,
        "NO_VERTEX_ALPHA": not vertex_alpha,
        "UV_TRANSFORM": transform,
        **card_channels(color_from_alpha, alpha_in_red, color_ramp),
    }
    preamble = "".join(f"#define RESOURCE_SPLINE_{feature} 1\n" for feature, active in enabled.items() if active)
    if opacity != 1:
        preamble += f"#define RESOURCE_SPLINE_OPACITY ({opacity:.9g})\n"
    if atlas_rects:
        from particle_atlas_sheet import shader_preamble

        preamble += shader_preamble(atlas_rects).decode('ascii')
    pixel = compile_hlsl(SHADERS / "spline-card-pixel.hlsl", "ps_5_0", preamble=preamble.encode("ascii"))
    vertex = compile_hlsl(SHADERS / "spline-card-vertex.hlsl", "vs_5_0", preamble=preamble.encode("ascii"))
    identity = shader_identity(pixel, vertex)
    set_guid, ps_guid, vs_guid = (
        int.from_bytes(sha256(f"resource-converter:ptcs:{identity}:{stage}".encode()).digest()[:8], "little")
        for stage in ("set", "pixel", "vertex")
    )
    varyings = 0x0000004472000011 if enabled["FOG"] else 0x0000000472000011
    if enabled["MOTION"]:
        varyings |= 0x0000040000000000
    flags = 0x01000000000000FF
    ps = struct.pack("<QIIIIQQ", flags, 0, 0, len(pixel), 24, varyings, 0)
    vs = struct.pack("<QIIIIQQ", flags, 0, 0, len(vertex), 24, 0x07000001, varyings)
    texture_count = 2 if color_ramp else 1
    header = b"MSW\x03\x01" + struct.pack(
        "<QQHHHBBII", ps_guid, vs_guid, texture_count, 0, 2, 0, 0, 37, 37 + len(ps) + len(pixel)
    )
    path = folder / f"0x{set_guid:016X}.msw"
    path.write_bytes(header + ps + pixel + vs + vertex)
    return path


def spline_material(profile):
    depth = profile.route in DEPTH_ROUTES
    additive = profile.route in ADDITIVE_ROUTES
    blends = (
        ["0xF0138086", "0x138286", "0xF0008286", "0x0", "0xF0138086", "0x0", "0x0", "0x0"]
        if additive
        else [
            "0xF0138286",
            "0xF0138286",
            "0xF0008286",
            "0xF0000000",
            "0xF0138286",
            "0x0",
            "0x80500002",
            "0x0",
        ]
    )
    if profile.route == SPLINE_DEPTH_MOTION_ROUTE or profile.motion_mode:
        blends[1] = "0xF0138286"
    return {
        "shaderType": "ptcs",
        "width": 0,
        "height": 0,
        "depth": 0,
        "glueFlags": f"0x{0x8082 | (0x20000 if depth else 0) | (4 if additive else 0):X}",
        "glueFlags2": "0x0",
        "blendStates": blends,
        "blendStateMask": "0xB" if depth else "0x7",
        "depthStencilFlags": "0x0" if profile.ignore_z else "0x7",
        "rasterizerFlags": "0x2",
        "uberBufferFlags": "0x4",
        "features": "0x75C8DF6F",
        "samplers": "0x1D02",
        "surfaceProp": "default",
        "surfaceProp2": "",
        "$textures": {"0": "albedo"},
        "$textureTypes": {"0": "albedoTexture"},
        **dict.fromkeys(OPAQUE_PASS_FIELDS + ("$textureAnimation",), "0x0"),
    }


def import_spline_vmt(vmt, destination, package_name, material_name, profile=None):
    profile = profile or spline_profile(vmt)
    texture = original_texture(vmt, profile.reference)
    from particle_atlas_sheet import has_sheet, convert_sheet

    original = texture.read_bytes()
    atlas_rects = ()
    animated = has_sheet(original)
    if animated:
        image, txan, atlas_rects = convert_sheet(original, name=texture)
    else:
        image = vtf_to_dds(original, name=texture)
    with TemporaryDirectory(prefix="resource-spline-") as temp:
        folder = Path(temp)
        dds = folder / "albedo.dds"
        dds.write_bytes(image)
        from batch_work_cache import made_dds

        made_dds(dds, 'vtf sheet' if animated else 'vtf', original)
        wrapper = spline_shaderset(
            folder,
            profile.route,
            atlas_rects=atlas_rects,
            color_ramp=profile.color_ramp is not None,
            color_from_alpha=profile.color_from_alpha,
            motion=bool(profile.motion_mode),
            blend_frames=profile.blend_frames,
            alpha_in_red=struct.unpack_from('<I', original, 52)[0] == 8,
            vertex_alpha=profile.vertex_alpha,
            opacity=profile.opacity,
            transform=profile.transform is not None,
        )
        textures = {"0": dds}
        material = spline_material(profile)
        if profile.color_ramp is not None:
            ramp_file = folder / "ramp.dds"
            ramp_file.write_bytes(vtf_to_dds(original_texture(vmt, profile.color_ramp).read_bytes()))
            made_dds(ramp_file, 'vtf', original_texture(vmt, profile.color_ramp).read_bytes())
            textures["1"] = ramp_file
            material["$textures"]["1"] = "ramp"
            material["$textureTypes"]["1"] = "colorRampTexture"
        if animated:
            from import_animated_spline_vmt import save_animated_project

            return save_animated_project(
                destination, package_name, material_name, material, spline_uber(profile), wrapper, textures, txan
            )
        return save_project(destination, package_name, material_name, material, spline_uber(profile), wrapper, textures)
