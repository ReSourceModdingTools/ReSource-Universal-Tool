// Season 3 PTCS unlit translucent and additive spline variants.
cbuffer Material : register(b0) {
    float depthFeather : packoffset(c2.x);
    float brightness : packoffset(c2.y);
    float addSelf : packoffset(c2.z);
    float dofScale : packoffset(c3);
    float dofThreshold : packoffset(c3.y);
    float alphaCutoff : packoffset(c4);
#ifdef RESOURCE_SPLINE_MOTION
    float motionThreshold : packoffset(c4.y);
    float motionRamp : packoffset(c4.z);
    uint motionResponsive : packoffset(c4.w);
#endif
#ifdef RESOURCE_SPLINE_UV_TRANSFORM
    float4 uvTransform : packoffset(c5);
    float2 uvOffset : packoffset(c6);
#endif
}
cbuffer ParticleDraw : register(b1) {
    float nearEnd : packoffset(c0);
    float4 dofParams : packoffset(c1);
    uint branchFlags : packoffset(c2.w);
    float erosionHardness : packoffset(c3.w);
}
cbuffer Camera : register(b2) {
    float nearPlane : packoffset(c41.z);
    float minDepth : packoffset(c42);
#ifdef RESOURCE_SPLINE_MOTION
    float2 inverseTargetSize : packoffset(c38.z);
    float2 inverseViewportScale : packoffset(c43.z);
#endif
}
cbuffer TileDraw : register(b10) {
    uint tilesX : packoffset(c0.x);
    uint compositeId : packoffset(c1.x);
}

Texture2DArray<float4> albedoTexture : register(t0);
#ifdef RESOURCE_SPLINE_COLOR_RAMP
Texture2D<float4> colorRampTexture : register(t1);
#endif
#ifdef RESOURCE_SPLINE_DEPTH
Texture2D<float> sceneDepthTexture : register(t73);
#endif
SamplerState albedoSampler : register(s1);
RWStructuredBuffer<uint> halfResTiles : register(u7);

