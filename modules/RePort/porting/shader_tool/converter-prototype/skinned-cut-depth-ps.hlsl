Texture2D<float4> albedoMap : register(t0);
#ifdef RESOURCE_DEPTH_MASK
Texture2D<float4> opacityMap : register(t7);
#endif
#ifdef RESOURCE_DEPTH_FLOW
Texture2D<float4> flowMap : register(t9);
#ifdef RESOURCE_FLOW_SECOND
Texture2D<float4> flowSecond : register(t11);
#endif
cbuffer Camera : register(b2) { float time : packoffset(c0.x); };
#endif
// S3 reserves s0 for the comparison shadow sampler. Match the color pass's
// ordinary material sampler so alpha coverage uses identical filtering.
SamplerState materialSampler : register(s2);
cbuffer Material : register(b0) {
    float alphaThreshold : packoffset(c11.w);
#ifdef RESOURCE_DEPTH_UV
    float2 transformX : packoffset(c0.x);
    float2 transformY : packoffset(c0.z);
    float2 translation : packoffset(c1.x);
#endif
#ifdef RESOURCE_DEPTH_FLOW
    float2 baseUvX : packoffset(c0.x);
    float2 baseUvY : packoffset(c0.z);
    float2 baseTranslate : packoffset(c1.x);
    float2 flowUvX : packoffset(c3.x);
    float2 flowUvY : packoffset(c3.z);
    float2 flowScroll : packoffset(c4.x);
    float2 flowIntensity : packoffset(c7.x);
#ifdef RESOURCE_FLOW_SECOND
    float2 secondaryUvX : packoffset(c5.x);
    float2 secondaryUvY : packoffset(c5.z);
    float2 secondaryTranslate : packoffset(c6.x);
    float2 flowSecondIntensity : packoffset(c7.z);
#endif
#endif
#ifdef RESOURCE_DEPTH_DITHER
    float materialOpacity : packoffset(c9.x);
#endif
};
#ifndef RESOURCE_DEPTH_ALPHA_THRESHOLD_LITERAL
#define RESOURCE_DEPTH_ALPHA_THRESHOLD_LITERAL alphaThreshold
#endif
#ifdef RESOURCE_DEPTH_DITHER
Texture2D<float> ditherTexture : register(t64);
cbuffer Model : register(b3) { float modelOpacity : packoffset(c6.w); };
#endif
#ifdef RESOURCE_DEPTH_VERTEX_ALPHA
#define COLOR_INPUT centroid float4 modulation : TEXCOORD3,
#else
#define COLOR_INPUT
#endif
#ifdef RESOURCE_VSM
cbuffer Draw : register(b1) { float shadowScale : packoffset(c0.x); };
float4 main(centroid float2 uv : TEXCOORD0, COLOR_INPUT centroid float3 position : TEXCOORD4) : SV_Target0 {
#else
void main(centroid float2 uv : TEXCOORD0
#ifdef RESOURCE_DEPTH_DITHER
          , float4 screenPosition : SV_Position
#endif
#ifdef RESOURCE_DEPTH_VERTEX_ALPHA
          , centroid float4 modulation : TEXCOORD3
#endif
          ) {
#endif
#ifdef RESOURCE_DEPTH_UV
    uv = float2(dot(uv, transformX),dot(uv, transformY)) + translation;
#endif
#ifdef RESOURCE_DEPTH_FLOW
    float2 baseUV = float2(dot(uv, baseUvX), dot(uv, baseUvY)) + baseTranslate;
    float2 flowUV = float2(dot(uv, flowUvX), dot(uv, flowUvY)) + flowScroll * time;
    float2 warp = (flowMap.Sample(materialSampler, flowUV).rg * 2 - 1) * flowIntensity;
#ifdef RESOURCE_FLOW_SECOND
    float2 otherUV = float2(dot(uv, secondaryUvX), dot(uv, secondaryUvY)) + secondaryTranslate * time;
    warp += (flowSecond.Sample(materialSampler, otherUV).rg * 2 - 1) * flowSecondIntensity;
#endif
    uv = baseUV + warp * float2(baseUvX.x, baseUvY.y);
#endif
    float alpha = albedoMap.Sample(materialSampler, uv).a;
#ifdef RESOURCE_DEPTH_MASK
    clip(mad(alpha, opacityMap.Sample(materialSampler, uv).r, -RESOURCE_DEPTH_ALPHA_THRESHOLD_LITERAL));
#else
#ifdef RESOURCE_DEPTH_VERTEX_ALPHA
    clip(mad(alpha, modulation.a, -RESOURCE_DEPTH_ALPHA_THRESHOLD_LITERAL));
#else
    clip(alpha - RESOURCE_DEPTH_ALPHA_THRESHOLD_LITERAL);
#endif
#endif
#ifdef RESOURCE_DEPTH_DITHER
    clip(mad(materialOpacity, modelOpacity, -ditherTexture.Load(int3(int2(screenPosition.xy) & 15, 0))));
#endif
#ifdef RESOURCE_VSM
    return float4(saturate(length(position) * shadowScale), 0, 0, 1);
#endif
}
