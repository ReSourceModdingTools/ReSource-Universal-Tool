Texture2D<float4> albedo : register(t0);
#ifdef RESOURCE_UNLIT_EMISSIVE
Texture2D<float4> emissive : register(t4);
#endif
#ifdef RESOURCE_UNLIT_EMISSIVE_DISTORT
Texture2D<float4> emissiveMultiply : register(t10);
Texture2D<float4> distortion : register(t11);
#endif
SamplerState samplerMaterial : register(s2);
cbuffer Material : register(b0) {
#ifdef RESOURCE_UNLIT_ALPHA_TEST
    float materialOpacity : packoffset(c0.x);
    float alphaReference : packoffset(c0.y);
#endif
#if defined(RESOURCE_UNLIT_SCROLL_TINT) || defined(RESOURCE_UNLIT_EMISSIVE_DISTORT)
    float2 uv0X : packoffset(c0.x);
    float2 uv0Y : packoffset(c0.z);
    float2 uv0Scroll : packoffset(c1.x);
#endif
#ifdef RESOURCE_UNLIT_EMISSIVE_DISTORT
    float2 uv1X : packoffset(c1.z);
    float2 uv1Y : packoffset(c2.x);
    float2 uv1Scroll : packoffset(c2.z);
    float2 distortionX : packoffset(c3.x);
    float2 distortionY : packoffset(c3.z);
    float2 distortionOffset : packoffset(c4.x);
    float2 distortionScale : packoffset(c7.z);
    float2 edgeFadeExponentAndMin : packoffset(c10.z);
    float edgeFadeMax : packoffset(c11.x);
#endif
    float fogColorScale : packoffset(c12.w);
    uint responsive : packoffset(c13.w);
    float3 tint : packoffset(c22.y);
#ifdef RESOURCE_UNLIT_EMISSIVE
    float3 emissiveTint : packoffset(c23.y);
#endif
};
cbuffer Dynamic : register(b1) {
    float desaturate : packoffset(c0.w);
    float focusEnd : packoffset(c1.x);
    float4 focusScaleBias : packoffset(c2);
    uint materialId : packoffset(c3.x);
};
cbuffer Camera : register(b2) {
#if defined(RESOURCE_UNLIT_SCROLL_TINT) || defined(RESOURCE_UNLIT_EMISSIVE_DISTORT)
    float time : packoffset(c0.x);
#endif
    float height : packoffset(c0.w);
    float4 fogDensity : packoffset(c11);
    float4 fogBase : packoffset(c12);
    float4 fogDirectional : packoffset(c13);
    float4 fogOrientation : packoffset(c14);
    float3 fogBounds : packoffset(c15.x);
    float lightingLimit : packoffset(c37.y);
    float2 reciprocalTargetSize : packoffset(c38.z);
    float nearDistance : packoffset(c41.z);
    float viewportMaxZ : packoffset(c42.x);
    float2 reciprocalViewportScale : packoffset(c43.z);
};
struct Output {
    float4 color : SV_Target0;
    float4 motion : SV_Target1;
    float4 focus : SV_Target2;
    uint feedback : SV_Target3;
    float4 ambient : SV_Target4;
};

