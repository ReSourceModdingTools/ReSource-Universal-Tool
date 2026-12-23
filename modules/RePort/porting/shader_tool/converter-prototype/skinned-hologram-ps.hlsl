// Season 3 additive hologram. Preserve the TF|2 animated textures and tint.
Texture2D<float4> albedoMap : register(t0);
Texture2D<float4> emissiveMap : register(t4);
Texture2D<float4> detailMap : register(t8);
#if (defined(RESOURCE_HOLOGRAM_TRANSLUCENT) && !defined(RESOURCE_MODEL_SHIELD)) || defined(RESOURCE_MODEL_GLOW_OPACITY) || defined(RESOURCE_SHIELD_VORTEX) || defined(RESOURCE_SHIELD_FLAME)
Texture2D<float4> opacityMap : register(t7);
#endif
#if defined(RESOURCE_HOLOGRAM_EMISSIVE_MULTIPLY) || defined(RESOURCE_SHIELD_FRONT) || defined(RESOURCE_SHIELD_BACK_MASK) || defined(RESOURCE_SHIELD_VORTEX) || defined(RESOURCE_SHIELD_FLAME)
Texture2D<float4> emissiveMultiplyMap : register(t10);
#endif
#ifdef RESOURCE_MODEL_SHIELD
Texture2D<float4> distortion1 : register(t11);
#endif
#if defined(RESOURCE_MODEL_SHIELD) || defined(RESOURCE_MODEL_GLOW_DISTORT)
Texture2D<float4> distortion2 : register(t12);
#endif
SamplerState materialSampler : register(s2);

cbuffer Material : register(b0) {
    float2 emissiveUvX : packoffset(c0.x);
    float2 emissiveUvY : packoffset(c0.z);
    float2 emissiveScroll : packoffset(c1.x);
    float2 detailUvX : packoffset(c1.z);
    float2 detailUvY : packoffset(c2.x);
    float2 detailScroll : packoffset(c2.z);
    float opacity : packoffset(c9.x);
    float alphaSpec : packoffset(c9.y);
#if defined(RESOURCE_MODEL_SHIELD) || defined(RESOURCE_MODEL_GLOW_DISTORT)
    float2 distortion2Scale : packoffset(c8.x);
#endif
#ifdef RESOURCE_MODEL_SHIELD
    float2 distortion1Scale : packoffset(c7.z);
    float2 distortUvX : packoffset(c3.x);
    float2 distortUvY : packoffset(c3.z);
    float2 distortUvTranslate : packoffset(c4.x);
    float rimPower : packoffset(c10.z);
    float rimMin : packoffset(c10.w);
    float rimMax : packoffset(c11.x);
    float fadeScale : packoffset(c11.y);
    float fadeBias : packoffset(c11.z);
    float alphaPower : packoffset(c9.z);
    float alphaMin : packoffset(c9.w);
    float alphaMax : packoffset(c10.x);
#else
    float rimPower : packoffset(c9.z);
    float rimMin : packoffset(c9.w);
    float rimMax : packoffset(c10.x);
#endif
    float alphaEmissive : packoffset(c10.y);
#if defined(RESOURCE_HOLOGRAM_TRANSLUCENT) && !defined(RESOURCE_MODEL_SHIELD)
    float fogMultiplier : packoffset(c10.w);
#endif
    float focusLuminance : packoffset(c12.w);
    float motionThreshold : packoffset(c13.y);
    float motionRamp : packoffset(c13.z);
    uint responsive : packoffset(c13.w);
    float3 tint : packoffset(c22.y);
    float3 emissiveTint : packoffset(c23.y);
};
cbuffer Dynamic : register(b1) {
    float desaturate : packoffset(c0.w);
    float focusEnd : packoffset(c1.x);
    float4 focusScaleBias : packoffset(c2);
    uint materialId : packoffset(c3.x);
};
cbuffer Camera : register(b2) {
    float gameTime : packoffset(c0.x);
    float height : packoffset(c0.w);
    float4 fogDensity : packoffset(c11);
    float3 fogBase : packoffset(c12.x);
    float fogDistanceBias : packoffset(c12.w);
    float4 fogDirectional : packoffset(c13);
    float4 fogOrientation : packoffset(c14);
    float3 fogBounds : packoffset(c15.x);
    float lightingLimit : packoffset(c37.y);
    float2 reciprocalTargetSize : packoffset(c38.z);
    float nearDistance : packoffset(c41.z);
    float viewportMaxZ : packoffset(c42.x);
    float2 reciprocalViewportScale : packoffset(c43.z);
};
#ifdef RESOURCE_INSTANCED
static float3 entityTint;
static float entityOpacity;
void selectModel(uint instanceID) {
    ModelInstance model = instanceModels[instanceID];
    entityTint = model.diffuseModulation.rgb;
    entityOpacity = model.diffuseModulation.a;
}
#else
cbuffer Model : register(b3) {
    float3 entityTint : packoffset(c6.x);
    float entityOpacity : packoffset(c6.w);
};
#endif
struct Input {
    centroid float2 uv : TEXCOORD0;
#if defined(RESOURCE_MODEL_GLOW) || defined(RESOURCE_MODEL_SHIELD)
    centroid float4 modulation : TEXCOORD3;
#endif
    centroid float3 position : TEXCOORD4;
#if !defined(RESOURCE_MODEL_GLOW) && !defined(RESOURCE_SHIELD_NO_FADE)
    centroid float3 normal : NORMAL;
#endif
    centroid float4 previous : TEXCOORD6;
    float4 screen : SV_Position;
#ifdef RESOURCE_INSTANCED
    nointerpolation uint instanceID : SV_InstanceID;
#endif
};
struct Output {
    float4 color : SV_Target0;
    float4 motion : SV_Target1;
    float4 focus : SV_Target2;
    uint feedback : SV_Target3;
    float4 ambient : SV_Target4;
};

