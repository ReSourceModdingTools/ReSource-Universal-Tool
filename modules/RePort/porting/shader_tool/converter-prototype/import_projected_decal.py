"""Convert the verified TF|2 glass decal to uninstanced S3 RGDU."""

from hashlib import sha256
from pathlib import Path
import struct
from rut_scratch import TemporaryDirectory

from import_opaque_fix import texture_for_slot
from import_translucent_skn import translucent_constants
from import_wld_decal import SOURCE_BLEND, TARGET_BLEND, ZERO_LINKS
from material_creator import OPAQUE_TEXTURE_ROLES, save_project
from shader_contract import material_shader
from skn_translucent_shader import compile_translucent_pixel
from shader_identity import shader_identity
from windows_shader_compiler import compile_hlsl

HERE = Path(__file__).resolve().parent
ROUTE = ("WLD", "RGDU", "Uninstanced projected glass decal (Shot1 layout)")
SOURCE_SHADERSET = 0x88E8252358F5CD51
SOURCE_CONTRACT = "d51c9b797749bd2176c744737e6517e4dd9c2effc5e0a5b2beb829f85dff738c"
SOURCE_WRAPPER = "uberVcolaDecalTransSamp2222_wld.msw"
SHARED_STATE = {
    "glueFlags2": "0x100000",
    "blendStateMask": "0x5",
    "depthStencilFlags": "0x7",
    "rasterizerFlags": "0x16",
    "uberBufferFlags": "0x0",
    "samplers": "0x1D0300",
}


def recognizes_projected_decal(data):
    textures = data.get("$textures")
    return (
        data.get("shaderType") == "wld"
        and data.get("$textureTypes") == OPAQUE_TEXTURE_ROLES
        and isinstance(textures, dict)
        and textures.keys() == OPAQUE_TEXTURE_ROLES.keys()
        and data.get("blendStates") == SOURCE_BLEND
        and data.get("glueFlags") == "0x72000003"
        and data.get("features") == "0x40D33E8F"
        and all(data.get(key) == value for key, value in (SHARED_STATE | ZERO_LINKS).items())
    )


def write_rgdu(folder, *, pixel=None, instanced_pixel=None, texture_count=4):
    if pixel is None:
        pixel = compile_translucent_pixel(opacity_map=False, vertex_alpha=True)
        instanced_pixel = compile_translucent_pixel(opacity_map=False, vertex_alpha=True, instanced=True)
    if instanced_pixel is None:
        raise ValueError("Custom projected pixels require matching native instanced pixel programs.")
    vertex = compile_hlsl(HERE / "projected-decal-vs.hlsl", "vs_5_0")
    instanced_vertex = compile_hlsl(
        HERE / "projected-decal-vs.hlsl", "vs_5_0", preamble=b"#define RESOURCE_PROJECTED_INSTANCED 1\n"
    )
    identity = shader_identity(pixel, vertex, instanced_vertex, instanced_pixel)
    shaderset, ps, vs = (
        int.from_bytes(sha256(f"resource-converter:rgdu:{identity}:{stage}".encode()).digest()[:8], "little")
        for stage in ("set", "pixel", "vertex")
    )
    varyings = 0x0004034002000D01
    from sknp_instancing import color_stages

    ps_header, vs_header = color_stages(
        pixel, vertex, instanced_pixel, instanced_vertex, 0x02000911, varyings, blended=True
    )
    header = b"MSW\x03\x01" + struct.pack("<QQHHHBBII", ps, vs, texture_count, 0, 3, 0, 0, 37, 37 + len(ps_header))
    path = folder / f"0x{shaderset:016X}.msw"
    path.write_bytes(header + ps_header + vs_header)
    return path


def import_projected_decal(data, source_json, root, destination, package_name, material_name):
    if not recognizes_projected_decal(data):
        raise ValueError("Expected the verified TF|2 projected glass decal material.")
    root = root.resolve()
    path, _ = material_shader(root, data, SOURCE_WRAPPER)
    constants = translucent_constants(source_json.with_suffix(".uber").read_bytes(), 544)
    textures = {
        slot: texture_for_slot(root, route, slot, extended=True, allow_bc1_normal=True)
        for slot, route in data["$textures"].items()
    }
    state = {
        **SHARED_STATE,
        **ZERO_LINKS,
        "shaderType": "rgdu",
        "width": 0,
        "height": 0,
        "depth": 0,
        "glueFlags": "0x56000023",
        "blendStates": TARGET_BLEND,
        "features": "0x1F5A92BD",
        "surfaceProp": data.get("surfaceProp", "default"),
        "surfaceProp2": data.get("surfaceProp2", ""),
        "$textures": OPAQUE_TEXTURE_ROLES,
        "$textureTypes": OPAQUE_TEXTURE_ROLES,
    }
    with TemporaryDirectory(prefix="resource-rgdu-") as temporary:
        wrapper = write_rgdu(Path(temporary))
        return save_project(destination, package_name, material_name, state, constants, wrapper, textures)
