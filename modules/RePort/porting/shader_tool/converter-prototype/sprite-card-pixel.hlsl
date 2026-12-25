Texture2DArray<float4> albedo : register(t0);
#ifdef RESOURCE_SPRITE_COLOR_RAMP
Texture2D<float4> colorRamp : register(t1);
#endif
#ifdef RESOURCE_SPRITE_DEPTH_FEATHER
Texture2D<float4> sceneDepth : register(t73);
#endif
#ifndef RESOURCE_SPRITE_NO_LIGHTING
Texture2D<float4> lighting : register(t75);
SamplerState lightingSampler : register(s0);
#endif
SamplerState albedoSampler : register(s1);
RWStructuredBuffer<uint> tiles : register(u7);
cbuffer Material : register(b0) {
#ifdef RESOURCE_SPRITE_DEPTH_FEATHER
    float depthFeatherRcp : packoffset(c2.x);
#endif
    float overbright : packoffset(c2.y);
#ifdef RESOURCE_SPRITE_RAMP_ADDSELF
    float additiveWeight : packoffset(c2.z);
#endif
    float2 focusOpacity : packoffset(c3);
    float cutoff : packoffset(c4.x);
#ifdef RESOURCE_SPRITE_MOTION
    float motionThreshold : packoffset(c4.y);
    float motionRamp : packoffset(c4.z);
    uint motionResponsive : packoffset(c4.w);
#endif
#ifdef RESOURCE_SPRITE_UV_TRANSFORM
    float4 uvTransform : packoffset(c5);
    float2 uvOffset : packoffset(c6);
#endif
};
cbuffer Draw : register(b1) {
    float nearDepthEnd : packoffset(c0.x);
    float4 focusWeights : packoffset(c1);
    uint branch : packoffset(c2.w);
    float erosionHardness : packoffset(c3.w);
};
cbuffer Camera : register(b2) {
#ifdef RESOURCE_SPRITE_MOTION
    float2 inverseTargetSize : packoffset(c38.z);
    float2 inverseViewportScale : packoffset(c43.z);
#endif
    float nearClip : packoffset(c41.z);
    float viewportDepthMin : packoffset(c42.x);
};
cbuffer Tiles : register(b10) {
    uint tilePitch : packoffset(c0.x);
    uint tileTag : packoffset(c1.x);
};
struct Raster {
    float2 uv : TEXCOORD0;
#ifndef RESOURCE_SPRITE_NO_LIGHTING
    float2 lightingUV : TEXCOORD5;
#endif
    nointerpolation uint2 layers : TEXCOORD1;
    float4 tint : COLOR0;
    float4 animation : TEXCOORD2;
#ifndef RESOURCE_SPRITE_NO_FOG
    float4 fog : TEXCOORD3;
#endif
#ifdef RESOURCE_SPRITE_MOTION
    float4 previousClip : TEXCOORD4;
#endif
    float4 position : SV_Position;
};
struct Output {
    float4 color : SV_Target0;
#ifdef RESOURCE_SPRITE_MOTION
    float4 motion : SV_Target1;
#endif
#ifndef RESOURCE_SPRITE_NO_DOF
    float4 dof : SV_Target2;
#endif
    float4 alpha : SV_Target4;
};

#ifndef RESOURCE_SPRITE_NO_LIGHTING
float3 lightingFactor(float2 uv) {
    uint width, height;
    lighting.GetDimensions(width, height);
    float2 step = rcp(float2(width, height));
    float3 total = lighting.Sample(lightingSampler, uv - step).rgb;
    total = mad(lighting.Sample(lightingSampler, uv + step * float2(0,-1)).rgb, 2, total);
    total += lighting.Sample(lightingSampler, uv + step * float2(1,-1)).rgb;
    total = mad(lighting.Sample(lightingSampler, uv + step * float2(-1,0)).rgb, 2, total);
    total = mad(lighting.Sample(lightingSampler, uv).rgb, 4, total);
    total = mad(lighting.Sample(lightingSampler, uv + step * float2(1,0)).rgb, 2, total);
    total += lighting.Sample(lightingSampler, uv + step * float2(-1,1)).rgb;
    total = mad(lighting.Sample(lightingSampler, uv + step * float2(0,1)).rgb, 2, total);
    return total + lighting.Sample(lightingSampler, uv + step).rgb;
}
#endif

float signedFocus(float depth) {
    bool nearField = depth < nearDepthEnd;
    float2 weights = nearField ? focusWeights.xy : focusWeights.zw;
    float intensity = saturate(mad(depth, weights.x, weights.y));
    return nearField ? -intensity : intensity;
}

