"""Author the TF|2 detail overlay on the existing S3 opaque skin interface."""

from pathlib import Path

from sknp_instancing import compile_variant
from windows_shader_compiler import compile_hlsl

HERE = Path(__file__).resolve().parent
SOURCE = HERE / "rigid-color-validation/rigid-color-ps.hlsl"


def compile_detail_pixel(
    *,
    emissive=True,
    entity_emissive=False,
    cavity=True,
    ao=True,
    rgb_ao=True,
    vertex_flags=b"",
    color_mode="overlay",
    normal=False,
    masked=True,
    mask_slot=7,
    combined_ao=False,
    instanced=False,
):
    flags = vertex_flags
    if cavity:
        flags += b"#define RESOURCE_RIGID_AO_CAVITY 1\n" if combined_ao else b"#define RESOURCE_COLOR_AO_CAVITY 1\n"
    elif ao:
        flags += b"#define RESOURCE_COLOR_AO 1\n"
    if emissive:
        flags += b"#define RESOURCE_COLOR_EMISSIVE 1\n"
    if entity_emissive:
        flags += b"#define RESOURCE_TF_ENTITY_EMISSIVE 1\n"
    if ao and rgb_ao:
        flags += b"#define RESOURCE_TF_RGB_AO 1\n"
    flags += b"#define RESOURCE_SKIN_DETAIL 1\n"
    if color_mode != "none":
        flags += f"#define RESOURCE_SKIN_DETAIL_{color_mode.upper()} 1\n".encode("ascii")
    if normal:
        flags += b"#define RESOURCE_SKIN_DETAIL_NORMAL 1\n"
    if masked:
        flags += f"#define RESOURCE_SKIN_DETAIL_MASK_REGISTER t{mask_slot}\n".encode("ascii")
    return (compile_variant if instanced else compile_hlsl)(SOURCE, "ps_5_0", preamble=flags)
