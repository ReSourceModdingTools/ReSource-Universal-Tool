"""Standalone opaque unlit SKN materials using the S3 unlit shader interface."""

from hashlib import sha256
import math
from pathlib import Path
import struct

import dds_header
from convert_shader import SKIN_VSM_CONTRACT
from import_opaque_fix import FOUR_MAP, texture_for_slot
from import_opaque_skn import SkinLayout, color_state, depth_state, matches_skin_layout, save_skin_graph
from shader_contract import material_shader
from sknp_instancing import color_stages, compile_variant
from shader_identity import shader_identity
from windows_shader_compiler import compile_hlsl
from write_shaderset import write_shaderset

HERE = Path(__file__).resolve().parent
ROLES = {"0": "albedoTexture", "1": "unavailable", "2": "unavailable", "3": "unavailable"}
LAYOUTS = (
    SkinLayout(
        0x84E369044228CDB3,
        "uberUnlitSamp2222_skn.msw",
        frozenset({"6cf4456af6012ee6bda5647d928d25779c8aca2ceab80ab8a42e980ea5dc5d83"}),
        FOUR_MAP.slots,
        ROLES,
        4,
        b"",
        "Opaque unlit color",
    ),
    SkinLayout(
        0x700CC9DE6A5A0D57,
        "uberUnlitEmitSamp22222_skn.msw",
        frozenset({"4b118220a2a7b4079f1c8927d8b6db43f06282f6fb665072b1c30c923ab2f204"}),
        FOUR_MAP.slots | {"4": "4"},
        ROLES | {"4": "emissiveTexture"},
        5,
        b"#define RESOURCE_UNLIT_EMISSIVE 1\n",
        "Opaque unlit color with emissive",
    ),
    SkinLayout(
        0x767D92CCD0953F46,
        "uberUnlitVcoltUv1atUV21000Samp2222_skn.msw",
        frozenset({"de8030479528f047958f1a1e37586a1dd2b184be090e4c916af2ee98f9c18889"}),
        FOUR_MAP.slots,
        ROLES,
        4,
        b"#define RESOURCE_UNLIT_SCROLL_TINT 1\n",
        "Opaque unlit scrolling color with vertex tint",
        vertex_color=True,
    ),
    SkinLayout(
        0x538E3C1125F1CE81,
        "uberUnlitAoCavEmitEmulEefUvd1Uv1sUv1dUv1atUv2atUV4000012003Samp222222222_skn.msw",
        frozenset({"12808ccbd8f5dc5f1da9d57b03a03433461c337bd3a7aff1968d77f420ab1a6c"}),
        FOUR_MAP.slots | {"4": "4", "11": "5", "12": "6", "17": "10", "18": "11"},
        ROLES
        | {
            "4": "emissiveTexture",
            "5": "unavailable",
            "6": "unavailable",
            "10": "emissiveMultiplyTexture",
            "11": "uvDistortionTexture",
        },
        12,
        b"#define RESOURCE_UNLIT_EMISSIVE 1\n#define RESOURCE_UNLIT_EMISSIVE_DISTORT 1\n",
        "Opaque unlit emissive with UV distortion and edge fade",
    ),
)
UBER_FIELDS = ((88, 204, 4), (96, 356, 12), (160, 372, 12), (188, 220, 4))


def unlit_profile(data):
    if data.get("glueFlags") != "0x10000000" or data.get("rasterizerFlags") != "0x6":
        return None
    normalized = data | {"glueFlags": "0x56000020"}
    if data.get("glueFlags2") == "0x0":
        normalized = normalized | {"glueFlags2": "0x100000"}
    from shader_contract import identified_layouts

    matches = [layout for layout in LAYOUTS if matches_skin_layout(normalized, layout)]
    return next(iter(identified_layouts(data, matches)), None)


def unlit_constants(source, layout=None):
    if len(source) != 224:
        raise ValueError("Expected the original 224-byte SKN unlit Uber.")
    target = bytearray(544)
    animated = ()
    if layout and b'RESOURCE_UNLIT_EMISSIVE_DISTORT' in layout.flags:
        animated = ((0, 0, 72), (72, 120, 8), (132, 168, 12))
    elif layout and b'RESOURCE_UNLIT_SCROLL_TINT' in layout.flags:
        animated = ((0, 0, 24),)
    for before, after, size in (*UBER_FIELDS, *animated):
        target[after : after + size] = source[before : before + size]
    floats = (
        *struct.unpack_from("<f", source, 88),
        *struct.unpack_from("<3f", source, 96),
        *struct.unpack_from("<3f", source, 160),
        *(v for before, _, size in animated for v in struct.unpack_from(f"<{size // 4}f", source, before)),
    )
    if not all(map(math.isfinite, floats)) or struct.unpack_from("<I", source, 188)[0] >= 32768:
        raise ValueError("The TF|2 Uber does not match the verified SKN unlit layout.")
    return bytes(target)


