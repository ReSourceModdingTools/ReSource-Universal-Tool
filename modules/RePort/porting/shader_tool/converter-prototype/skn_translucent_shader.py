"""Author translucent SKNP pixel shaders."""

from pathlib import Path

from windows_shader_compiler import compile_hlsl
from sknp_instancing import compile_variant

BASE_SHADER = Path(__file__).resolve().parent / "rigid-color-validation/rigid-color-ps.hlsl"
MAP_UVS = {
    "albedoTexture": "RESOURCE_ALBEDO_UV",
    "normalTexture": "RESOURCE_NORMAL_UV",
    "glossTexture": "RESOURCE_GLOSS_UV",
    "specTexture": "RESOURCE_SPECULAR_UV",
    "opacityMultiplyTexture": "RESOURCE_OPACITY_UV",
    "emissiveTexture": "RESOURCE_EMISSIVE_UV",
    "aoTexture": "RESOURCE_AO_UV",
    "cavityTexture": "RESOURCE_CAVITY_UV",
}


def compile_translucent_pixel(
    *,
    opacity_map=True,
    ao=False,
    cavity=False,
    emissive=False,
    scalar_ao=False,
    feedback=True,
    additive=False,
    vertex_alpha=False,
    alpha_discard=False,
    premultiplied=False,
    vertex_tint=False,
    entity_fade=False,
    instanced=False,
    lighting_flags=b"",
    uv1_maps=(),
):
    variants = {
        "RESOURCE_TRANSLUCENT": True,
        "RESOURCE_TRANSLUCENT_OPACITY_MAP": opacity_map,
        "RESOURCE_TRANSLUCENT_NO_FEEDBACK": not feedback,
        "RESOURCE_TRANSLUCENT_ADDITIVE": additive,
        "RESOURCE_TRANSLUCENT_ALPHA_DISCARD": alpha_discard,
        "RESOURCE_TRANSLUCENT_PREMULTIPLIED": premultiplied,
        "RESOURCE_TRANSLUCENT_ENTITY_FADE": entity_fade,
        "RESOURCE_VERTEX_COLOR_ALPHA": vertex_alpha,
        "RESOURCE_VERTEX_COLOR_TINT": vertex_tint,
        "RESOURCE_VERTEX_COLOR_AO": entity_fade,
        "RESOURCE_TF_ENTITY_DIFFUSE": entity_fade,
        "RESOURCE_TF_RGB_AO": ao and not scalar_ao,
        "RESOURCE_COLOR_EMISSIVE": emissive,
        "RESOURCE_SURFACE_UV": bool(uv1_maps),
    }
    if cavity and ao:
        variants["RESOURCE_RIGID_AO_CAVITY" if emissive and not premultiplied else "RESOURCE_COLOR_AO_CAVITY"] = True
    else:
        variants.update(RESOURCE_COLOR_CAVITY=cavity, RESOURCE_COLOR_AO=ao)
    uvs = "".join(
        f"#define {name} {'surfaceUV' if role in uv1_maps else 'input.uv'}\n" for role, name in MAP_UVS.items() if uv1_maps
    )
    preamble = lighting_flags + uvs.encode("ascii") + "".join(f"#define {name} 1\n" for name, on in variants.items() if on).encode("ascii")
    return (compile_variant if instanced else compile_hlsl)(BASE_SHADER, "ps_5_0", preamble=preamble)