float fogOpacity(float3 position) {
    float low = min(position.z + height, height);
    float span = abs(position.z + height - height);
    float2 fractions = saturate((fogBounds.xy - low) / max(1e-5, span));
    float distance = max(1e-5, length(position) + fogDistanceBias);
    float lowDistance = distance * fractions.x;
    float rampDistance = mad(distance, fractions.y, -lowDistance);
    float highDistance = mad(-distance, fractions.y, distance);
    float initialDensity = mad(fogDensity.z, saturate((low - fogBounds.x) * fogBounds.z), fogDensity.x);
    float slope = saturate(span * fogBounds.z) * fogDensity.z / distance;
    float integral = mad(rampDistance, mad(slope * rampDistance, .5, initialDensity),
                         mad(fogDensity.x, lowDistance, highDistance * fogDensity.y));
    return (1 - exp2(-integral)) * fogDensity.w;
}

Output main(Input input) {
#ifdef RESOURCE_INSTANCED
    selectModel(input.instanceID);
#endif
#ifdef RESOURCE_MODEL_GLOW
    float rim = input.modulation.a;
#else
#ifdef RESOURCE_SHIELD_NO_FADE
    const float rim = 1;
#else
    float facing = dot(normalize(input.normal), -normalize(input.position));
    float rimBase = max(0, 1 - abs(facing));
    float rim = max(0, mad(pow(rimBase, rimPower), rimMax - rimMin, rimMin));
#endif
#endif
    float2 screenUV = input.screen.xy * reciprocalTargetSize;
#ifdef RESOURCE_MODEL_SHIELD
    float2 albedoUV = input.uv;
    float2 shieldUv1 = mad(emissiveScroll, gameTime, float2(dot(screenUV, emissiveUvX), dot(screenUV, emissiveUvY)));
    float2 shieldUv2 = float2(dot(input.uv, detailUvX), dot(input.uv, detailUvY)) + detailScroll;
#if defined(RESOURCE_SHIELD_VERTEX_UV) || defined(RESOURCE_SHIELD_FLAME)
    albedoUV = mad(emissiveScroll, gameTime, float2(dot(input.uv, emissiveUvX), dot(input.uv, emissiveUvY)));
    float2 shieldEmissiveUV = mad(detailScroll, gameTime, float2(dot(input.uv, detailUvX), dot(input.uv, detailUvY)));
#ifdef RESOURCE_SHIELD_FLAME
    float2 displacement = mad(distortion2.Sample(materialSampler, albedoUV).rg, 2, -1) * distortion2Scale;
    displacement = mad(mad(distortion1.Sample(materialSampler, shieldEmissiveUV).rg, 2, -1),
                       distortion1Scale, displacement);
    albedoUV = mad(displacement, float2(emissiveUvX.x, emissiveUvY.y), albedoUV);
    shieldEmissiveUV = albedoUV;
#else
    float2 displacement = mad(distortion2.Sample(materialSampler, input.uv).rg, 2, -1) * distortion2Scale;
    shieldEmissiveUV = mad(displacement, float2(detailUvX.x, detailUvY.y), shieldEmissiveUV);
#ifdef RESOURCE_SHIELD_VORTEX
    albedoUV = mad(displacement, float2(emissiveUvX.x, emissiveUvY.y), albedoUV);
#endif
#endif
#elif defined(RESOURCE_SHIELD_FRONT)
    float2 displacement = mad(distortion2.Sample(materialSampler, input.uv).rg, 2, -1) * distortion2Scale;
    albedoUV = mad(displacement, float2(emissiveUvX.x, emissiveUvY.y), shieldUv1);
    float2 shieldEmissiveUV = mad(detailScroll, gameTime, float2(dot(screenUV, detailUvX), dot(screenUV, detailUvY)));
    shieldEmissiveUV = mad(displacement, float2(detailUvX.x, detailUvY.y), shieldEmissiveUV);
#else
#ifdef RESOURCE_SHIELD_BACK_MASK
    shieldUv2 = float2(dot(input.uv, distortUvX), dot(input.uv, distortUvY)) + distortUvTranslate;
#endif
    float2 displacement = mad(distortion2.Sample(materialSampler, shieldUv2).rg, 2, -1) * distortion2Scale;
    displacement = mad(mad(distortion1.Sample(materialSampler, input.uv).rg, 2, -1), distortion1Scale, displacement);
    float2 shieldEmissiveUV = mad(displacement, float2(emissiveUvX.x, emissiveUvY.y), shieldUv1);
#endif
    float4 albedo = albedoMap.Sample(materialSampler, albedoUV);
#else
    float4 albedo = albedoMap.Sample(materialSampler, input.uv);
#endif
    float albedoAlpha = albedo.a;
#if defined(RESOURCE_HOLOGRAM_TRANSLUCENT) && !defined(RESOURCE_MODEL_SHIELD)
    albedoAlpha *= opacityMap.Sample(materialSampler, input.uv).r;
#endif
#if defined(RESOURCE_SHIELD_VORTEX) || defined(RESOURCE_SHIELD_FLAME)
    albedoAlpha *= opacityMap.Sample(materialSampler, albedoUV).r;
#endif
#ifdef RESOURCE_MODEL_GLOW_OPACITY
#ifdef RESOURCE_MODEL_GLOW_DISTORT
    float2 opacityUV = mad(emissiveScroll, gameTime, float2(dot(screenUV, emissiveUvX), dot(screenUV, emissiveUvY)));
    float2 displacement = mad(distortion2.Sample(materialSampler, opacityUV).rg, 2, -1) * distortion2Scale;
    opacityUV = mad(displacement, float2(emissiveUvX.x, emissiveUvY.y), opacityUV);
#else
    float2 opacityUV = mad(emissiveScroll, gameTime, float2(dot(input.uv, emissiveUvX), dot(input.uv, emissiveUvY)));
#endif
    albedoAlpha *= opacityMap.Sample(materialSampler, opacityUV).r;
#endif
#ifdef RESOURCE_SHIELD_ALPHA_EDGE
    float alphaFade = max(0, mad(pow(rimBase, alphaPower), alphaMax - alphaMin, alphaMin));
    float alpha = alphaFade * (albedoAlpha * input.modulation.a * opacity * entityOpacity);
#elif defined(RESOURCE_SHIELD_NO_FADE)
    float alpha = albedoAlpha * input.modulation.a * opacity * entityOpacity;
#elif defined(RESOURCE_MODEL_SHIELD)
    float alpha = saturate(mad(length(input.position), fadeScale, fadeBias)) *
                  (albedoAlpha * input.modulation.a * opacity * entityOpacity);
#elif defined(RESOURCE_MODEL_GLOW)
    float alpha = albedoAlpha * rim * opacity * entityOpacity;
#else
    float alpha = rim * (albedoAlpha * opacity * entityOpacity);
#endif
    if (alphaSpec == 0 || alphaEmissive == 0) alpha = max(1e-5, alpha);
#if defined(RESOURCE_MODEL_GLOW) || defined(RESOURCE_MODEL_SHIELD)
#ifdef RESOURCE_SHIELD_DETAIL
    float2 detUV = mad(distortUvTranslate, gameTime, float2(dot(input.uv, distortUvX), dot(input.uv, distortUvY)));
    float3 body = saturate(detailMap.Sample(materialSampler, detUV).rgb - .0019607843) * albedo.rgb;
    body = body * tint * input.modulation.rgb * entityTint;
    body += body;
#else
    float3 body = albedo.rgb * tint * input.modulation.rgb * entityTint;
#endif
#else
    float2 detailUV = mad(detailScroll, gameTime, float2(dot(screenUV, detailUvX), dot(screenUV, detailUvY)));
    float3 body = albedo.rgb * saturate(detailMap.Sample(materialSampler, detailUV).rgb - .0019607843) * tint;
    body += body;
#endif
    float maxBody = max(max(body.r, body.g), body.b);
    body = (body * lightingLimit) * rcp(max(lightingLimit, maxBody));
#ifdef RESOURCE_MODEL_GLOW
    float3 color = body;
#else
#ifdef RESOURCE_MODEL_SHIELD
    float2 emissiveUV = shieldEmissiveUV;
#else
    float2 emissiveUV = mad(emissiveScroll, gameTime, float2(dot(screenUV, emissiveUvX), dot(screenUV, emissiveUvY)));
#endif
    float3 glow = emissiveMap.Sample(materialSampler, emissiveUV).rgb * emissiveTint;
#ifdef RESOURCE_HOLOGRAM_EMISSIVE_MULTIPLY
    glow *= emissiveMultiplyMap.Sample(materialSampler, input.uv).rgb;
#endif
#if defined(RESOURCE_HOLOGRAM_ENTITY_TINT) || defined(RESOURCE_MODEL_SHIELD)
    glow *= entityTint;
#endif
#if defined(RESOURCE_SHIELD_VORTEX) || defined(RESOURCE_SHIELD_FLAME)
    glow *= emissiveMultiplyMap.Sample(materialSampler, shieldEmissiveUV).rgb;
#elif defined(RESOURCE_SHIELD_FRONT) && !defined(RESOURCE_SHIELD_HUD)
    glow *= emissiveMultiplyMap.Sample(materialSampler, albedoUV).rgb;
#elif defined(RESOURCE_SHIELD_BACK_MASK)
    float2 emissionMaskUV = mad(detailScroll, gameTime, float2(dot(input.uv, detailUvX), dot(input.uv, detailUvY)));
    emissionMaskUV = mad(displacement, float2(detailUvX.x, detailUvY.y), emissionMaskUV);
    glow *= emissiveMultiplyMap.Sample(materialSampler, emissionMaskUV).rgb;
#endif
#if defined(RESOURCE_MODEL_SHIELD) && !defined(RESOURCE_SHIELD_FLAME)
    glow *= rim;
#endif
    float3 color = mad(glow, alphaEmissive == 0 ? rcp(alpha) : 1, body);
#endif
    float fog = fogOpacity(input.position);
#ifdef RESOURCE_HOLOGRAM_TRANSLUCENT
    float amount = saturate(fogOrientation.w * (-dot(fogOrientation.xyz, -normalize(input.position)) - fogDirectional.w));
    float3 fogColor = mad(fogDirectional.rgb, amount * amount, fogBase);
#ifdef RESOURCE_SHIELD_FRONT
    color = mad(fog, fogColor - color, color) * alpha;
#else
    color = mad(fog, mad(fogColor, fogMultiplier, -color), color) * alpha;
#endif
#else
    color = mad(fog, -color, color) * alpha;
#endif
    float brightness = dot(color, float3(.2126, .7152, .0722));
    float3 display = desaturate != 0 ? brightness.xxx : color;
#ifdef RESOURCE_HOLOGRAM_TRANSLUCENT
    float motionAlpha = saturate((alpha - motionThreshold) * motionRamp);
#else
    float motionAlpha = saturate((max(max(display.r, display.g), display.b) - motionThreshold) * motionRamp);
#endif
    float2 oldUV = mad(input.previous.xy / input.previous.w, float2(.5, -.5), .5);
    float2 motion = mad(screenUV, reciprocalViewportScale, -oldUV) * float2(motionAlpha, 1024);
    float motionY = asfloat((asuint(motion.y) & 0xffff8000u) | responsive);
    float depth = nearDistance / (input.screen.z - viewportMaxZ);
    bool nearField = depth < focusEnd;
    float2 focusParameters = nearField ? focusScaleBias.xy : focusScaleBias.zw;
    float focus = saturate(mad(depth, focusParameters.x, focusParameters.y));
    float focusAlpha = saturate(mad(brightness, focusLuminance, alpha));
    float2 dx = ddx_coarse(input.uv) * 4096;
    float2 dy = ddy_coarse(input.uv) * 4096;
    uint mipWord = min(65535u, uint(max(dot(dx, dx), dot(dy, dy))));
    bool feedback = all((uint2(input.screen.xy) & 1u) != 0) && dx.x != 0 && dy.x != 0;

    Output output;
    output.color = float4(display, alpha);
    output.motion = float4(motion.x * 1024, motionY * motionAlpha, 0, motionAlpha);
#ifdef RESOURCE_SHIELD_HUD
    output.focus = float4(0, -focusAlpha, 0, focusAlpha);
#else
    output.focus = focusAlpha * float4(nearField ? -focus : focus, -1, 0, 1);
#endif
    output.feedback = feedback ? ((materialId & 65535u) << 16u) | mipWord : 0u;
    output.ambient = float4(0, 0, 0, alpha);
    return output;
}
