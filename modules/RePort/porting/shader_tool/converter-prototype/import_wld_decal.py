"""Convert the verified TF|2 opacity-mapped world decal to S3 WLDU."""

from hashlib import sha256
import math
from pathlib import Path
import struct
from rut_scratch import TemporaryDirectory

import dds_header
from material_creator import OPAQUE_PASS_FIELDS, save_project
from shader_contract import material_shader
from shader_identity import shader_identity
from windows_shader_compiler import compile_hlsl

SHADERS = Path(__file__).resolve().parents[1] / "conversion-contracts/wld-standalone-review"
SOURCE_GUID = 0x83A1C88C5CD6973A
SOURCE_WRAPPER = "uberVcolaOpamDecalTransSamp22222_wld.msw"
SOURCE_CONTRACT = "8228928b4e1930aa87084b930c3ce118ce73ab7f7c2e6e171870071ca08eb95e"
UBER_LAYOUT = "9dadca1fdb2d0591c471909f5a34511f592458759cfd4cf8dcedbddf5f6d36cf"
ZERO_LINKS = dict.fromkeys(OPAQUE_PASS_FIELDS + ("$textureAnimation",), "0x0")
SOURCE_ROLES = {
    "0": "albedoTexture",
    "1": "normalTexture",
    "2": "glossTexture",
    "3": "specTexture",
    "13": "opacityMultiplyTexture",
}
SLOT_MAP = {"0": "0", "1": "1", "2": "2", "3": "3", "13": "7"}
SHARED_STATE = {
    "glueFlags": "0x72000003",
    "glueFlags2": "0x0",
    "blendStateMask": "0x5",
    "depthStencilFlags": "0x7",
    "rasterizerFlags": "0x16",
    "uberBufferFlags": "0x0",
    "samplers": "0x1D0300",
}
SOURCE_BLEND = ["0xF0138286", "0xF0138286", "0xF0008286", "0x138286"] + ["0x0"] * 4
TARGET_BLEND = ["0xF0138286", "0xF0138286", "0xF0008286", "0xF0000000", "0xF0138286", "0x0", "0x80500002", "0x0"]
FLOAT_FIELDS = (
    (96, 356, 3),  # albedo tint
    (108, 144, 1),  # opacity
    (112, 148, 1),  # modulate specular with alpha
    (128, 164, 1),  # modulate emissive with alpha
    (172, 196, 1),  # shadow bias
    (180, 212, 1),  # motion alpha threshold
    (184, 216, 1),  # motion alpha ramp
    (192, 204, 1),  # depth-of-field opacity luminance scale
)


def recognizes_wld_decal(data):
    return (
        data.get("shaderType") == "wld"
        and data.get("$textureTypes") == SOURCE_ROLES
        and isinstance(data.get("$textures"), dict)
        and data["$textures"].keys() == SOURCE_ROLES.keys()
        and data.get("blendStates") == SOURCE_BLEND
        and data.get("features") == "0x40D33E8F"
        and all(data.get(key, "0x0") == value for key, value in ZERO_LINKS.items())
        and all(
            (data.get(key) in ("0x0", "0x100000") if key == "glueFlags2" else data.get(key) == value)
            for key, value in SHARED_STATE.items()
        )
    )


def translate_decal_constants(source):
    if len(source) != 224:
        raise ValueError("Expected the 224-byte TF|2 WLD decal constants layout.")
    target = bytearray(544)
    for source_offset, target_offset, count in FLOAT_FIELDS:
        values = struct.unpack_from(f"<{count}f", source, source_offset)
        if not all(math.isfinite(value) for value in values):
            raise ValueError("Expected finite WLD decal material constants.")
        size = 4 * count
        target[target_offset : target_offset + size] = source[source_offset : source_offset + size]
    target[220:224] = source[188:192]
    # Apex's additional static shadow bias remains zero, like the matched native decal.
    return bytes(target)


def source_texture(root, route, slot):
    if not isinstance(route, str) or not route.lower().endswith(".rpak"):
        raise ValueError(f"Expected the original TF|2 texture reference in WLD slot {slot}.")
    path = (root / Path(route.replace("\\", "/"))).with_suffix(".dds").resolve(strict=True)
    if not path.is_relative_to(root):
        raise ValueError(f"The TF|2 texture in WLD slot {slot} escapes the export folder.")
    info = dds_header.read(path)
    expected = {"0": 72, "3": 72, "1": 83}.get(slot, 80)
    valid = info.single_2d and info.format == expected
    if not valid:
        raise ValueError(f"DDS format in WLD slot {slot} differs from the verified decal inputs.")
    return path


def write_wldu(folder):
    pixel = compile_hlsl(
        SHADERS / "world-decal-indirect-pixel.hlsl",
        "ps_5_0",
        preamble=b"#define RESOURCE_WLD_SUN 1\n#define RESOURCE_WLD_REALTIME 1\n",
    )
    vertex = compile_hlsl(SHADERS / "world-decal-vertex.hlsl", "vs_5_0")
    fingerprint = shader_identity(pixel, vertex)
    set_guid, ps_guid, vs_guid = (
        int.from_bytes(sha256(f"resource-converter:wldu:{fingerprint}:{stage}".encode()).digest()[:8], "little")
        for stage in ("set", "pixel", "vertex")
    )
    varyings = 0x0004434002100D01
    pixel_table = struct.pack("<QIIIIQQ", 0x02010001000000FF, 0, 0, len(pixel), 48, varyings, 0) + struct.pack(
        "<IIQQ", 0xFFFFFFFF, 0xFFFFFFFF, varyings, 0
    )
    vertex_table = struct.pack("<QIIIIQQ", 0x01000000000000FF, 0, 0, len(vertex), 24, 0x72000911, varyings)
    header = b"MSW\x03\x01" + struct.pack(
        "<QQHHHBBII", ps_guid, vs_guid, 8, 0, 3, 0, 0, 37, 37 + len(pixel_table) + len(pixel)
    )
    path = folder / f"0x{set_guid:016X}.msw"
    path.write_bytes(header + pixel_table + pixel + vertex_table + vertex)
    return path


def import_wld_decal(data, source_json, root, destination, package_name, material_name):
    if not recognizes_wld_decal(data):
        raise ValueError("This material does not match the validated opacity-mapped TF|2 WLD decal.")
    wrapper, _ = material_shader(root, data, SOURCE_WRAPPER)
    constants = translate_decal_constants(source_json.with_suffix(".uber").read_bytes())
    textures = {target: source_texture(root, data["$textures"][slot], slot) for slot, target in SLOT_MAP.items()}
    roles = {target: SOURCE_ROLES[slot] for slot, target in SLOT_MAP.items()}
    target = {
        **SHARED_STATE,
        **ZERO_LINKS,
        "shaderType": "wldu",
        "width": 0,
        "height": 0,
        "depth": 0,
        "blendStates": TARGET_BLEND,
        "features": "0x1F5A92BD",
        "surfaceProp": data.get("surfaceProp", "default"),
        "surfaceProp2": data.get("surfaceProp2", ""),
        "$textures": roles,
        "$textureTypes": roles,
    }
    with TemporaryDirectory() as scratch:
        return save_project(
            destination, package_name, material_name, target, constants, write_wldu(Path(scratch)), textures
        )
