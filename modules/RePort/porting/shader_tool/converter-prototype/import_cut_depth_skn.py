"""Generate verified uninstanced SKNP alpha-cut depth and VSM passes."""

from hashlib import sha256
from pathlib import Path
import struct
from rut_scratch import TemporaryDirectory

from import_opaque_fix import EMISSIVE, texture_for_slot
from material_creator import OPAQUE_PASS_FIELDS, save_project
from shader_contract import material_shader, analyze, pass_features, contract_digest, shader_contract
from shader_identity import shader_identity
from windows_shader_compiler import compile_hlsl
from sknp_instancing import compile_variant, cut_depth_stages

HERE = Path(__file__).resolve().parent
ZERO_LINKS = dict.fromkeys((*OPAQUE_PASS_FIELDS, "$textureAnimation"), "0x0")
SOURCE_BLEND = ["0xF0138004"] * 3 + ["0x138004"] + ["0x0"] * 4
SOURCE_STATE = {
    "glueFlags2": "0x0",
    "blendStateMask": "0x4",
    "depthStencilFlags": "0x17",
    "uberBufferFlags": "0x0",
    "features": "0x6D75E0D5",
    "samplers": "0x1D",
}
RENDER_STATES = {
    (False, False): {
        ("0x10200010", "0x6"): "0x10200010",
        ("0x10200010", "0x26"): "0x10200010",
        ("0x10200090", "0x2"): "0x10200090",
        ("0x10200090", "0x22"): "0x10200090",
    },
    (False, True): {("0x10200090", "0x2"): "0x10200090"},
    (True, False): {
        ("0x10200011", "0x16"): "0x10200411",
        ("0x10200010", "0x6"): "0x10200410",
        ("0x10200010", "0x26"): "0x10200410",
        ("0x10200090", "0x2"): "0x10200490",
        ("0x10200090", "0x22"): "0x10200490",
    },
    (True, True): {("0x10200090", "0x2"): "0x10200490"},
}


def cut_depth_profile(data):
    if data.get("shaderType") != "skn":
        return None
    try:
        guid = int(str(data.get("shaderSet", "")), 16)
    except ValueError:
        return None
    masked = '13' in (data.get('$textures') or {})
    name, vsm, contract = None, False, None
    source_glue = data.get("glueFlags")
    if isinstance(source_glue, str) and source_glue.startswith('0x1024'):
        source_glue = source_glue.replace('0x1024', '0x1020', 1)
    glue = RENDER_STATES[masked, vsm].get((source_glue, data.get("rasterizerFlags")))
    roles = {"0": "albedoTexture"} | ({"13": "opacityMultiplyTexture"} if masked else {})
    textures = data.get("$textures")
    expected = SOURCE_STATE | ZERO_LINKS
    if glue == "0x10200411":
        expected["depthStencilFlags"] = "0x7"
    if (
        glue is None
        or data.get("$textureTypes") != roles
        or not isinstance(textures, dict)
        or textures.keys() != roles.keys()
        or data.get("blendStates") != SOURCE_BLEND
        or any(data.get(key) != value for key, value in expected.items())
    ):
        return None
    return guid, name, masked, vsm, contract, glue, roles


def cut_constants(source):
    if len(source) != 224:
        raise ValueError("Expected a 224-byte TF|2 cutout depth Uber.")
    (threshold,) = struct.unpack_from("<f", source, 152)
    if not 0 <= threshold <= 1:
        raise ValueError("Unsupported SKN cutout depth constants.")
    target = bytearray(544)
    target[188:192] = source[152:156]
    return bytes(target)


def write_cut_wrapper(folder, *, masked, vsm, vertex_alpha=False):
    vsm_flag = b"#define RESOURCE_VSM 1\n" if vsm else b""
    mask_flag = b"#define RESOURCE_DEPTH_MASK 1\n" if masked else b""
    if vertex_alpha:
        mask_flag += b"#define RESOURCE_DEPTH_VERTEX_ALPHA 1\n"
    pixel = compile_hlsl(HERE / "skinned-cut-depth-ps.hlsl", "ps_5_0", preamble=vsm_flag + mask_flag)
    vertex_path = HERE / "skinned-depth-vs.hlsl"
    preamble = vsm_flag + mask_flag + b"#define RESOURCE_DEPTH_CUT 1\n"
    vertex = compile_hlsl(vertex_path, "vs_5_0", preamble=preamble)
    instanced_vertex = compile_variant(vertex_path, "vs_5_0", preamble=preamble)
    identity = shader_identity(pixel, vertex, instanced_vertex)
    guid, ps, vs = (
        int.from_bytes(sha256(f"resource:sknp:cut:{identity}:{stage}".encode()).digest()[:8], "little")
        for stage in ("set", "ps", "vs")
    )
    pixel_flags = 0x0000030002000000 if vsm else 0x02000000
    if vertex_alpha:
        pixel_flags |= 0x0000004000000000
    vertex_flags = 0x02005012 if vertex_alpha else 0x02005002
    pixel_stage, vertex_stage = cut_depth_stages(pixel, vertex, instanced_vertex, vertex_flags, pixel_flags, vsm=vsm)
    header = b"MSW\x03\x01" + struct.pack(
        "<QQHHHBBII", ps, vs, 8 if masked else 1, 0, 3, 0, 0, 37, 37 + len(pixel_stage)
    )
    path = folder / f"0x{guid:016X}.msw"
    path.write_bytes(header + pixel_stage + vertex_stage)
    return path


def import_cut_depth_skn(data, source_json, root, destination, package_name, material_name):
    profile = cut_depth_profile(data)
    if profile is None:
        raise ValueError("Unsupported SKN cutout depth material.")
    guid, name, masked, vsm, contract, glue, roles = profile
    wrapper, _ = material_shader(root, data, name + ".msw" if name else None)
    _, vsm, vertex_alpha = pass_features(analyze(wrapper))
    if vsm:
        # The profile matched the depth table; a VSM pass must also map through the VSM table.
        source_glue = data["glueFlags"].replace("0x1024", "0x1020", 1)
        glue = RENDER_STATES[masked, True].get((source_glue, data.get("rasterizerFlags")))
        if glue is None:
            raise ValueError("Unsupported SKN cutout VSM render state.")
    constants = cut_constants(source_json.with_suffix(".uber").read_bytes())
    textures = {
        "7" if slot == "13" else slot: texture_for_slot(root, route, slot, extended=True)
        for slot, route in data["$textures"].items()
    }
    target_roles = {"7" if slot == "13" else slot: role for slot, role in roles.items()}
    material = {
        **SOURCE_STATE,
        **ZERO_LINKS,
        "shaderType": "sknp",
        "glueFlags": glue,
        "features": "0xAC1A5D6F",
        "samplers": "0x1D0300",
        "blendStates": ["0xF0000000" if vsm else "0x0"] * 8,
        "depthStencilFlags": data["depthStencilFlags"],
        "rasterizerFlags": data["rasterizerFlags"],
        "width": 0,
        "height": 0,
        "depth": 0,
        "surfaceProp": data.get("surfaceProp", "default"),
        "surfaceProp2": data.get("surfaceProp2", ""),
        "$textures": target_roles,
        "$textureTypes": target_roles,
    }
    with TemporaryDirectory() as temp:
        wrapper = write_cut_wrapper(Path(temp), masked=masked, vsm=vsm, vertex_alpha=vertex_alpha)
        return save_project(destination, package_name, material_name, material, constants, wrapper, textures)
