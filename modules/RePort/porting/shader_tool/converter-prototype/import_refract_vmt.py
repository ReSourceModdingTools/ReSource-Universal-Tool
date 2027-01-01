"""Import masked TF|2 Refract particle VMTs through the S3 live scene-color route."""

from dataclasses import dataclass
from hashlib import sha256
import math
from pathlib import Path, PurePosixPath
import struct
from rut_scratch import TemporaryDirectory

from import_animated_spline_vmt import save_animated_project
from import_spline_vmt import original_texture, vtf_to_dds
from material_creator import OPAQUE_PASS_FIELDS, save_project
from particle_atlas_sheet import has_sheet, shader_preamble, sheet_frames
from particle_vmt import base_texture_reference, read_particle_vmt
from shader_identity import shader_identity
from windows_shader_compiler import compile_hlsl

SHADERS = Path(__file__).resolve().parent
REFRACT_CLEAR = ("Refract VMT", "PTCU", "Masked particle refraction")
REFRACT_BLUR = ("Refract VMT", "PTCU", "Masked particle refraction with four taps")
REFRACT_BLUR_UNMODULATED = ("Refract VMT", "PTCU", "Four-tap masked particle refraction without vertex RGB tint")
REFRACT_WARP = ("Refract VMT", "PTCU", "Four-tap refraction with normal-map alpha")
REFRACT_ADD = ("Refract VMT", "PTCU", "Additive masked particle refraction")
REFRACT_TRAIL = ("Refract VMT", "PTCS", "Refracting particle trail")
REFRACT_VMT_ROUTES = (REFRACT_ADD, REFRACT_TRAIL, REFRACT_CLEAR, REFRACT_BLUR, REFRACT_BLUR_UNMODULATED, REFRACT_WARP)
ROLES = {"1": "normalTexture", "6": "opacityMultiplyTexture"}


@dataclass(frozen=True)
class RefractProfile:
    normal: PurePosixPath
    opacity: PurePosixPath | None
    amount: float
    blur: bool
    ignore_z: bool
    vertex_modulation: bool
    motion: bool = False
    motion_threshold: float = 0.9
    motion_ramp: float = 10.0
    fully_responsive: bool = False
    additive: bool = False
    spline: bool = False

    @property
    def route(self):
        if self.spline:
            return REFRACT_TRAIL
        if self.additive:
            return REFRACT_ADD
        if self.opacity is None:
            return REFRACT_WARP
        if not self.vertex_modulation:
            return REFRACT_BLUR_UNMODULATED
        return REFRACT_BLUR if self.blur else REFRACT_CLEAR


def refract_profile(vmt, *, parsed=None):
    shader, options = read_particle_vmt(vmt) if parsed is None else parsed
    options = options.copy()
    motion_keys = {'$tsaafullyresponsive', '$tsaamotionalphathreshold', '$tsaamotionalpharamp'}
    motion = bool(options.keys() & motion_keys)
    responsive = options.pop('$tsaafullyresponsive', '0')
    try:
        threshold = float(options.pop('$tsaamotionalphathreshold', '0.9'))
        ramp = float(options.pop('$tsaamotionalpharamp', '10'))
    except ValueError as error:
        raise ValueError('Invalid Refract responsive-motion parameters.') from error
    # The ramp is a float shader constant: any finite nonnegative value is representable.
    if (
        responsive not in ('0', '1')
        or not math.isfinite(threshold)
        or not 0 <= threshold <= 1
        or not math.isfinite(ramp)
        or ramp < 0
    ):
        raise ValueError('Invalid Refract responsive-motion parameters.')

    if shader != "refract":
        raise ValueError("Choose a flat TF|2 Refract particle VMT.")

    def flag(key, default="0"):
        value = options.pop(key, default)
        if value not in ("0", "1"):
            raise ValueError(f"Refract {key} must be 0 or 1.")
        return value == "1"

    try:
        amount = float(options.pop("$refractamount"))
        # The engine reads a whole number and limits it to 0 or 1: .5 is no blur, 100 is blur.
        blur = min(max(int(float(options.pop("$bluramount", "0"))), 0), 1)
    except (KeyError, ValueError, OverflowError) as error:
        raise ValueError("Expected numeric Refract amount and blur options.") from error
    if not math.isfinite(amount):
        raise ValueError("Refraction needs a finite amount.")
    for key in ("$vertexcolor", "$translucent", "$forcerefract", "$nofog"):
        if not flag(key):
            raise ValueError(f"Refract particles without {key} 1 have no conversion.")
    modulation = flag("$vertexcolormodulate")
    if not flag("$vertexalpha") and not modulation:
        raise ValueError("Refract particles need $vertexalpha or $vertexcolormodulate.")
    # Particles never write depth and are always drawn from both sides.
    for key in ("$nowritez", "$nocull", "$spritegamma"):
        flag(key)
    spline = options.pop("$splinetype", "0")
    if spline not in ("0", "1", "2"):
        raise ValueError("Refract $splinetype must be 0, 1 or 2.")
    if flag("$disabletsaa"):
        motion = False
    normal = base_texture_reference(options.pop("$normalmap", ""))
    opacity = base_texture_reference(options.pop("$opacitymap")) if "$opacitymap" in options else None
    ignore_z, additive = flag("$ignorez"), flag("$additive")
    if options:
        raise ValueError(f"Unsupported Refract particle directives: {', '.join(sorted(options))}.")
    return RefractProfile(
        normal,
        opacity,
        amount,
        blur == 1,
        ignore_z,
        modulation,
        motion=motion,
        motion_threshold=threshold,
        motion_ramp=ramp,
        fully_responsive=responsive == "1",
        additive=additive,
        spline=spline != "0",
    )