void main(float2 uv : TEXCOORD0,
          nointerpolation uint2 frames : TEXCOORD1,
          float4 tint : COLOR0, float4 blendAndFade : TEXCOORD2,
#ifdef RESOURCE_SPLINE_FOG
          float4 fog : TEXCOORD3,
#endif
#ifdef RESOURCE_SPLINE_MOTION
          float4 previousClip : TEXCOORD4, out float4 motion : SV_Target1,
#endif
          float4 position : SV_Position,
          out float4 color : SV_Target0, out float4 dof : SV_Target2,
          out float4 focus : SV_Target4) {
#ifdef RESOURCE_SPLINE_UV_TRANSFORM
    uv = float2(dot(uv, uvTransform.xy), dot(uv, uvTransform.zw)) + uvOffset;
#endif
#ifdef RESOURCE_PARTICLE_ATLAS_RECTS
    float4 first = albedoTexture.Sample(albedoSampler, float3(resourceAtlasUV(uv, frames.x), frames.x));
    float4 second = albedoTexture.Sample(albedoSampler, float3(resourceAtlasUV(uv, frames.y), frames.y));
#else
    float4 first = albedoTexture.Sample(albedoSampler, float3(uv, frames.x));
    float4 second = albedoTexture.Sample(albedoSampler, float3(uv, frames.y));
#endif
#ifdef RESOURCE_SPLINE_NO_FRAME_BLEND
    float4 sample = first;
#else
    float4 sample = lerp(first, second, blendAndFade.x);
#endif
#ifdef RESOURCE_SPLINE_ALPHA_IN_RED
    // Source A8 is preserved as target R8. Restore alpha-only sampling before
    // erosion, color-from-alpha, fog, premultiplication and depth outputs.
    sample = float4(1.0, 1.0, 1.0, sample.r);
#endif
#ifdef RESOURCE_SPLINE_COLOR_FROM_ALPHA
    sample.rgb = sample.aaa;
#endif
#ifdef RESOURCE_SPLINE_COLOR_RAMP
    float intensity = sample.r;
    float2 rampUV = float2(intensity + blendAndFade.w, intensity);
    sample = float4(colorRampTexture.Sample(albedoSampler, rampUV).rgb, intensity);
#endif
#ifdef RESOURCE_SPLINE_NO_VERTEX_ALPHA
    float vertexAlpha = 1.0;
#else
    float vertexAlpha = tint.a;
#endif
#ifdef RESOURCE_SPLINE_OPACITY
    vertexAlpha *= RESOURCE_SPLINE_OPACITY;
#endif
#ifdef RESOURCE_SPLINE_DEPTH
    float sceneDepth = nearPlane / (sceneDepthTexture.Load(int3(position.xy, 0)) - minDepth);
    vertexAlpha *= saturate(depthFeather * abs(sceneDepth - blendAndFade.z));
#endif
    float alpha = vertexAlpha * sample.a;
    if ((branchFlags & 32u) != 0) {
        float width = clamp(1.0 - erosionHardness, 0.00001, 1.0);
        float edge = saturate((1.0 - vertexAlpha - (sample.a - width)) / (2.0 * width));
        alpha = (1.0 - edge * edge * (3.0 - 2.0 * edge)) * min(1.0, 10.0 * sample.a);
    }
    alpha *= blendAndFade.y;
    if (alpha < alphaCutoff)
        discard;

    float3 tintSample = tint.rgb * (brightness * sample.rgb);
#ifdef RESOURCE_SPLINE_FOG
    tintSample = lerp(tintSample, fog.rgb, fog.a);
#endif
    float3 rgb = ((1.0 + addSelf) * alpha) * tintSample;
    float luminance = dot(rgb, float3(0.2126, 0.7152, 0.0722));
#ifdef RESOURCE_SPLINE_ADDITIVE
    alpha = max(rgb.r, max(rgb.g, rgb.b));
    float coverage = saturate(luminance * 8.0 + alpha);
#else
    float coverage = saturate(luminance * 4.0 + alpha);
#endif
    if (coverage >= dofThreshold)
        coverage = saturate(coverage * ((branchFlags & 2048u) != 0 ? 20.0 : dofScale));

    float depth = nearPlane / (position.z - minDepth);
    bool nearSide = depth < nearEnd;
    float2 coefficients = nearSide ? dofParams.xy : dofParams.zw;
    float defocus = saturate(depth * coefficients.x + coefficients.y);
    defocus *= nearSide ? -coverage : coverage;
    bool boostCoverage = defocus < 0.0;
#ifdef RESOURCE_SPLINE_DEPTH
    boostCoverage = boostCoverage &&
        (sceneDepth >= nearEnd || saturate(sceneDepth * dofParams.x + dofParams.y) <= 0.0);
#endif
    dof = float4(defocus, -coverage, 0.0, boostCoverage ? min(1.0, 1.25 * coverage) : coverage);
    if ((branchFlags & 512u) != 0) {
        uint2 tile = uint2(position.xy) >> 3;
        halfResTiles[tile.y * tilesX + tile.x] = compositeId;
    }
    color = float4((branchFlags & 1024u) != 0 ? luminance.xxx : rgb, alpha);
#ifdef RESOURCE_SPLINE_MOTION
    float motionCoverage = saturate((alpha - motionThreshold) * motionRamp);
    float2 previousUV = mad(previousClip.xy / previousClip.w, float2(0.5, -0.5), 0.5);
    float2 delta = mad(position.xy * inverseTargetSize, inverseViewportScale, -previousUV);
    float encodedY = asfloat((asuint(delta.y * 1024.0) & 0xffff8000u) | motionResponsive);
    motion = float4(motionCoverage * 1024.0 * delta.x, motionCoverage * encodedY, 0.0, motionCoverage);
#endif
    focus = float4(0.0, 0.0, 0.0, alpha);
}
