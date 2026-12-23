// RUT designed-surface ABI (merge 2026-12-19, research/merge-20261219/SPEC.md section 2, owner P5).
// Shared by every family skeleton (game pixel shader) and the P9 preview wrapper (engine/res/designer/rut_preview_surface.hlsl).
// The composer (modules/ReShader/shader_composer.cpp) reads the RutSurface/RutSurfaceInput members and the rut_blend_* modes
// from this file, so adding a member or a blend mode here is all that is needed to expose it.
#ifndef RUT_SURFACE_HLSLI
#define RUT_SURFACE_HLSLI 1

struct RutSurfaceInput
{
    float2 uv0;
    float2 uv1;
    float3 positionWS;
    float3 normalWS;
    float3 tangentWS;
    float3 bitangentWS;
    float3 viewWS;
    float4 vertexColor;
    float time;
};

struct RutSurface
{
    float3 albedo;
    float3 normalTS;
    float gloss;
    float3 specular;
    float ao;
    float3 emissive;
    float opacity;
};

RutSurface rut_surface(RutSurfaceInput i);

// Resource declaration hooks. The preview wrapper may define them before including this file.
#ifndef RUT_TEXTURE2D
#define RUT_TEXTURE2D(name, index) Texture2D<float4> name : register(t##index)
#endif
#ifndef RUT_SAMPLER
#define RUT_SAMPLER(name, index) SamplerState name : register(s##index)
#endif
#ifndef RUT_PARAM
#define RUT_PARAM(type, name) type name
#endif
// Register of the generated design-parameter constant buffer in the preview. Its layout equals the game material
// buffer (reserved reference prefix, then the design parameters), so Composed::uber_defaults uploads unchanged.
#ifndef RUT_PARAM_REGISTER
#define RUT_PARAM_REGISTER b0
#endif

RutSurface rut_default_surface()
{
    RutSurface s;
    s.albedo = float3(0.5, 0.5, 0.5);
    s.normalTS = float3(0, 0, 1);
    s.gloss = 0;
    s.specular = float3(0.04, 0.04, 0.04);
    s.ao = 1;
    s.emissive = float3(0, 0, 0);
    s.opacity = 1;
    return s;
}

RutSurfaceInput rut_default_input()
{
    RutSurfaceInput i;
    i.uv0 = float2(0, 0);
    i.uv1 = float2(0, 0);
    i.positionWS = float3(0, 0, 0);
    i.normalWS = float3(0, 0, 1);
    i.tangentWS = float3(1, 0, 0);
    i.bitangentWS = float3(0, 1, 0);
    i.viewWS = float3(0, 0, 1);
    i.vertexColor = float4(1, 1, 1, 1);
    i.time = 0;
    return i;
}

// Geometric frame from screen derivatives for families whose vertex stage supplies no normal/tangent.
// The normal faces the viewer independent of the projection handedness.
void rut_derivative_frame(inout RutSurfaceInput i)
{
    float3 dpx = ddx(i.positionWS);
    float3 dpy = ddy(i.positionWS);
    float3 n = normalize(cross(dpy, dpx));
    n *= dot(n, i.viewWS) < 0 ? -1.0 : 1.0;
    float2 dux = ddx(i.uv0);
    float2 duy = ddy(i.uv0);
    float3 t = dpx * duy.y - dpy * dux.y;
    t = t - n * dot(n, t);
    float tl = length(t);
    t = tl > 1e-8 ? t / tl : (abs(n.z) < 0.999 ? normalize(cross(float3(0, 0, 1), n)) : float3(1, 0, 0));
    i.normalWS = n;
    i.tangentWS = t;
    i.bitangentWS = cross(n, t);
}

// Width conversions used by generated port bindings: narrowing truncates, widening broadcasts scalars and fills
// missing vector components with 0 (alpha with 1).
float rut_as_float(float v) { return v; }
float rut_as_float(float2 v) { return v.x; }
float rut_as_float(float3 v) { return v.x; }
float rut_as_float(float4 v) { return v.x; }
float2 rut_as_float2(float v) { return v.xx; }
float2 rut_as_float2(float2 v) { return v; }
float2 rut_as_float2(float3 v) { return v.xy; }
float2 rut_as_float2(float4 v) { return v.xy; }
float3 rut_as_float3(float v) { return v.xxx; }
float3 rut_as_float3(float2 v) { return float3(v, 0); }
float3 rut_as_float3(float3 v) { return v; }
float3 rut_as_float3(float4 v) { return v.xyz; }
float4 rut_as_float4(float v) { return float4(v.xxx, 1); }
float4 rut_as_float4(float2 v) { return float4(v, 0, 1); }
float4 rut_as_float4(float3 v) { return float4(v, 1); }
float4 rut_as_float4(float4 v) { return v; }

// Blend modes (base = what lies below, layer = what is applied). Every rut_blend_<mode> defined here is a valid
// layer blend mode and an option of the blend feature; the composer discovers them from this file.
float4 rut_blend_normal(float4 base, float4 layer) { return layer; }
float4 rut_blend_add(float4 base, float4 layer) { return base + layer; }
float4 rut_blend_subtract(float4 base, float4 layer) { return base - layer; }
float4 rut_blend_multiply(float4 base, float4 layer) { return base * layer; }
float4 rut_blend_divide(float4 base, float4 layer) { return base / max(layer, 1e-5); }
float4 rut_blend_screen(float4 base, float4 layer) { return 1 - (1 - base) * (1 - layer); }
float4 rut_blend_overlay(float4 base, float4 layer)
{
    return base < 0.5 ? 2 * base * layer : 1 - 2 * (1 - base) * (1 - layer);
}
float4 rut_blend_soft_light(float4 base, float4 layer)
{
    return layer < 0.5 ? base - (1 - 2 * layer) * base * (1 - base)
                       : base + (2 * layer - 1) * (sqrt(saturate(base)) - base);
}
float4 rut_blend_hard_light(float4 base, float4 layer) { return rut_blend_overlay(layer, base); }
float4 rut_blend_lighten(float4 base, float4 layer) { return max(base, layer); }
float4 rut_blend_darken(float4 base, float4 layer) { return min(base, layer); }
float4 rut_blend_difference(float4 base, float4 layer) { return abs(base - layer); }
float4 rut_blend_color_dodge(float4 base, float4 layer) { return base / max(1 - layer, 1e-5); }
float4 rut_blend_color_burn(float4 base, float4 layer) { return 1 - (1 - base) / max(layer, 1e-5); }
float4 rut_blend_linear_light(float4 base, float4 layer) { return base + 2 * layer - 1; }

#endif