FULL_NORMAL = (2.0, 2.0, 2.0, -1.0, -1.0, -1.0)
LINEAR_VIEWS = {72: 71, 78: 77, 29: 28, 91: 87}  # sRGB view of the same bytes -> linear view


def refract_dds(data):
    """Preserve original texture data while selecting a linear resource view."""
    result = bytearray(vtf_to_dds(data))
    (dxgi,) = struct.unpack_from("<I", result, 128)
    linear = LINEAR_VIEWS.get(dxgi, dxgi)
    if linear not in LINEAR_VIEWS.values():
        raise ValueError("Expected a refraction texture of 8 bits per channel, BC1 or BC3.")
    struct.pack_into("<I", result, 128, linear)
    return bytes(result)


def nmc_range(data):
    """(scale xyz, bias xyz) of a normal map. NMC metadata widens x and y and leaves z to be 1; without it, all 3 are in [0,1]."""
    # The resource table is in VTF 7.3 and newer.
    if struct.unpack_from("<II", data, 4) < (7, 3):
        return FULL_NORMAL
    if len(data) < 80 or 80 + 8 * struct.unpack_from("<I", data, 68)[0] > len(data):
        raise ValueError("Truncated VTF resource table.")
    count = struct.unpack_from("<I", data, 68)[0]
    resources = [struct.unpack_from("<3sBI", data, 80 + 8 * i) for i in range(count)]

    def find(tag):
        return [offset for current, flags, offset in resources if current == tag and flags == 0]

    nmc = find(b"NMC")
    if not nmc:
        return FULL_NORMAL
    image = find(b"\x30\0\0")
    if len(nmc) != 1 or len(image) != 1 or not struct.unpack_from("<I", data, 12)[0] <= nmc[0] <= image[0] - 28:
        raise ValueError("The NMC range of the normal map lies outside its header.")
    offset = nmc[0]
    size, *values = struct.unpack_from("<I6f", data, offset)
    if size != 24 or not all(map(math.isfinite, values)) or values[2] != 0.0 or values[5] != 1.0:
        raise ValueError("Expected NMC X/Y scale and bias with reconstructed Z of one.")
    return values


def refract_uber(amount, decode, *, profile=None):
    uber = bytearray(192)
    struct.pack_into("<f", uber, 8, -0.0)
    struct.pack_into("<f", uber, 32, -0.0)
    struct.pack_into("<4f", uber, 48, 1, 1, 1, amount)
    uber[64:80] = b"\xff" * 16
    if profile is not None and profile.spline:
        struct.pack_into("<2f", uber, 0, 1, 1)  # a trail keeps its alpha and its width to the end
    struct.pack_into("<f", uber, 80, 1.0)
    struct.pack_into("<6f", uber, 84, *decode)
    struct.pack_into("<4f", uber, 108, 1, 1, 1, 1)
    struct.pack_into("<3f", uber, 128, 0.5, 0.5, 1)
    uber[140:176] = b"\xff" * 36
    struct.pack_into("<2f2I", uber, 176, 0.9, 10, 0, 0xFFFFFFFF)
    if profile is not None and profile.motion:
        struct.pack_into(
            '<2fI', uber, 176, profile.motion_threshold, profile.motion_ramp, 0x4000 if profile.fully_responsive else 0
        )
    return bytes(uber)


