// Two opaque, repeating VTF layers on Season 3's packed RGDP color contract.
#if BASE_LAYERS
Texture2DArray<float4> baseTexture : register(t0);
#else
Texture2D<float4> baseTexture : register(t0);
#endif
#if OPAQUE_SECOND_CUBE
TextureCube<float4> secondTexture : register(t4);
#else
Texture2D<float4> secondTexture : register(t4);
#endif
SamplerState samplerMaterial : register(s2);

cbuffer Material : register(b0) {
    float2 baseVelocity : packoffset(c0.x);
    float2 secondVelocity : packoffset(c0.z);
    float2 layerScale : packoffset(c1.x);
    float fogColorScale : packoffset(c12.w);
    uint responsive : packoffset(c13.w);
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
#ifndef BATCHED
cbuffer Model : register(b3) {
    float4 entityModulation : packoffset(c6);
};
#endif

#if OPAQUE_BOUND_SONAR
struct SonarTint {
    float3 color;
    uint generation;
};
cbuffer SonarCommand : register(b13) {
    uint4 sonarHeader;
    SonarTint ordinaryTint;
};
#ifdef BATCHED
StructuredBuffer<SonarTint> sonarRows : register(t127);
#endif
#endif

#if OPAQUE_PROXY_PROGRAM
float proxyRandom(float time, uint stream) {
    uint seed = uint(floor(time * 60.0)) + stream;
    seed ^= seed >> 16u;
    seed *= 0x7feb352du;
    seed ^= seed >> 15u;
    seed *= 0x846ca68bu;
    seed ^= seed >> 16u;
    return float(seed & 0x00ffffffu) / 16777216.0;
}

float proxyGaussian(float time, uint stream, float mean, float width, float lo, float hi) {
    float u = max(proxyRandom(time, stream), 1.0 / 16777216.0);
    float v = proxyRandom(time, stream + 1u);
    float normal = sqrt(-2 * log(u)) * cos(6.283185307179586 * v);
    return clamp(mean + width * normal, min(lo, hi), max(lo, hi));
}
#endif

struct Input {
    centroid float2 uv : TEXCOORD0;
    centroid float3 position : TEXCOORD4;
    centroid float4 previous : TEXCOORD6;
#ifdef BATCHED
    nointerpolation uint instanceID : SV_InstanceID;
#endif
    float4 screen : SV_Position;
};
struct Output {
    float4 color : SV_Target0;
    float4 motion : SV_Target1;
    float4 focus : SV_Target2;
    uint feedback : SV_Target3;
    float4 ambient : SV_Target4;
};

Output main(Input input) {
#ifdef BATCHED
    float4 entityModulation = instanceModels[input.instanceID].diffuseModulation;
#endif
    float2 baseUV = input.uv * layerScale.x + frac(gameTime * baseVelocity);
    float2 direction2 = secondVelocity;
#if OPAQUE_BOUND_SONAR
    if (sonarHeader.x != 0x314e4f53u || sonarHeader.y == 0)
        discard;
#ifdef BATCHED
    uint rowCount, rowStride;
    sonarRows.GetDimensions(rowCount, rowStride);
    if (input.instanceID >= rowCount || rowStride != 16)
        discard;
    SonarTint sonar = sonarRows[input.instanceID];
#else
    SonarTint sonar = ordinaryTint;
#endif
    if (sonar.generation != sonarHeader.y || !all(isfinite(sonar.color)) || any(sonar.color < 0))
        discard;
#endif
#if OPAQUE_PROXY_PROGRAM
    float time = max(0, gameTime);
    RESOURCE_PROXY_PROGRAM
    direction2 *= BOUND_TEXTURE2_RATE;
#endif
    float2 secondUV = input.uv;
#if OPAQUE_VIEW_SCROLL
    float3 viewDirection = normalize(input.position);
    secondUV += viewDirection.xy / max(abs(viewDirection.z), 0.01);
#endif
#if OPAQUE_SCREEN_SQUARE2
    secondUV = input.screen.xy * reciprocalTargetSize.y;
#endif
    secondUV = secondUV * layerScale.y + frac(gameTime * direction2);
#if BASE_LAYERS
    // 1 layer per frame, with its mips. The sampler repeats; a clamped axis stays half a texel inside.
    float2 inset = 0.5 / float2(BASE_TEXELS_U, BASE_TEXELS_V);
    baseUV = float2(BASE_WRAP_S ? baseUV.x : clamp(baseUV.x, inset.x, 1 - inset.x),
                    BASE_WRAP_T ? baseUV.y : clamp(baseUV.y, inset.y, 1 - inset.y));
    float layer = fmod(floor(max(0, gameTime) * BASE_FRAME_RATE), BASE_FRAMES);
    float4 layer1 = baseTexture.Sample(samplerMaterial, float3(baseUV, layer));
#elif OPAQUE_BASE_ATLAS
    uint frame = uint(fmod(floor(max(0, gameTime) * BASE_FRAME_RATE), BASE_FRAMES));
    float2 cell = float2(frame % uint(BASE_COLUMNS), frame / uint(BASE_COLUMNS));
    baseUV.x = BASE_WRAP_S ? frac(baseUV.x) : saturate(baseUV.x);
    baseUV.y = BASE_WRAP_T ? frac(baseUV.y) : saturate(baseUV.y);
    baseUV = float2(BASE_ORIGIN_U, BASE_ORIGIN_V) + cell * float2(BASE_STEP_U, BASE_STEP_V) +
             baseUV * float2(BASE_FRAME_U, BASE_FRAME_V);
    float4 layer1 = baseTexture.SampleLevel(samplerMaterial, baseUV, 0);
#else
    float4 layer1 = baseTexture.Sample(samplerMaterial, baseUV);
#endif
#if OPAQUE_SECOND_CUBE
    float4 layer2 = secondTexture.Sample(samplerMaterial, normalize(input.position));
#else
    float4 layer2 = secondTexture.Sample(samplerMaterial, secondUV);
#endif
#ifdef OPAQUE_LAYER1_ALPHA
    layer1.a *= OPAQUE_LAYER1_ALPHA;
    layer2.a *= OPAQUE_LAYER2_ALPHA;
#endif
#if OPAQUE_LAYER1_ENABLED || OPAQUE_LAYER2_ENABLED
    float3 faceNormal = normalize(cross(ddx(input.position), ddy(input.position)));
    float facing = saturate(abs(dot(faceNormal, normalize(-input.position))));
#if OPAQUE_LAYER1_ENABLED
    layer1.rgb *= lerp(OPAQUE_LAYER1_INNER, OPAQUE_LAYER1_OUTER,
                      pow(1-facing, max(OPAQUE_LAYER1_POWER, 0.00001)));
#endif
#if OPAQUE_LAYER2_ENABLED
    layer2.rgb *= lerp(OPAQUE_LAYER2_INNER, OPAQUE_LAYER2_OUTER,
                      pow(1-facing, max(OPAQUE_LAYER2_POWER, 0.00001)));
#endif
#endif
#if OPAQUE_LAYER_TINT
    layer1.rgb *= float3(BASE_TINT_R, BASE_TINT_G, BASE_TINT_B);
    layer2.rgb *= float3(SECOND_TINT_R, SECOND_TINT_G, SECOND_TINT_B);
#endif
#if OPAQUE_ADD_LAYERS
    float3 body = max(0, (layer1.rgb * layer1.a + layer2.rgb * layer2.a) * entityModulation.rgb);
#else
#if OPAQUE_BOUND_SONAR
    float3 body = layer1.rgb * layer2.rgb * sonar.color;
#elif OPAQUE_PROXY_PROGRAM
    // The recipe of these materials turns entity modulation off.
    float3 body = layer1.rgb * layer2.rgb;
#else
    float3 body = layer1.rgb * layer2.rgb * entityModulation.rgb;
#endif
    body *= lightingLimit * rcp(max(lightingLimit, max(body.r, max(body.g, body.b))));
#endif

    float low = min(input.position.z + height, height);
    float span = abs(input.position.z + height - height);
    float2 fractions = saturate((fogBounds.xy - low) / max(1e-5, span));
    float distance = max(1e-5, length(input.position) + fogBase.w);
    float lowDistance = distance * fractions.x;
    float rampDistance = mad(distance, fractions.y, -lowDistance);
    float highDistance = mad(-distance, fractions.y, distance);
    float initialDensity = mad(fogDensity.z, saturate((low - fogBounds.x) * fogBounds.z), fogDensity.x);
    float slope = saturate(span * fogBounds.z) * fogDensity.z / distance;
    float integral = mad(rampDistance, mad(slope * rampDistance, .5, initialDensity),
                         mad(fogDensity.x, lowDistance, highDistance * fogDensity.y));
    float opacity = (1 - exp2(-integral)) * fogDensity.w;
    float directional =
        saturate((-dot(fogOrientation.xyz, normalize(input.position)) - fogDirectional.w) * fogOrientation.w);
    float3 fogColor = mad(fogDirectional.xyz, directional * directional, fogBase.xyz) * fogColorScale;
    float3 color = mad(opacity, fogColor - body, body);
#if OPAQUE_ADD_LAYERS
    color = clamp(color, 0, 5);
#endif
    float brightness = dot(color, float3(.2126, .7152, .0722));

    float2 oldUV = mad(input.previous.xy / input.previous.w, float2(.5, -.5), .5);
    float2 motion = mad(input.screen.xy * reciprocalTargetSize, reciprocalViewportScale, -oldUV) * 1024;
    float depth = nearDistance / (input.screen.z - viewportMaxZ);
    bool nearField = depth < focusEnd;
    float2 parameters = nearField ? focusScaleBias.xy : focusScaleBias.zw;
    float focus = saturate(mad(depth, parameters.x, parameters.y));
    float2 dx = ddx_coarse(input.uv) * 4096;
    float2 dy = ddy_coarse(input.uv) * 4096;
    uint mip = min(65535u, uint(max(dot(dx, dx), dot(dy, dy))));
    bool feedback = all((uint2(input.screen.xy) & 1u) != 0) && dx.x != 0 && dy.x != 0;

    Output output;
    output.color = float4(desaturate != 0 ? brightness.xxx : color, 1);
    output.motion = float4(motion.x, asfloat((asuint(motion.y) & 0xffff8000u) | responsive), 0, 1);
    output.focus = float4(nearField ? -focus : focus, -1, 0, 1);
    output.feedback = feedback ? ((materialId & 65535u) << 16u) | mip : 0u;
    output.ambient = float4(0, 0, 0, 1);
    return output;
}
