"""Convert the verified opacity-cut world color graph to Season 3 WLDC."""

from hashlib import sha256
import json
import math
from pathlib import Path
import struct

from import_cut_color_skn import pak_path_guid
from import_cut_depth_wld import write_world_cut_depth
from import_cut_depth_skn import SOURCE_BLEND, SOURCE_STATE, ZERO_LINKS
from import_opaque_fix import texture_for_slot
from import_wld_decal import SHADERS, SOURCE_ROLES, SLOT_MAP
from material_creator import save_project, publish_project
from rut_scratch import TemporaryDirectory
from shader_contract import material_shader
from shader_identity import shader_identity
from windows_shader_compiler import compile_hlsl_bytes

ROUTE = ("WLD", "WLDC", "Opacity-mapped cutout color and companion passes")
SOURCE_WRAPPER = "uberOpamCutSamp22222_wld.msw"
SOURCE_GUID = 0x1BE1F70EF674A485
SOURCE_CONTRACT = "85b27fdaa82267d13b7adb9f6961419b0100e63bf44b793cf8e4d69bfd2a3289"
UBER_CONTRACT = "ac6f284f1637894cbbab21bf452c2111b707802f17abbce17899556f75740084"
UBER_FIELDS = ((96, 356, 3), (108, 144, 1), (152, 188, 1), (172, 196, 1), (188, 220, 1))
DEPTH_PASSES = (
    ("$depthShadowMaterial", "shadow", "0x26"),
    ("$depthPrepassMaterial", "prepass", "0x6"),
    ("$depthVSMMaterial", "vsm", "0x2"),
    ("$depthShadowTightMaterial", "tightshadow", "0x46"),
)
TARGET_ROLES = {target: SOURCE_ROLES[source] for source, target in SLOT_MAP.items()}
BLEND = ["0xF0000000"] * 8


def cut_color_wld_profile(data):
    if data.get("shaderType") != "wld":
        return None
    depth = data.get("depthStencilFlags")
    if depth not in ("0x5", "0x17"):
        return None
    main = depth == "0x17"
    state = SOURCE_STATE | {
        "glueFlags": "0x72000010" if main else "0x72000000",
        "glueFlags2": "0x100000",
        "depthStencilFlags": depth,
        "features": "0x40D33E8F",
        "samplers": "0x1D0300",
        "rasterizerFlags": "0x6",
        "$depthShadowTightMaterial": "0x0",
        "$textureAnimation": "0x0",
    }
    textures = data.get("$textures")
    name = data.get("name")
    if (
        not isinstance(textures, dict)
        or textures.keys() != SOURCE_ROLES.keys()
        or not isinstance(name, str)
        or not name.isascii()
        or not name
        or "\x00" in name
        or (not main and not name.endswith("_colpass"))
        or data.get("$textureTypes") != SOURCE_ROLES
        or data.get("blendStates") != SOURCE_BLEND
        or any(data.get(key) != value for key, value in state.items())
    ):
        return None
    base = name if main else name.removesuffix("_colpass")
    links = {
        field: pak_path_guid(f"material/depth/{base}_{suffix}_wld.rpak")
        for field, suffix, _ in DEPTH_PASSES
        if suffix != "tightshadow"
    }
    links["$colpassMaterial"] = pak_path_guid(f"material/{base}_colpass_wld.rpak") if main else 0
    try:
        if any(int(str(data.get(field)), 16) != guid for field, guid in links.items()):
            return None
    except ValueError:
        return None
    return depth


def translate_world_color_constants(source):
    if len(source) != 224:
        raise ValueError("Expected the 224-byte TF|2 opacity-cut WLD color Uber.")
    target = bytearray(544)
    for old, new, count in UBER_FIELDS:
        size = count * 4
        if old != 188 and not all(math.isfinite(v) for v in struct.unpack_from(f"<{count}f", source, old)):
            raise ValueError("Expected finite WLD color material constants.")
        target[new : new + size] = source[old : old + size]
    if not 0 <= struct.unpack_from("<f", target, 188)[0] <= 1:
        raise ValueError("Unsupported opacity-cut WLD color constants.")
    return bytes(target)


