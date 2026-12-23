"""Compile Season 3 SKNP variants for the renderer's model instancing ABI."""

from pathlib import Path
import struct

from shader_abi import chunks, signature
from windows_shader_compiler import compile_hlsl_bytes

# The one definition of the batch record; shaders and generated HLSL share it.
INSTANCE_BUFFER = (Path(__file__).resolve().parent / "model-instance.hlsl").read_text(encoding="utf-8")


def build_stage(features, slots):
    from skinned_frame_policy import color_input_flags

    descriptors, payload = bytearray(), bytearray()
    for index, (code, first, second) in enumerate(slots):
        # Aliases take the input contract of the program they point at.
        program = slots[code][0] if isinstance(code, int) and index > code >= 0 else code
        if isinstance(program, (bytes, bytearray)):
            first = color_input_flags(first, program)
        if code is None:
            length = relative = 0xFFFFFFFF
        elif isinstance(code, int):
            if not index > code >= 0:
                raise ValueError('Shader selector alias must reference an earlier slot.')
            length, relative = code, 0
        else:
            length = len(code)
            relative = 24 * (len(slots) - index) + len(payload)
            payload.extend(code)
        descriptors.extend(struct.pack('<IIQQ', length, relative, first, second))
    return struct.pack('<QII', (len(slots) << 56) | features, 0, 0) + descriptors + payload


def has_instance_input(code, profile):
    """Whether the compiled stage really consumes the renderer's instance stream."""
    rows = {(row['semantic'].upper(), row['index']) for row in signature(chunks(code)['ISGN'])}
    return (('COLOR', 1) if profile.startswith('vs_') else ('SV_INSTANCEID', 0)) in rows


def compile_variant(path, profile, *, preamble=b""):
    """Compile the RESOURCE_INSTANCED branch the shader itself declares."""
    path = Path(path)
    define = b"#define RESOURCE_INSTANCED 1\n" + INSTANCE_BUFFER.encode("ascii")
    code = compile_hlsl_bytes(path.read_bytes(), profile, preamble=preamble + define, reuse=True)
    if not has_instance_input(code, profile):
        raise ValueError(f'{path.name} declares no RESOURCE_INSTANCED variant for {profile}.')
    return code


def color_stages(pixel, vertex, instanced_pixel, instanced_vertex, vertex_flags, varyings, *, blended=False):
    """Encode both native ordinary and instanced shader selectors."""
    from skinned_frame_policy import frame_input_flags

    vertex_flags = frame_input_flags(vertex_flags)
    pixel_flags = (varyings, 0)
    instanced_flags = (varyings | 0x40, 0)
    if blended:
        pixel_stage = build_stage(
            0x020002000100FF,
            [
                (pixel, *pixel_flags),
                (instanced_pixel, *instanced_flags),
                (None, *pixel_flags),
                (None, *instanced_flags),
            ],
        )
    else:
        pixel_stage = build_stage(
            0x040004000201FF,
            [
                (pixel, *pixel_flags),
                (0, *pixel_flags),
                (instanced_pixel, *instanced_flags),
                (2, *instanced_flags),
                (None, *pixel_flags),
                (None, *pixel_flags),
                (None, *instanced_flags),
                (None, *instanced_flags),
            ],
        )
    vertex_stage = build_stage(
        0x000200000100FF,
        [
            (vertex, vertex_flags, varyings),
            (instanced_vertex, vertex_flags | 0x40, varyings | 0x40),
        ],
    )
    return pixel_stage, vertex_stage


def depth_stages(pixel, vertex, instanced_vertex, vertex_flags):
    from skinned_frame_policy import position_input_flags

    vertex_flags = position_input_flags(vertex_flags)
    if pixel is None:
        # No pixel program for these unmasked shadow/prepass passes.
        pixel_stage = build_stage(0xFF, [(None, 0, 0)])
        vertex_stage = build_stage(
            0x04000400000201FF,
            [
                (vertex, vertex_flags, 1),
                (0, vertex_flags, 1),
                (instanced_vertex, vertex_flags | 0x40, 1),
                (2, vertex_flags | 0x40, 0x41),
            ],
        )
    else:
        vsm_varyings = 0x30000000000
        pixel_stage = build_stage(0x010001000000FF, [(pixel, vsm_varyings, 0), (None, vsm_varyings, 0)])
        vertex_stage = build_stage(
            0x000200000100FF,
            [
                (vertex, vertex_flags, vsm_varyings | 1),
                (instanced_vertex, vertex_flags | 0x40, vsm_varyings | 1),
            ],
        )
    return pixel_stage, vertex_stage


def cut_depth_stages(pixel, vertex, instanced_vertex, vertex_flags, pixel_flags, *, vsm):
    from skinned_frame_policy import position_input_flags

    vertex_flags = position_input_flags(vertex_flags)
    varyings = pixel_flags | 1
    if vsm:
        pixel_stage = build_stage(0x010001000000FF, [(pixel, pixel_flags, 0), (None, pixel_flags, 0)])
        vertex_stage = build_stage(
            0x000200000100FF,
            [
                (vertex, vertex_flags, varyings),
                (instanced_vertex, vertex_flags | 0x40, varyings),
            ],
        )
    else:
        # Maintain the source cutout test in each enabled depth variant.
        pixel_stage = build_stage(
            0x040004000201FF,
            [
                (pixel, pixel_flags, 0),
                (0, pixel_flags | 1, 0),
                (0, pixel_flags, 0),
                (0, pixel_flags | 0x41, 0),
                (None, pixel_flags, 0),
                (None, pixel_flags | 1, 0),
                (None, pixel_flags, 0),
                (None, pixel_flags | 0x41, 0),
            ],
        )
        vertex_stage = build_stage(
            0x04000400000201FF,
            [
                (vertex, vertex_flags, varyings),
                (0, vertex_flags, varyings),
                (instanced_vertex, vertex_flags | 0x40, varyings),
                (2, vertex_flags | 0x40, varyings | 0x40),
            ],
        )
    return pixel_stage, vertex_stage