Output main(centroid float2 uv : TEXCOORD0,
#ifdef RESOURCE_UNLIT_SCROLL_TINT
            centroid float4 modulation : TEXCOORD3,
#endif
            centroid float3 position : TEXCOORD4,
#ifdef RESOURCE_UNLIT_EMISSIVE_DISTORT
            centroid float3 normal : NORMAL,
#endif
            centroid float4 previous : TEXCOORD6, float4 screen : SV_Position) {
    float low = min(position.z + height, height);
    float span = abs(position.z + height - height);
    float2 fractions = saturate((fogBounds.xy - low) / max(1e-5, span));
    float distance = max(1e-5, length(position) + fogBase.w);
    float lowDistance = distance * fractions.x;
    float rampDistance = mad(distance, fractions.y, -lowDistance);
    float highDistance = mad(-distance, fractions.y, distance);
    float initialDensity = mad(fogDensity.z, saturate((low - fogBounds.x) * fogBounds.z), fogDensity.x);
    float slope = saturate(span * fogBounds.z) * fogDensity.z / distance;
    float integral = mad(rampDistance, mad(slope * rampDistance, .5, initialDensity),
                         mad(fogDensity.x, lowDistance, highDistance * fogDensity.y));
    float opacity = (1 - exp2(-integral)) * fogDensity.w;
    float directional = saturate((-dot(fogOrientation.xyz, normalize(position)) - fogDirectional.w) * fogOrientation.w);
    float3 fogColor = mad(fogDirectional.xyz, directional * directional, fogBase.xyz) * fogColorScale;
    float2 albedoUv = uv;
#ifdef RESOURCE_UNLIT_SCROLL_TINT
    albedoUv = mad(uv0Scroll, time, float2(dot(uv, uv0X), dot(uv, uv0Y)));
#endif
    float4 sampledAlbedo = albedo.Sample(samplerMaterial, albedoUv);
#ifdef RESOURCE_UNLIT_ALPHA_TEST
    clip(sampledAlbedo.a * materialOpacity - alphaReference);
#endif
    float3 body = sampledAlbedo.rgb * tint;
#ifdef RESOURCE_UNLIT_SCROLL_TINT
    body *= modulation.rgb;
#endif
    float reciprocalLimit = rcp(max(lightingLimit, max(body.r, max(body.g, body.b))));
    body *= lightingLimit;
#ifdef RESOURCE_UNLIT_EMISSIVE
#ifdef RESOURCE_UNLIT_EMISSIVE_DISTORT
    float2 distortionUv = float2(dot(uv, distortionX), dot(uv, distortionY)) + distortionOffset;
    float2 distorted = mad(distortion.Sample(samplerMaterial, distortionUv).xy, 2, -1) * distortionScale;
    float2 screenUv = screen.xy * reciprocalTargetSize;
    float2 emissionUv = mad(uv0Scroll, time, float2(dot(screenUv, uv0X), dot(screenUv, uv0Y)));
    emissionUv = mad(distorted, float2(uv0X.x, uv0Y.y), emissionUv);
    float2 multiplyUv = mad(uv1Scroll, time, float2(dot(uv, uv1X), dot(uv, uv1Y)));
    float3 emitted = emissive.Sample(samplerMaterial, emissionUv).rgb * emissiveTint
                     * emissiveMultiply.Sample(samplerMaterial, multiplyUv).rgb;
    float facing = max(0, 1 - abs(dot(normalize(normal), -normalize(position))));
    float fringe = max(0, lerp(edgeFadeExponentAndMin.y, edgeFadeMax, pow(facing, edgeFadeExponentAndMin.x)));
    body = mad(body, reciprocalLimit, emitted * fringe);
#else
    body = mad(body, reciprocalLimit, emissive.Sample(samplerMaterial, uv).rgb * emissiveTint);
#endif
#else
    body *= reciprocalLimit;
#endif
    float3 color = mad(opacity, fogColor - body, body);
    float brightness = dot(color, float3(.2126, .7152, .0722));
    float2 oldUV = mad(previous.xy / previous.w, float2(.5, -.5), .5);
    float2 motion = mad(screen.xy * reciprocalTargetSize, reciprocalViewportScale, -oldUV) * 1024;
    float depth = nearDistance / (screen.z - viewportMaxZ);
    bool nearField = depth < focusEnd;
    float2 parameters = nearField ? focusScaleBias.xy : focusScaleBias.zw;
    float focus = saturate(mad(depth, parameters.x, parameters.y));
    float2 dx = ddx_coarse(uv) * 4096;
    float2 dy = ddy_coarse(uv) * 4096;
    uint mip = min(65535u, uint(max(dot(dx, dx), dot(dy, dy))));
    bool feedback = all((uint2(screen.xy) & 1u) != 0) && dx.x != 0 && dy.x != 0;
    Output o;
    o.color = float4(desaturate != 0 ? brightness.xxx : color, 1);
    o.motion = float4(motion.x, asfloat((asuint(motion.y) & 0xffff8000u) | responsive), 0, 1);
    o.focus = float4(nearField ? -focus : focus, -1, 0, 1);
    o.feedback = feedback ? ((materialId & 65535u) << 16u) | mip : 0u;
    o.ambient = float4(0, 0, 0, 1);
    return o;
}
