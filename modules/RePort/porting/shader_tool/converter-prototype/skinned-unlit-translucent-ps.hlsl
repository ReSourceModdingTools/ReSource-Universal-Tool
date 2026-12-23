// Unlit card rendering, with the TF|2 color, opacity and scrolling rules.
Texture2D<float4> albedoMap : register(t0);
#ifdef RESOURCE_UNLIT_MASK
Texture2D<float4> opacityMap : register(t7);
#endif
#if defined(RESOURCE_UNLIT_CROSSHAIR) || defined(RESOURCE_UNLIT_EMISSIVE_MASKED)
Texture2D<float4> emissiveMap : register(t4);
#endif
#ifdef RESOURCE_UNLIT_SMOKE
Texture2D<float4> detailMap : register(t8);
#endif
SamplerState materialSampler : register(s2);

cbuffer Material : register(b0) {
    float2 uvX : packoffset(c0.x);
    float2 uvY : packoffset(c0.z);
    float2 scroll : packoffset(c1.x);
#ifdef RESOURCE_UNLIT_SMOKE
    float2 detailUvX : packoffset(c1.z);
    float2 detailUvY : packoffset(c2.x);
    float2 detailScroll : packoffset(c2.z);
#endif
#ifdef RESOURCE_UNLIT_GODRAY
    float3 edgeFade : packoffset(c7.y);
    float2 distanceFade : packoffset(c15.x);
#endif
    float fogColorScale : packoffset(c5.z);
    float opacity : packoffset(c9.x);
    float modulateSpecular : packoffset(c9.y);
    float modulateEmissive : packoffset(c10.y);
    float focusLuminance : packoffset(c12.w);
    float discardThreshold : packoffset(c13.x);
    float motionThreshold : packoffset(c13.y);
    float motionRamp : packoffset(c13.z);
    uint responsive : packoffset(c13.w);
    float3 tint : packoffset(c22.y);
    float3 emissiveTint : packoffset(c23.y);
};
cbuffer Dynamic : register(b1) {
    float desaturate : packoffset(c0.w);
    float nearDepthEnd : packoffset(c1.x);
    float4 dofWeights : packoffset(c2);
    uint materialId : packoffset(c3.x);
};
cbuffer Camera : register(b2) {
    float gameTime : packoffset(c0.x);
    float height : packoffset(c0.w);
    float4 fogDensity : packoffset(c11);
    float4 fogBase : packoffset(c12);
    float4 fogDirectional : packoffset(c13);
    float4 fogOrientation : packoffset(c14);
    float3 fogBounds : packoffset(c15.x);
    float lightingLimit : packoffset(c37.y);
    float2 inverseTargetSize : packoffset(c38.z);
    float zNear : packoffset(c41.z);
    float viewportDepthMin : packoffset(c42.x);
    float2 inverseViewportScale : packoffset(c43.z);
};
#ifdef RESOURCE_INSTANCED
static float3 modelTint;
static float modelOpacity;
void selectModel(uint instanceID) {
    ModelInstance model = instanceModels[instanceID];
    modelTint = model.diffuseModulation.rgb;
    modelOpacity = model.diffuseModulation.a;
}
#else
cbuffer Model : register(b3) {
    float3 modelTint : packoffset(c6.x);
    float modelOpacity : packoffset(c6.w);
};
#endif

struct Input {
    centroid float2 uv : TEXCOORD0;
#ifdef RESOURCE_UNLIT_VERTEX_ALPHA
    centroid float4 modulation : TEXCOORD3;
#endif
#ifndef RESOURCE_UNLIT_NO_FOG
    centroid float3 relativeWorld : TEXCOORD4;
#endif
#ifdef RESOURCE_UNLIT_MOTION
    centroid float4 previousClip : TEXCOORD6;
#endif
#ifdef RESOURCE_UNLIT_GODRAY
    centroid float3 normal : NORMAL;
#endif
    float4 position : SV_Position;
#ifdef RESOURCE_INSTANCED
    nointerpolation uint instanceID : SV_InstanceID;
#endif
};
struct Output {
    float4 color : SV_Target0;
#ifdef RESOURCE_UNLIT_MOTION
    float4 motion : SV_Target1;
#endif
#if !defined(RESOURCE_UNLIT_SMOKE) && !defined(RESOURCE_UNLIT_GODRAY)
    float4 focus : SV_Target2;
    uint feedback : SV_Target3;
    float4 ambient : SV_Target4;
#endif
};
static const float3 luminance = float3(.212600, .715200, .072200);

float3 foggedColor(float3 color, float3 position) {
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
    float amount = (1 - exp2(-integral)) * fogDensity.w;
    float direction = saturate((dot(fogOrientation.xyz, normalize(position)) - fogDirectional.w) * fogOrientation.w);
    float3 fogColor = mad(fogDirectional.xyz, direction * direction, fogBase.xyz);
#ifdef RESOURCE_UNLIT_ADDITIVE
    return mad(amount, -color, color);
#elif defined(RESOURCE_UNLIT_CROSSHAIR)
    return mad(amount, fogColor - color, color);
#else
    return mad(amount, mad(fogColor, fogColorScale, -color), color);
#endif
}

