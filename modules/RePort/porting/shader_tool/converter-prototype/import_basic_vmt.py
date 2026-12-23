"""Import verified flat TF|2 Basic particle VMTs into Season 3 PTCU."""

from dataclasses import dataclass
from hashlib import sha256
from pathlib import Path, PurePosixPath
import struct
from tempfile import TemporaryDirectory

from import_spline_vmt import original_texture, vtf_to_dds
from material_creator import OPAQUE_PASS_FIELDS, save_project
from particle_vmt import base_texture_reference, read_particle_vmt
from windows_shader_compiler import compile_hlsl
from write_shaderset import write_shaderset

HERE = Path(__file__).resolve().parent
BASIC_UNLIT = ("Basic VMT", "PTCU", "Unlit additive billboard")
BASIC_LIT = ("Basic VMT", "PTCU", "Additive billboard with particle lighting")
BASIC_ALPHA = ("Basic VMT", "PTCU", "Translucent billboard with particle lighting")
BASIC_FOG = ("Basic VMT", "PTCU", "Translucent billboard with particle lighting and vertex fog")
BASIC_UV = ("Basic VMT", "PTCU", "Additive billboard with UV rotation")
BASIC_VMT_ROUTES = (BASIC_UNLIT, BASIC_LIT, BASIC_ALPHA, BASIC_FOG, BASIC_UV)

VERTEX_TINT = {"$vertexalpha": "1", "$vertexcolor": "1"}
ALPHA_STATE = VERTEX_TINT | {"$translucent": "1"}
ADDITIVE_BLEND = ["0xF0138086", "0x138286", "0xF0008286", "0x0", "0xF0138086", "0x0", "0x0", "0x0"]
ALPHA_BLEND = ["0xF0138286", "0xF0138286", "0xF0008286", "0xF0000000", "0xF0138286", "0x0", "0x80500002", "0x0"]
ROTATE_180 = "center .5 .5 scale 1 1 rotate 180 translate 0 0"


@dataclass(frozen=True)
class BasicProfile:
    reference: PurePosixPath
    route: tuple[str, str, str]
    brightness: float = 1

    @property
    def fog(self):
        return self.route == BASIC_FOG

    @property
    def lighting(self):
        return self.route != BASIC_UNLIT

    @property
    def translucent(self):
        return self.route in (BASIC_ALPHA, BASIC_FOG)


def basic_profile(vmt, *, parsed=None):
    shader, values = read_particle_vmt(vmt) if parsed is None else parsed
    if shader != "basic":
        raise ValueError("Choose a flat TF|2 Basic particle VMT.")
    parameters = values.copy()
    reference = base_texture_reference(parameters.pop("$basetexture", ""))
    additive = parameters.pop('$additive', '0')
    translucent = parameters.pop('$translucent', '0')
    fog = parameters.pop('$vertexfogamount', '0')
    multiply = parameters.pop('$muloutputbyalpha', '0')
    transform = parameters.pop('$basetexturetransform', None)
    if any(v not in ('0', '1') for v in (additive, translucent, fog, multiply)):
        raise ValueError('Expected boolean Basic particle flags')
    for key in ('$startfadesize', '$endfadesize'):
        parameters.pop(key, None)  # SpriteCard-only parameters
    if parameters != VERTEX_TINT:
        raise ValueError('Basic shader requires vertex color and alpha')
    if transform is not None:
        if transform != ROTATE_180 or additive != '1':
            raise ValueError('Unsupported particle UV transform')
        return BasicProfile(reference, BASIC_UV, 0.2 if multiply == '1' else 1)
    if additive == '1':
        route = BASIC_LIT if translucent == '1' else BASIC_UNLIT
    elif translucent == '1':
        route = BASIC_FOG if fog == '1' else BASIC_ALPHA
    else:
        raise ValueError('Missing Basic particle blend operation')
    return BasicProfile(reference, route)