Output main(Raster input) {
    float2 uv = input.uv;
#ifdef RESOURCE_SPRITE_UV_TRANSFORM
    uv = float2(dot(uv, uvTransform.xy), dot(uv, uvTransform.zw)) + uvOffset;
#endif
#ifdef RESOURCE_PARTICLE_ATLAS_RECTS
    float4 start = albedo.Sample(albedoSampler, float3(resourceAtlasUV(uv, input.layers.x), input.layers.x));
    float4 end = albedo.Sample(albedoSampler, float3(resourceAtlasUV(uv, input.layers.y), input.layers.y));
#else
    float4 start = albedo.Sample(albedoSampler, float3(uv, input.layers.x));
    float4 end = albedo.Sample(albedoSampler, float3(uv, input.layers.y));
#endif
#ifdef RESOURCE_SPRITE_NO_FRAME_BLEND
    float4 rgba = start;
#else
    float4 rgba = lerp(start, end, input.animation.x);
#endif
#ifdef RESOURCE_SPRITE_ALPHA_IN_RED
    rgba = float4(1.0, 1.0, 1.0, rgba.r);
#endif
#ifdef RESOURCE_SPRITE_COLOR_FROM_ALPHA
    rgba.rgb = rgba.aaa;
#endif
#ifdef RESOURCE_SPRITE_COLOR_RAMP
    float intensity = rgba.r;
    rgba = float4(colorRamp.Sample(albedoSampler, float2(intensity + input.animation.w, intensity)).rgb, intensity);
#endif
#ifdef RESOURCE_SPRITE_ALPHA_FROM_RED
    rgba.a = rgba.r;
#endif
    rgba.rgb *= overbright;
#ifdef RESOURCE_SPRITE_NO_VERTEX_ALPHA
    float tintAlpha = 1.0;
#else
    float tintAlpha = input.tint.a;
#endif
#ifdef RESOURCE_SPRITE_OPACITY
    tintAlpha *= RESOURCE_SPRITE_OPACITY;
#endif
#ifdef RESOURCE_SPRITE_DEPTH_FEATHER
    float depthSample = sceneDepth.Load(int3(int2(input.position.xy), 0)).x;
    float backgroundDepth = nearClip / (depthSample - viewportDepthMin);
    float feather = saturate(abs(backgroundDepth - input.animation.z) * depthFeatherRcp);
    tintAlpha *= feather;
#endif
    if (branch & 32u) {
        float width = clamp(1 - erosionHardness, 1e-5, 1);
        float lower = rgba.a - width;
        float upper = rgba.a + width;
        float x = saturate((1 - tintAlpha - lower) / (upper - lower));
        float softened = 1 - (3 - 2 * x) * (x * x);
        rgba.a = min(rgba.a * 10, 1) * softened;
        rgba.rgb *= input.tint.rgb;
    } else {
        rgba *= float4(input.tint.rgb, tintAlpha);
    }
    rgba.a *= input.animation.y;
    clip(rgba.a - cutoff);
#ifdef RESOURCE_SPRITE_RAMP_ADDSELF
    rgba.rgb *= rgba.a * (1 + additiveWeight);
#endif
#ifndef RESOURCE_SPRITE_NO_LIGHTING
    if (branch & 64u)
        rgba.rgb = (rgba.rgb * lightingFactor(input.lightingUV)) * 0.0625;
#endif
#ifndef RESOURCE_SPRITE_NO_FOG
    rgba.rgb = lerp(rgba.rgb, input.fog.rgb, input.fog.a);
#endif
#ifndef RESOURCE_SPRITE_RAMP_ADDSELF
    rgba.rgb *= rgba.a;
#endif

    float grey = dot(rgba.rgb, float3(0.2126, 0.7152, 0.0722));
#ifdef RESOURCE_SPRITE_TRANSLUCENT
    float outputAlpha = rgba.a;
#else
    float outputAlpha = max(rgba.r, max(rgba.g, rgba.b));
#endif
#ifndef RESOURCE_SPRITE_NO_DOF
#ifdef RESOURCE_SPRITE_TRANSLUCENT
    float energy = saturate(mad(grey, 4, outputAlpha));
#else
    float energy = saturate(mad(grey, 8, outputAlpha));
#endif
    float opacity = energy < focusOpacity.y ? energy : saturate(energy * ((branch & 2048u) ? 20 : focusOpacity.x));
    float depth = nearClip / (input.position.z - viewportDepthMin);
    float fogFocus = signedFocus(depth) * opacity;
    bool nearForeground = fogFocus < 0;
#ifdef RESOURCE_SPRITE_DEPTH_FEATHER
    nearForeground = nearForeground && signedFocus(backgroundDepth) >= 0;
#endif
#endif
    if (branch & 512u) {
        uint2 tile = uint2(input.position.xy) >> 3;
        tiles[tile.y * tilePitch + tile.x] = tileTag;
    }
    Output output;
    output.color = float4((branch & 1024u) ? grey.xxx : rgba.rgb, outputAlpha);
#ifdef RESOURCE_SPRITE_MOTION
    float coverage = saturate((max(rgba.r, max(rgba.g, rgba.b)) - motionThreshold) * motionRamp);
    float2 previousUV = mad(input.previousClip.xy / input.previousClip.w, float2(0.5, -0.5), 0.5);
    float2 delta = mad(input.position.xy * inverseTargetSize, inverseViewportScale, -previousUV) * 1024;
    float encodedY = asfloat((asuint(delta.y) & 0xffff8000u) | motionResponsive);
    output.motion = float4(coverage * float2(delta.x, encodedY), 0, coverage);
#endif
#ifndef RESOURCE_SPRITE_NO_DOF
    output.dof = float4(fogFocus, -opacity, 0, nearForeground ? min(opacity * 1.25, 1) : opacity);
#endif
    output.alpha = float4(0, 0, 0, output.color.a);
    return output;
}