Output main(Input input) {
#ifdef RESOURCE_INSTANCED
    selectModel(input.instanceID);
#endif
    float2 uv = input.uv;
#if defined(RESOURCE_UNLIT_MASK) || defined(RESOURCE_UNLIT_ANIMATED)
    uv = mad(scroll, gameTime, float2(dot(uv, uvX), dot(uv, uvY)));
#endif
    float4 albedo = albedoMap.Sample(materialSampler, uv);
#ifdef RESOURCE_UNLIT_SMOKE
    float2 detailUv = mad(detailScroll, gameTime, float2(dot(input.uv, detailUvX), dot(input.uv, detailUvY)));
    float3 detail = saturate(detailMap.Sample(materialSampler, detailUv).rgb - 0.00196078431);
    float3 color = (detail * albedo.rgb) * tint;
#else
    float3 color = albedo.rgb * tint;
#endif
#ifdef RESOURCE_UNLIT_VERTEX_TINT
    color *= input.modulation.rgb;
#endif
#ifdef RESOURCE_UNLIT_ENTITY_TINT
    color *= modelTint;
#endif
#ifdef RESOURCE_UNLIT_SMOKE
    color += color;
#endif
    float peak = max(max(color.r, color.g), color.b);
    color = (lightingLimit * color) * rcp(max(lightingLimit, peak));
    float mask = 1;
#ifdef RESOURCE_UNLIT_MASK
#ifdef RESOURCE_UNLIT_EMISSIVE_MASKED
    mask = opacityMap.Sample(materialSampler, uv).r;
#else
    mask = opacityMap.Sample(materialSampler, input.uv).r;
#endif
#endif
    float alpha = mask * albedo.a;
#ifdef RESOURCE_UNLIT_VERTEX_ALPHA
    alpha *= input.modulation.a;
#endif
    alpha = (alpha * opacity) * modelOpacity;
#ifdef RESOURCE_UNLIT_GODRAY
    float distance = length(input.relativeWorld);
    float edge = max(0, 1 - abs(dot(normalize(input.normal), -normalize(input.relativeWorld))));
    float attenuation = max(0, mad(pow(edge, edgeFade.x), edgeFade.z - edgeFade.y, edgeFade.y));
    alpha *= attenuation * saturate(mad(distance, distanceFade.x, distanceFade.y));
#endif
    if (modulateSpecular == 0 || modulateEmissive == 0) alpha = max(alpha, 1e-5);
#ifdef RESOURCE_UNLIT_CROSSHAIR
    if (discardThreshold != 0) clip(alpha - discardThreshold);
    float3 emissive = emissiveMap.Sample(materialSampler, input.uv).rgb * emissiveTint;
    color = mad(emissive, modulateEmissive == 0 ? rcp(alpha) : 1, color);
#endif
#ifdef RESOURCE_UNLIT_EMISSIVE_MASKED
    float3 glow = emissiveMap.Sample(materialSampler, uv).rgb * emissiveTint;
    color = mad(glow, modulateEmissive <= 0 ? rcp(alpha) : 1, color);
#endif
#ifndef RESOURCE_UNLIT_NO_FOG
    color = foggedColor(color, input.relativeWorld);
#endif
#if !defined(RESOURCE_UNLIT_SMOKE)
    color *= alpha;
#endif
    float intensity = dot(color, luminance);
    float focusAlpha = saturate(mad(intensity, focusLuminance, alpha));
    Output output;
    output.color = float4(desaturate ? intensity.xxx : color, alpha);
#ifdef RESOURCE_UNLIT_MOTION
    float2 previousUV = mad(input.previousClip.xy / input.previousClip.w, float2(.5, -.5), .5);
    float2 motion = (input.position.xy * inverseTargetSize * inverseViewportScale - previousUV) * 1024;
#ifdef RESOURCE_UNLIT_ADDITIVE
    float motionSignal = max(output.color.r, max(output.color.g, output.color.b));
#else
    float motionSignal = alpha;
#endif
    float motionAlpha = saturate((motionSignal - motionThreshold) * motionRamp);
    float motionY = asfloat((asuint(motion.y) & 0xffff8000u) | responsive);
    output.motion = float4(motionAlpha * float2(motion.x, motionY), 0, motionAlpha);
#endif
#if !defined(RESOURCE_UNLIT_SMOKE) && !defined(RESOURCE_UNLIT_GODRAY)
#ifdef RESOURCE_UNLIT_FOCUS_ALPHA_ONLY
    output.focus = float4(0, 0, 0, focusAlpha);
#else
    float depth = zNear / (input.position.z - viewportDepthMin);
    bool nearField = depth < nearDepthEnd;
    float2 weights = nearField ? dofWeights.xy : dofWeights.zw;
    float focus = saturate(depth * weights.x + weights.y);
    output.focus = focusAlpha * float4(nearField ? -focus : focus, -1, 0, 1);
#endif
    float2 dx = ddx_coarse(input.uv) * 4096, dy = ddy_coarse(input.uv) * 4096;
    uint mip = min(65535u, (uint)max(dot(dx, dx), dot(dy, dy)));
    bool feedback = all((uint2(input.position.xy) & 1u) != 0) && dx.x != 0 && dy.x != 0;
    output.feedback = feedback ? ((materialId & 65535u) << 16u) | mip : 0u;
    output.ambient = float4(0, 0, 0, alpha);
#endif
    return output;
}