def refract_shaderset(folder, *, normal_decode, blur=False, vertex_modulation=True, normal_alpha=False, motion=False, rects=(), spline=False):
    preamble = b"#define RESOURCE_REFRACT_BLUR 1\n" if blur else b""
    if not vertex_modulation:
        preamble += b"#define RESOURCE_REFRACT_NO_VERTEX_RGB 1\n"
    if normal_alpha:
        preamble += b"#define RESOURCE_REFRACT_NORMAL_ALPHA 1\n"
    if motion:
        preamble += b"#define RESOURCE_REFRACT_MOTION 1\n"
    if spline:
        if rects:
            raise ValueError("A refracting trail with animation frames has no conversion.")
        preamble += b"#define RESOURCE_REFRACT_SPLINE 1\n#define RESOURCE_SPLINE_SCREEN 1\n"
        if motion:
            preamble += b"#define RESOURCE_SPLINE_MOTION 1\n"
    if rects:
        preamble += shader_preamble(rects)
    if len(normal_decode) != 6 or not all(map(math.isfinite, normal_decode)):
        raise ValueError("Refraction requires the source normal-map decode metadata")

    def vector(values):
        def scalar(value):
            value = format(value, '.9g')
            return value if any(c in value for c in '.eE') else value + '.0'

        return 'float3(' + ','.join(map(scalar, values)) + ')'

    # Normal compression metadata belongs to the source texture. Compile it as
    # literals, as native S3 refraction does, without extending its b0 layout.
    preamble += (
        '#define RESOURCE_REFRACT_DECODE_SCALE ' + vector(normal_decode[:3]) + '\n'
        '#define RESOURCE_REFRACT_DECODE_BIAS ' + vector(normal_decode[3:]) + '\n'
    ).encode()
    pixel = compile_hlsl(SHADERS / "particle-refract-ps.hlsl", "ps_5_0", preamble=preamble)
    vertex = compile_hlsl(SHADERS / ("spline-card-vertex.hlsl" if spline else "particle-refract-vs.hlsl"), "vs_5_0", preamble=preamble)
    identity = shader_identity(pixel, vertex)
    wrapper_guid, ps_guid, vs_guid = (
        int.from_bytes(sha256(f"resource-converter:{'ptcs' if spline else 'ptcu'}:refract:{identity}:{stage}".encode()).digest()[:8], "little")
        for stage in ("set", "pixel", "vertex")
    )
    flags = 0x01000000000000FF
    varyings = 0x0000000472000011 if spline else 0x0000000302000011
    if rects:
        varyings += 1  # 3 texture coordinates in place of 2
    if motion:
        varyings |= 0x0000040000000000
    ps = struct.pack("<QIIIIQQ", flags, 0, 0, len(pixel), 24, varyings, 0)
    vs = struct.pack("<QIIIIQQ", flags, 0, 0, len(vertex), 24, 0x07000001 if spline else 0x03000011, varyings)
    header = b"MSW\x03\x01" + struct.pack(
        "<QQHHHBBII", ps_guid, vs_guid, 2 if normal_alpha else 7, 0, 3, 0, 0, 37, 37 + len(ps) + len(pixel)
    )
    output = folder / f"0x{wrapper_guid:016X}.msw"
    output.write_bytes(header + ps + pixel + vs + vertex)
    return output


def import_refract_vmt(vmt, destination, package_name, material_name, *, parsed=None):
    profile = refract_profile(vmt, parsed=parsed)
    normal = original_texture(vmt, profile.normal).read_bytes()
    roles = {"1": ROLES["1"]} if profile.opacity is None else ROLES
    blend = "0xF0138092" if profile.additive else "0xF0138292"  # source alpha on 1, or on the rest
    material = {
        "shaderType": "ptcs" if profile.spline else "ptcu",
        "width": 0,
        "height": 0,
        "depth": 0,
        "glueFlags": "0x10082",
        "glueFlags2": "0x0",
        "blendStates": [
            blend,
            "0xF0138286",
            "0xF0008286",
            "0xF0000000",
            blend,
            "0x0",
            "0x80500002",
            "0x0",
        ],
        "blendStateMask": "0x7" if profile.motion else "0x5",
        "depthStencilFlags": "0x0" if profile.ignore_z else "0x7",
        "rasterizerFlags": "0x2",
        "uberBufferFlags": "0x2",
        "features": "0x3F5A32B8",
        "samplers": "0x1D0302",
        "surfaceProp": "default",
        "surfaceProp2": "",
        # t0 is the renderer's current refraction input, matching the native material graph.
        "$textures": roles,
        "$textureTypes": roles,
        **dict.fromkeys((*OPAQUE_PASS_FIELDS, "$textureAnimation"), "0x0"),
    }
    with TemporaryDirectory(prefix="resource-refract-") as temp:
        folder = Path(temp)
        rects, txan, original = (), None, normal
        if has_sheet(normal):
            if profile.opacity is not None:
                raise ValueError("A Refract normal map with frames takes its opacity from its own alpha.")
            normal, txan, rects = sheet_frames(normal)
        normal_dds = folder / "normal.dds"
        normal_dds.write_bytes(refract_dds(normal))
        from batch_work_cache import made_dds

        made_dds(normal_dds, 'vtf sheet linear' if rects else 'vtf linear', original)
        textures = {"1": normal_dds}
        if profile.opacity is not None:
            opacity_dds = folder / "opacity.dds"
            opacity_dds.write_bytes(refract_dds(original_texture(vmt, profile.opacity).read_bytes()))
            made_dds(opacity_dds, 'vtf linear', original_texture(vmt, profile.opacity).read_bytes())
            textures["6"] = opacity_dds
        decode = nmc_range(normal)
        wrapper = refract_shaderset(
            folder,
            normal_decode=decode,
            blur=profile.blur,
            vertex_modulation=profile.vertex_modulation,
            normal_alpha=profile.opacity is None,
            motion=profile.motion,
            rects=rects,
            spline=profile.spline,
        )
        constants = refract_uber(profile.amount, decode, profile=profile)
        if txan:
            return save_animated_project(
                destination, package_name, material_name, material, constants, wrapper, textures, txan
            )
        return save_project(destination, package_name, material_name, material, constants, wrapper, textures)