def unlit_wrapper(folder, layout):
    pixel = compile_hlsl(HERE / "skinned-unlit-ps.hlsl", "ps_5_0", preamble=layout.flags)
    vertex_flags = b"#define RESOURCE_SKIN_VARIABLE_WEIGHTS 1\n"
    if b'RESOURCE_UNLIT_EMISSIVE_DISTORT' in layout.flags:
        vertex_flags += b"#define RESOURCE_SKIN_HOLOGRAM 1\n"
    else:
        vertex_flags += b"#define RESOURCE_SKIN_UNLIT 1\n"
    if layout.vertex_color:
        vertex_flags += b"#define RESOURCE_SKIN_VERTEX_COLOR 1\n"
    vertex_path = HERE / "skinned-color-validation/skinned-color-vs.hlsl"
    vertex = compile_hlsl(vertex_path, "vs_5_0", preamble=vertex_flags)
    instanced_vertex = compile_variant(vertex_path, "vs_5_0", preamble=vertex_flags)
    digest = shader_identity(pixel, vertex, instanced_vertex)
    guid, ps, vs = (
        int.from_bytes(sha256(f"resource:sknp:unlit:{digest}:{stage}".encode()).digest()[:8], "little")
        for stage in ("set", "ps", "vs")
    )
    flags = 0x0004030002000001
    vs_inputs = 0x02005002
    if layout.vertex_color:
        flags |= 0x0000004000000000
        vs_inputs |= 0x10
    if b'RESOURCE_UNLIT_EMISSIVE_DISTORT' in layout.flags:
        vs_inputs |= 0x200

    # The unlit PS consumes material/camera data and vertex outputs only.
    pixel_stage, vertex_stage = color_stages(pixel, vertex, pixel, instanced_vertex, vs_inputs, flags, blended=True)
    header = b"MSW\x03\x01" + struct.pack(
        "<QQHHHBBII", ps, vs, layout.pixel_count, 0, 3, 0, 0, 37, 37 + len(pixel_stage)
    )
    path = folder / f"0x{guid:016X}.msw"
    path.write_bytes(header + pixel_stage + vertex_stage)
    return path


def unlit_depth_wrapper(folder, contract):
    vsm = contract == SKIN_VSM_CONTRACT
    flags = b"#define RESOURCE_DEPTH_VARIABLE_WEIGHTS 1\n"
    if vsm:
        flags += b"#define RESOURCE_VSM 1\n"
    vertex_path = HERE / "skinned-depth-vs.hlsl"
    vertex = compile_hlsl(vertex_path, "vs_5_0", preamble=flags)
    instanced_vertex = compile_variant(vertex_path, "vs_5_0", preamble=flags)
    pixel = compile_hlsl(HERE / "rigid-vsm-ps.hlsl", "ps_5_0") if vsm else None
    return write_shaderset(
        folder, f"unlit:variable:{contract}", pixel, vertex, depth_inputs=0x5002, instanced_vertex=instanced_vertex
    )


def unlit_depth_state(glue, raster, contract):
    return depth_state(glue, raster, contract) | {
        "glueFlags": "0x10200480" if contract == SKIN_VSM_CONTRACT else "0x10200400",
        "glueFlags2": "0x0",
        "features": "0x495DC9C",
        "samplers": "0x0",
        "rasterizerFlags": {"0x22": "0x26", "0x42": "0x46"}.get(raster, raster),
    }


def unlit_texture(root, route, slot, layout):
    if b'RESOURCE_UNLIT_SCROLL_TINT' in layout.flags and slot == "0":
        base = Path(root).resolve()
        path = (base / route.replace("\\", "/")).with_suffix(".dds").resolve()
        if not path.is_relative_to(base):
            raise ValueError("The scrolling albedo texture escapes the TF|2 export folder.")
        info = dds_header.read(path)
        if not info.single_2d or info.format != 29:
            raise ValueError("The scrolling albedo must use the original RGBA8 sRGB DDS.")
        return path
    slot = {"17": "4", "18": "1"}.get(slot, slot)
    return texture_for_slot(root, route, slot, extended=True, allow_bc1_normal=True)


def import_unlit_skn(data, source_json, root, destination, package_name, material_name):
    layout = unlit_profile(data)
    if layout is None:
        raise ValueError("The TF|2 material does not match a verified opaque unlit SKN contract.")
    source_shader, _ = material_shader(root, data, layout.shader)
    constants = unlit_constants(source_json.with_suffix(".uber").read_bytes(), layout)
    textures = {
        layout.slots[slot]: unlit_texture(root, route, slot, layout) for slot, route in data["$textures"].items()
    }
    state = color_state(data, layout) | {"glueFlags": "0x10000400", "glueFlags2": "0x0"}
    return save_skin_graph(
        destination,
        package_name,
        material_name,
        state,
        constants,
        textures,
        source_shader,
        lambda folder: unlit_wrapper(folder, layout),
        depth_builder=unlit_depth_wrapper,
        depth_material=unlit_depth_state,
    )