def basic_uber(profile):
    buffer = bytearray(128)
    struct.pack_into("<8f", buffer, 0, 0, 20, 10, 20, 99600, 0.0025, profile.fog, profile.translucent)
    struct.pack_into("<3fI", buffer, 32, 0, 1, 0, 0xFFFFFFFF)
    struct.pack_into("<2f2I", buffer, 48, 1, 1, 0xFFFFFFFF, 0xFFFFFFFF)
    struct.pack_into("<3f", buffer, 64, 0.001, 0.9, 10)
    for offset in (88, 112):
        struct.pack_into("<f", buffer, offset, -0.0)
    if profile.route == BASIC_UV:
        struct.pack_into("<f", buffer, 36, profile.brightness)
        struct.pack_into("<6f", buffer, 80, -1, -0.0, 0, -1, 0, 0)
    return bytes(buffer)


def basic_shaderset(folder, profile, atlas_rects=()):
    controls = {
        "NO_FOG": not profile.fog,
        "NO_LIGHTING": not profile.lighting,
        "TRANSLUCENT": profile.translucent,
        "UV_TRANSFORM": profile.route == BASIC_UV,
    }
    preamble = "".join(f"#define RESOURCE_SPRITE_{key} 1\n" for key, on in controls.items() if on).encode("ascii")
    if atlas_rects:
        from particle_atlas_sheet import shader_preamble

        preamble += shader_preamble(atlas_rects)
    pixel = compile_hlsl(HERE / "sprite-card-pixel.hlsl", "ps_5_0", preamble=preamble)
    vertex = compile_hlsl(HERE / "sprite-card-vertex.hlsl", "vs_5_0", preamble=preamble)
    identity = f"particle-basic:{sha256(pixel + vertex).hexdigest()}"
    varyings = 0x0000000472000011
    if profile.lighting:
        varyings |= 0x0000400000000000
    if profile.fog:
        varyings |= 0x0000004000000000
    return write_shaderset(folder, identity, pixel, vertex, particle_varyings=varyings)


def import_basic_vmt(vmt, destination, package_name, material_name, *, parsed=None):
    profile = basic_profile(vmt, parsed=parsed)
    source = original_texture(vmt, profile.reference)
    blend = ALPHA_BLEND if profile.translucent else ADDITIVE_BLEND
    glue = 0x8082 if profile.translucent else 0x8086 if profile.lighting else 0x86
    roles = {"0": "albedoTexture"}
    material = {
        "shaderType": "ptcu",
        "width": 0,
        "height": 0,
        "depth": 0,
        "glueFlags": f"0x{glue:X}",
        "glueFlags2": "0x0",
        "blendStates": blend,
        "blendStateMask": "0x7",
        "depthStencilFlags": "0x7",
        "rasterizerFlags": "0x2",
        "uberBufferFlags": "0x4",
        "features": "0x75C8DF6F",
        "samplers": "0x1D02",
        "surfaceProp": "default",
        "surfaceProp2": "",
        "$textures": roles,
        "$textureTypes": roles,
        **dict.fromkeys((*OPAQUE_PASS_FIELDS, "$textureAnimation"), "0x0"),
    }
    with TemporaryDirectory(prefix="resource-basic-") as temp:
        folder = Path(temp)
        dds = folder / "albedo.dds"
        from particle_atlas_sheet import has_sheet, convert_sheet

        original = source.read_bytes()
        animated = has_sheet(original)
        atlas_rects = ()
        if animated:
            image, txan, atlas_rects = convert_sheet(original)
        else:
            image = vtf_to_dds(original)
        dds.write_bytes(image)
        wrapper = basic_shaderset(folder, profile, atlas_rects)
        if animated:
            from import_animated_spline_vmt import save_animated_project

            return save_animated_project(
                destination, package_name, material_name, material, basic_uber(profile), wrapper, {"0": dds}, txan
            )
        return save_project(
            destination, package_name, material_name, material, basic_uber(profile), wrapper, {"0": dds}
        )
