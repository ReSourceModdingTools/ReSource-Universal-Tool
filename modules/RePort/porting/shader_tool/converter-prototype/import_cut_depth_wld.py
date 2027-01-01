"""Convert TF|2 opacity-mapped WLD depth materials to S3 WLDC."""

from hashlib import sha256
from pathlib import Path
import struct
from rut_scratch import TemporaryDirectory

from import_cut_depth_skn import SOURCE_BLEND, SOURCE_STATE, ZERO_LINKS
from import_opaque_fix import texture_for_slot
from material_creator import save_project
from shader_contract import material_shader, analyze, pass_features
from shader_identity import shader_identity
from windows_shader_compiler import compile_hlsl

HERE = Path(__file__).resolve().parent
ROUTE = ("WLD", "WLDC", "Opacity-mapped depth prepass, shadow and VSM")
UBER_CONTRACT = "f58e7d1c6141b4f6271cef72b3fe66498951d72d431652553b560d6a06699986"
SOURCE_ROLES = {"0": "albedoTexture", "13": "opacityMultiplyTexture"}
TARGET_ROLES = {"0": "albedoTexture", "7": "opacityMultiplyTexture"}


def cut_depth_wld_profile(data):
    if data.get("shaderType") != "wld":
        return None
    try:
        guid = int(str(data.get("shaderSet", "")), 16)
    except ValueError:
        return None
    vsm = False
    profile = (None, vsm, None)
    state = SOURCE_STATE | ZERO_LINKS
    textures = data.get("$textures")
    roles = data.get("$textureTypes")
    if (
        not isinstance(textures, dict)
        or textures.keys() != SOURCE_ROLES.keys()
        or roles not in (SOURCE_ROLES, dict.fromkeys(SOURCE_ROLES, "unavailable"))
        or data.get("blendStates") != SOURCE_BLEND
        or data.get("glueFlags") not in ("0x10200090", "0x10200010")
        or data.get("rasterizerFlags") not in ("0x2", "0x6", "0x26")
        or any(data.get(key) != value for key, value in state.items())
    ):
        return None
    return guid, profile


def translate_constants(source):
    if len(source) != 224:
        raise ValueError("Expected the 224-byte TF|2 WLD depth Uber.")
    (threshold,) = struct.unpack_from("<f", source, 152)
    if not 0 <= threshold <= 1:
        raise ValueError("Unsupported WLD cutout depth constants.")
    return bytes(144) + struct.pack("<f", 1) + bytes(40) + source[152:156] + bytes(352)


def write_world_cut_depth(folder, *, vsm, mask=True, vertex_alpha=False):
    defines = b"#define RESOURCE_VSM 1\n" if vsm else b""
    coverage = b"#define RESOURCE_DEPTH_MASK 1\n" if mask else b""
    if vertex_alpha:
        defines += b"#define RESOURCE_DEPTH_VERTEX_ALPHA 1\n"
    pixel = compile_hlsl(HERE / "skinned-cut-depth-ps.hlsl", "ps_5_0", preamble=defines + coverage)
    vertex = compile_hlsl(HERE / "world-cut-depth-vs.hlsl", "vs_5_0", preamble=defines)
    dither = (
        b""
        if vsm
        else compile_hlsl(
            HERE / "skinned-cut-depth-ps.hlsl",
            "ps_5_0",
            preamble=defines + coverage + b"#define RESOURCE_DEPTH_DITHER 1\n",
        )
    )
    identity = shader_identity(pixel, dither, vertex)
    guid, ps, vs = (
        int.from_bytes(sha256(f"resource:wldc:cut:{identity}:{stage}".encode()).digest()[:8], "little")
        for stage in ("set", "ps", "vs")
    )
    pixel_flags = 0x0000030002000000 if vsm else 0x02000000
    if vertex_alpha:
        pixel_flags |= 0x4000000000
    if vsm:
        pixel_table = struct.pack("<QIIIIQQ", 0x02010001000000FF, 0, 0, len(pixel), 48, pixel_flags, 0)
        pixel_table += struct.pack("<IIQQ", 0xFFFFFFFF, 0xFFFFFFFF, pixel_flags, 0)
    else:
        pixel_table = struct.pack("<QIIIIQQ", 0x08040004000201FF, 0, 0, len(pixel), 192, pixel_flags, 0)
        pixel_table += struct.pack("<IIQQ", len(dither), 168 + len(pixel), pixel_flags | 1, 0)
        pixel_table += struct.pack("<IIQQ", 0, 0, pixel_flags, 0)
        for flags in (pixel_flags | 0x41, pixel_flags, pixel_flags | 1):
            pixel_table += struct.pack("<IIQQ", 0xFFFFFFFF, 0xFFFFFFFF, flags, 0)
        # Slot 6 shares slot 2's non-dithered cutout shader. Slot 4 is absent.
        pixel_table += struct.pack("<IIQQ", 0, 0, pixel_flags, 0)
        pixel_table += struct.pack("<IIQQ", 0xFFFFFFFF, 0xFFFFFFFF, pixel_flags | 0x41, 0)
    vertex_table = struct.pack(
        "<QIIIIQQ",
        0x01000000000000FF,
        0,
        0,
        len(vertex),
        24,
        0x09000011 if vertex_alpha else 0x09000001,
        pixel_flags | 1,
    )
    header = b"MSW\x03\x01" + struct.pack(
        "<QQHHHBBII", ps, vs, 8, 0, 3, 0, 0, 37, 37 + len(pixel_table) + len(pixel) + len(dither)
    )
    path = folder / f"0x{guid:016X}.msw"
    path.write_bytes(header + pixel_table + pixel + dither + vertex_table + vertex)
    return path


def import_cut_depth_wld(data, source_json, root, destination, package_name, material_name):
    selection = cut_depth_wld_profile(data)
    if selection is None:
        raise ValueError("Unsupported opacity-mapped WLD depth material.")
    guid, (name, vsm, contract) = selection
    wrapper, _ = material_shader(root, data, name + ".msw" if name else None)
    _, vsm, _ = pass_features(analyze(wrapper))
    constants = translate_constants(Path(source_json).with_suffix(".uber").read_bytes())
    textures = {
        target: texture_for_slot(root, data["$textures"][source], source, extended=True)
        for source, target in (("0", "0"), ("13", "7"))
    }
    material = {
        **SOURCE_STATE,
        **ZERO_LINKS,
        "shaderType": "wldc",
        "features": "0xAC1A5D6F",
        "samplers": "0x1D0300",
        "blendStates": ["0xF0000000" if vsm else "0x0"] * 8,
        "glueFlags": data["glueFlags"],
        "rasterizerFlags": data["rasterizerFlags"],
        "width": 0,
        "height": 0,
        "depth": 0,
        "surfaceProp": data.get("surfaceProp", "default"),
        "surfaceProp2": data.get("surfaceProp2", ""),
        "$textures": TARGET_ROLES,
        "$textureTypes": TARGET_ROLES,
    }
    with TemporaryDirectory() as temp:
        wrapper = write_world_cut_depth(Path(temp), vsm=vsm)
        return save_project(destination, package_name, material_name, material, constants, wrapper, textures)
