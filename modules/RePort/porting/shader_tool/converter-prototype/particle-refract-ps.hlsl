// Season 3 scene-color refraction with original TF|2 normal range metadata.
cbuffer Material : register(b0) {
    float3 refractTint : packoffset(c3);
    float refractScale : packoffset(c3.w);
#ifdef RESOURCE_REFRACT_MOTION
    float motionThreshold : packoffset(c11);
    float motionRamp : packoffset(c11.y);
    uint motionResponsive : packoffset(c11.z);
#endif
}
cbuffer Camera : register(b2) {
    float2 reciprocalSize : packoffset(c38.z);
    float2 viewportScale : packoffset(c43);
#ifdef RESOURCE_REFRACT_MOTION
    float2 inverseViewportScale : packoffset(c43.z);
#endif
}

SamplerState refractSampler : register(s0);
SamplerState surfaceSampler : register(s2);
Texture2D<float4> refractTexture : register(t0);
Texture2DArray<float4> normalTexture : register(t1);
#ifndef RESOURCE_REFRACT_NORMAL_ALPHA
Texture2DArray<float4> opacityMultiplyTexture : register(t6);
#endif

float3 refractAt(float2 screenUV, float2 viewportLimit) {
    return refractTexture.Sample(refractSampler, min(screenUV, viewportLimit)).rgb;
}

void main(
#ifdef RESOURCE_PARTICLE_ATLAS_RECTS
          float3 frameUV : TEXCOORD0,
#else
          float2 uv : TEXCOORD0,
#endif
#ifdef RESOURCE_REFRACT_SPLINE
          nointerpolation uint2 frames : TEXCOORD1, float4 tint : COLOR0, float4 projected : TEXCOORD2,
#else
          float4 tint : COLOR0, float3 projected : TEXCOORD2,
#endif
#ifdef RESOURCE_REFRACT_MOTION
          float4 previousClip : TEXCOORD4, out float4 motion : SV_Target1,
#endif
          float4 position : SV_Position, out float4 color : SV_Target0, out float4 focus : SV_Target4) {
#ifdef RESOURCE_PARTICLE_ATLAS_RECTS
    float2 uv = resourceAtlasUV(frameUV.xy, uint(frameUV.z + 0.5));
#endif
    float4 stored = normalTexture.Sample(surfaceSampler, float3(uv, 0));
#ifdef RESOURCE_REFRACT_NORMAL_ALPHA
    float opacity = stored.a;
#else
    float opacity = opacityMultiplyTexture.Sample(surfaceSampler, float3(uv, 0)).r;
#endif
    float3 normal = mad(stored.rgb, RESOURCE_REFRACT_DECODE_SCALE, RESOURCE_REFRACT_DECODE_BIAS);
    float2 offset = normal.xy * rsqrt(dot(normal, normal));
    float distortion = (refractScale * opacity) * tint.a;
    float2 screenUV = mad(offset, viewportScale * distortion, projected.xy / projected.z);
    float2 halfPixel = 0.5 * reciprocalSize;
    float2 upperClamp = mad(-0.5, reciprocalSize, viewportScale);
#ifdef RESOURCE_REFRACT_NO_VERTEX_RGB
    float3 modulation = refractTint;
#else
    float3 modulation = mad(tint.a, mad(refractTint, tint.rgb, -1.0), 1.0);
#endif
#ifdef RESOURCE_REFRACT_BLUR
    float2 taps = halfPixel * tint.a;
    float3 samples = refractAt(mad(-halfPixel, tint.a, screenUV), upperClamp);
    samples += refractAt(screenUV + taps * float2(-1.0, 1.0), upperClamp);
    samples += refractAt(screenUV + taps * float2(1.0, -1.0), upperClamp);
    samples += refractAt(mad(halfPixel, tint.a, screenUV), upperClamp);
    color = float4(0.25 * (modulation * samples), opacity);
#else
    color = float4(modulation * refractAt(screenUV, upperClamp), opacity);
#endif
    focus = float4(0.0, 0.0, 0.0, opacity);
#ifdef RESOURCE_REFRACT_MOTION
    float coverage = saturate((opacity * tint.a - motionThreshold) * motionRamp);
    float2 previousUV = previousClip.xy / previousClip.w * float2(0.5,-0.5) + 0.5;
    float2 delta = position.xy * reciprocalSize * inverseViewportScale - previousUV;
    float encodedY = asfloat((asuint(delta.y * 1024.0) & 0xffff8000u) | motionResponsive);
    motion = float4(coverage * 1024.0 * delta.x, coverage * encodedY, 0.0, coverage);
#endif
}