def write_world_color(folder, *, cut, extra_flags=b'', material_texture_count=8, translucent=False):
    flags = b"#define RESOURCE_WLD_PACKED 1\n#define RESOURCE_WLD_SUN 1\n" b"#define RESOURCE_WLD_REALTIME 1\n"
    if not translucent:
        flags += b'#define RESOURCE_WLD_OPAQUE 1\n'
    flags += extra_flags
    if cut:
        flags += b"#define RESOURCE_WLD_OPAQUE_CUT 1\n"
    source = (SHADERS / "world-decal-indirect-pixel.hlsl").read_bytes()
    pixels = [
        compile_hlsl_bytes(source, "ps_5_0", preamble=flags + dither)
        for dither in (b"", b"#define RESOURCE_WLD_DITHER 1\n")
    ]
    vertex = compile_hlsl_bytes(
        (SHADERS / "world-decal-vertex.hlsl").read_bytes(), "vs_5_0", preamble=flags
    )
    identity = shader_identity(*pixels, vertex)
    guid, pixel_guid = (
        int.from_bytes(
            sha256(f"resource:wldc:color:{identity}:{material_texture_count}:{stage}".encode()).digest()[:8], "little"
        )
        for stage in ("set", "ps")
    )
    vertex_guid = int.from_bytes(sha256(b"resource:wldc:color:vs:" + shader_identity(vertex).encode()).digest()[:8], "little")
    layered = (
        b'RESOURCE_WLD_LAYERED' in extra_flags
        or b'RESOURCE_WLD_ALPHA_LAYER' in extra_flags
        or b'RESOURCE_WLD_VERTEX_ALPHA' in extra_flags
        or b'RESOURCE_WLD_VERTEX_TINT' in extra_flags
    )
    varying = 0x0004434002100D01 if layered else 0x0004430002100D01
    pixel_table = struct.pack("<QII", 0x04020002000001FF, 0, 0)
    for index, pixel in enumerate(pixels):
        relative = 96 - index * 24 + sum(len(code) for code in pixels[:index])
        pixel_table += struct.pack("<IIQQ", len(pixel), relative, varying, 0)
    pixel_table += struct.pack("<IIQQ", 0xFFFFFFFF, 0xFFFFFFFF, varying, 0) * 2
    vertex_table = struct.pack(
        "<QIIIIQQ", 0x01000000000000FF, 0, 0, len(vertex), 24, 0x79000211 if layered else 0x79000201, varying
    )
    header = b"MSW\x03\x01" + struct.pack(
        "<QQHHHBBII",
        pixel_guid,
        vertex_guid,
        material_texture_count,
        0,
        3,
        0,
        0,
        37,
        37 + len(pixel_table) + sum(map(len, pixels)),
    )
    path = folder / f"0x{guid:016X}.msw"
    path.write_bytes(header + pixel_table + b"".join(pixels) + vertex_table + vertex)
    return path


def color_state(data, main):
    return {
        **SOURCE_STATE,
        **ZERO_LINKS,
        "shaderType": "wldc",
        "features": "0x1F5A92BD",
        "blendStates": BLEND,
        "glueFlags": "0x72000010" if main else "0x72000000",
        "glueFlags2": "0x100000",
        "rasterizerFlags": "0x6",
        "depthStencilFlags": "0x17" if main else "0x5",
        "width": 0,
        "height": 0,
        "depth": 0,
        "samplers": "0x1D0300",
        "surfaceProp": data.get("surfaceProp", "default"),
        "surfaceProp2": data.get("surfaceProp2", ""),
        "$textures": TARGET_ROLES,
        "$textureTypes": TARGET_ROLES,
    }


