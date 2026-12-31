"""Convert the TF|2 layered transparent window to the S3 lit mesh interface."""

import math
from rut_scratch import TemporaryDirectory
from pathlib import Path
import struct

import dds_header
from import_opaque_fix import texture_for_slot
from import_opaque_skn import write_skin_color_wrapper
from import_translucent_skn import MASKED_ROLES, MASKED_SLOTS, SHARED_STATE, SOURCE_BLEND, TARGET_BLEND, ZERO_LINKS
from import_wld_decal import FLOAT_FIELDS
from material_creator import save_project
from shader_contract import material_shader
from sknp_instancing import compile_variant
from skn_translucent_shader import compile_translucent_pixel
from windows_shader_compiler import compile_hlsl

HERE = Path(__file__).resolve().parent
GUID = 0x942791681799941D
SHADER = "uberLyrDetallOpamDetDtnTransUV4010002200000Samp222222222222_skn.msw"
CONTRACT = "0a1ca65a052aa247a4a7240434b7b5c939096858001f890018b71eee74396aa3"
UBER_CONTRACT = "6d3e57472ad10ec6f08324b1f28170defad86a358b5ee864946aa4f34990d77e"
LAYOUT = "Translucent layered color and detail normal"
EXTRA_ROLES = {
    "14": "detailTexture",
    "15": "detailNormalTexture",
    "22": "layerBlendTexture",
    "23": "albedo2Texture",
    "24": "normal2Texture",
    "25": "gloss2Texture",
    "26": "spec2Texture",
}
SOURCE_ROLES = MASKED_ROLES | EXTRA_ROLES
SLOTS = MASKED_SLOTS | {"14": "8", "15": "9", "22": "12", "23": "13", "24": "14", "25": "15", "26": "16"}
TARGET_ROLES = {SLOTS[slot]: role for slot, role in SOURCE_ROLES.items()}
STATE = SHARED_STATE | ZERO_LINKS | {"glueFlags": "0x56000022", "rasterizerFlags": "0x6"}


def layered_profile(data):
    return (
        data.get("shaderType") == "skn"
        and data.get("features") == "0x40D33E8F"
        and data.get("blendStates") == SOURCE_BLEND
        and data.get("$textureTypes") == SOURCE_ROLES
        and isinstance(data.get("$textures"), dict)
        and data["$textures"].keys() == SOURCE_ROLES.keys()
        and all(data.get(key) == value for key, value in STATE.items())
    )


def layered_constants(source):
    if len(source) != 224:
        raise ValueError("The layered window requires a 224-byte TF|2 Uber.")
    target = bytearray(544)
    fields = FLOAT_FIELDS + ((0, 0, 12), (92, 116, 1))
    for before, after, count in fields:
        size = count * 4
        if not all(map(math.isfinite, struct.unpack_from(f"<{count}f", source, before))):
            raise ValueError("The layered material has a nonfinite Uber field.")
        target[after : after + size] = source[before : before + size]
    (responsive,) = struct.unpack_from("<I", source, 188)
    (glitch,) = struct.unpack_from("<I", source, 196)
    if responsive >= 1 << 15 or glitch not in (0, 0xFFFFFFFF):
        raise ValueError("Unexpected layered window responsive or glitch values.")
    target[220:224] = source[188:192]
    return bytes(target)


def layered_pixel(*, instanced=False):
    return compile_translucent_pixel(
        vertex_alpha=True, instanced=instanced, lighting_flags=b"#define RESOURCE_LAYERED_WINDOW 1\n"
    )


def layered_texture(root, route, slot):
    if slot == "14":
        path = (root / route.replace("\\", "/")).with_suffix(".dds").resolve()
        if not path.is_relative_to(root):
            raise ValueError("The detail texture escapes the source export folder.")
        info = dds_header.read(path)
        if not info.single_2d or info.format != 71:
            raise ValueError("The source detail color must be a BC1 UNORM 2D DDS.")
        return path
    like = {"15": "1", "22": "13", "23": "0", "24": "1", "25": "2", "26": "3"}.get(slot, slot)
    # Admitted detail/layered contracts sample the specular role as sRGB float4;
    # BC7 sRGB preserves that sampling contract and the original payload.
    return texture_for_slot(root, route, like, extended=True, allow_bc7_spec=like == "3")


def import_layered_skn(data, source_json, root, destination, package_name, material_name):
    if not layered_profile(data):
        raise ValueError("This is outside the verified layered window contract.")
    material_shader(root, data, SHADER)
    constants = layered_constants(source_json.with_suffix(".uber").read_bytes())
    textures = {SLOTS[slot]: layered_texture(root, route, slot) for slot, route in data["$textures"].items()}
    state = STATE | {
        "shaderType": "sknp",
        "width": 0,
        "height": 0,
        "depth": 0,
        "features": "0x1F5A92BD",
        "blendStates": [*TARGET_BLEND[:3], "0xF0000000", *TARGET_BLEND[4:]],
        "surfaceProp": data["surfaceProp"],
        "surfaceProp2": data.get("surfaceProp2", ""),
        "$textureTypes": TARGET_ROLES,
        "$textures": TARGET_ROLES,
    }
    with TemporaryDirectory() as temp:
        folder = Path(temp)
        vertex_path = HERE / "skinned-color-validation/skinned-color-vs.hlsl"
        vertex_flags = b"#define RESOURCE_SKIN_VERTEX_COLOR 1\n"
        vertex = compile_hlsl(vertex_path, "vs_5_0", preamble=vertex_flags)
        instanced = (
            layered_pixel(instanced=True),
            compile_variant(vertex_path, "vs_5_0", preamble=vertex_flags),
        )
        wrapper = write_skin_color_wrapper(
            folder, layered_pixel(), vertex, 17, vertex_color=True, instanced=instanced, blended=True
        )
        return save_project(destination, package_name, material_name, state, constants, wrapper, textures)
