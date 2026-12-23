// RUT designer live preview wrapper (merge 2026-12-19, SPEC section 2, owner P9).
// material_preview.cpp compiles: shadow receiver + studio source + studio surface helpers (surfFrame, surfShade)
// + this file + the designer's generated surface code (Composed::preview_hlsl). The preview therefore runs the
// exact rut_surface() that the family skeleton injects into the game pixel shader, lit like every other studio
// preview (sun, viewport shadow, environment, HDR, bloom, tonemap).
//
// Resources are declared without registers; the preview reflects the compiled shader and binds each
// RUT_TEXTURE2D / RUT_SAMPLER index wherever the compiler placed them; the parameter block sits at
// RUT_PARAM_REGISTER (loose RUT_PARAM globals outside a block land in $Globals and are bound by reflection too).
// Macro invocations are declarations and end with ';' in the generated code.
// Defined before rut_surface.hlsli, whose register-bound defaults apply to the game skeletons only.
// RUT_PARAM_REGISTER (the parameter block, Composed::uber_defaults layout) is defined by the preview before this
// file: the first constant buffer register the studio preamble leaves free.
#define RUT_TEXTURE2D(name, index) Texture2D<float4> name
#define RUT_SAMPLER(name, index) SamplerState name
#define RUT_PARAM(type, name) type name
#include "shader_families/rut_surface.hlsli"

// Bound only when the surface reads RutSurfaceInput.time (then the live view animates).
cbuffer RutPreviewFrame
{
    float4 rutPreviewTime; // x seconds
};

cbuffer RutPreviewView
{
    float4 rutPreviewView; // x flat (unlit)
};

struct RutPreviewVertex
{
    float4 p : SV_Position;
    float3 w : TEXCOORD0;
    float3 n : NORMAL;
    float2 uv : TEXCOORD2;
};

RutPreviewVertex rut_preview_vs(float3 p : POSITION, float3 n : NORMAL, float2 uv : TEXCOORD2)
{
    RutPreviewVertex o;
    o.p = editorProject(p);
    o.w = p;
    o.n = n;
    o.uv = uv;
    return o;
}

float4 rut_preview_ps(RutPreviewVertex v) : SV_Target
{
    const float3 geometric = normalize(v.n);
    const float3 V = normalize(eye.xyz - v.w);
    float3 T, B;
    surfFrame(geometric, v.w, v.uv, T, B);
    RutSurfaceInput i;
    i.uv0 = v.uv;
    i.uv1 = v.uv; // studio meshes carry one UV set
    i.positionWS = v.w;
    i.normalWS = geometric;
    i.tangentWS = normalize(T);
    i.bitangentWS = normalize(B);
    i.viewWS = V;
    i.vertexColor = float4(1, 1, 1, 1);
    i.time = rutPreviewTime.x;
    const RutSurface s = rut_surface(i);
    clip(s.opacity > 0 ? 1 : -1); // fully transparent texels are cut; partial opacity draws opaque
    if (rutPreviewView.x > .5)
        return float4(surfUntonemap(max(s.albedo, 0)), 1);
    float3 nts = s.normalTS;
    nts = dot(nts, nts) > 0 ? normalize(nts) : float3(0, 0, 1);
    const float3 N = normalize(T * nts.x + B * nts.y + geometric * nts.z);
    const float rough = clamp(1 - s.gloss, .04, 1);
    return float4(surfShade(v.w, geometric, N, V, max(s.albedo, 0), rough, saturate(s.specular), saturate(s.ao)) +
                      max(s.emissive, 0),
                  1);
}