def import_cut_color_wld(data, source_json, root, destination, package_name, material_name):
    selected = cut_color_wld_profile(data)
    if selected is None:
        raise ValueError("Unsupported opacity-cut WLD color material.")
    wrapper, _ = material_shader(root, data, SOURCE_WRAPPER)
    # All eight verified opacity-cut pixel variants share TF2 opaque lighting.
    lighting = b"#define RESOURCE_WLD_TF2_PROBE 1\n"
    constants = translate_world_color_constants(source_json.with_suffix(".uber").read_bytes())
    textures = {
        target: texture_for_slot(root, data["$textures"][source], source, extended=True, allow_bc1_normal=True)
        for source, target in SLOT_MAP.items()
    }
    destination = destination.resolve()
    if destination.exists():
        raise FileExistsError(f"Choose a new project folder: {destination}")
    destination.parent.mkdir(parents=True, exist_ok=True)
    main = selected == "0x17"

    with TemporaryDirectory(prefix=".wldc-", dir=destination.parent) as temporary:
        folder = Path(temporary)
        staged = folder / "project"
        manifest_file = save_project(
            staged,
            package_name,
            material_name,
            color_state(data, main),
            constants,
            write_world_color(folder, cut=main, extra_flags=lighting),
            textures,
        )
        build = json.loads(manifest_file.read_bytes())
        original_entry = build["files"].pop()
        assets = staged / "assets"
        original_path = (assets / original_entry["_path"]).with_suffix(".json")
        original = json.loads(original_path.read_bytes())

        def add_wrapper(wrapper):
            route = f"shaderset/{wrapper.stem}.rpak"
            (assets / route).with_suffix(".msw").write_bytes(wrapper.read_bytes())
            build["files"].append({"_type": "shds", "_path": route, "$guid": wrapper.stem})
            return wrapper.stem

        def add_material(name, state, uber):
            route = f"material/{name}_wldc.rpak"
            path = (assets / route).with_suffix(".json")
            path.write_text(json.dumps(state | {"name": name}, indent=2) + "\n", encoding="utf-8")
            path.with_suffix(".uber").write_bytes(uber)
            build["files"].append({"_type": "matl", "_path": route})
            return route

        sets = {vsm: add_wrapper(write_world_cut_depth(folder, vsm=vsm)) for vsm in (False, True)}
        linked = {}
        roles = {slot: TARGET_ROLES[slot] for slot in ("0", "7")}
        for field, suffix, raster in DEPTH_PASSES:
            vsm = suffix == "vsm"
            child = {
                **SOURCE_STATE,
                **ZERO_LINKS,
                "shaderType": "wldc",
                "shaderSet": sets[vsm],
                "samplers": "0x1D0300",
                "features": "0xAC1A5D6F",
                "blendStates": BLEND if vsm else ["0x0"] * 8,
                "glueFlags": "0x10200090" if vsm else "0x10200010",
                "rasterizerFlags": raster,
                "width": original["width"],
                "height": original["height"],
                "depth": 0,
                "surfaceProp": original["surfaceProp"],
                "surfaceProp2": original["surfaceProp2"],
                "$textures": {slot: original["$textures"][slot] for slot in roles},
                "$textureTypes": roles,
            }
            depth_uber = bytearray(544)
            depth_uber[144:148] = constants[144:148]
            depth_uber[188:192] = constants[188:192]
            linked[field] = add_material(f"{material_name}_depth_{suffix}", child, depth_uber)
        original.update(linked)
        if main:
            colpass = (
                original
                | color_state(data, False)
                | linked
                | {
                    "shaderSet": add_wrapper(write_world_color(folder, cut=False, extra_flags=lighting)),
                    "$textures": original["$textures"],
                    "width": original["width"],
                    "height": original["height"],
                }
            )
            original["$colpassMaterial"] = add_material(f"{material_name}_colpass", colpass, constants)
        original_path.write_text(json.dumps(original, indent=2) + "\n", encoding="utf-8")
        build["files"].append(original_entry)
        build.update(assetsDir=str(destination / "assets"), outputDir=str(destination / "output"))
        manifest_file.write_text(json.dumps(build, indent=2) + "\n", encoding="utf-8")
        publish_project(staged, destination)
    return destination / "build.json"
