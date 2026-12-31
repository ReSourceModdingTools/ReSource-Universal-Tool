Texture2D<float4> artwork : register(t0);
#if SINGLE_PANEL
cbuffer Panel : register(b0) {
    float3 panelTint : packoffset(c22.y);
    float panelOpacity : packoffset(c9.x);
};
#else
Texture2D<float4> overlay : register(t1);
#endif
SamplerState panelSampler : register(s2);
cbuffer Camera : register(b2) {
    float time : packoffset(c0.x);
    float exposureLimit : packoffset(c37.y);
    float reciprocalTargetHeight : packoffset(c38.w);
};
cbuffer View : register(b1) {
    float desaturation : packoffset(c0.w);
};
#ifdef BATCHED
struct ModelInstance {
    float4 modelRows[6];
    float4 modulation;
    int cubemapID;
    int lightmapID;
    float2 reserved;
    float4 ambientSH[3];
    float4 skyDirSunVis;
    uint4 packedLightData;
};
StructuredBuffer<ModelInstance> models : register(t61);
#else
cbuffer Model : register(b3) {
    float4 modelModulation : packoffset(c6);
};
#endif

#if SCRIPT_UV
struct ScriptUVRow {
    float2 value;
    uint generation;
    uint reserved;
};
cbuffer ScriptUVCommand : register(b13) {
    uint4 uvHeader;
    ScriptUVRow ordinaryUV;
};
#ifdef BATCHED
StructuredBuffer<ScriptUVRow> scriptUVRows : register(t127);
#endif
#endif

#if VISUAL_NOISE || OPAQUE_PANEL || ALPHA_NOISE_PANEL
float proxyRandom(float time, uint stream) {
    uint seed = uint(floor(time * 60.0)) + 0x9e3779b9u * (stream + 1u);
    seed ^= seed >> 16;
    seed *= 0x7feb352du;
    seed ^= seed >> 15;
    seed *= 0x846ca68bu;
    seed ^= seed >> 16;
    return float(seed & 0x00ffffffu) / 16777216.0;
}
#endif

float4 main(centroid float2 uv : TEXCOORD0, centroid float4 modulation : TEXCOORD3
#if SCREEN_SQUARE
            , float4 screen : SV_Position
#endif
#ifdef BATCHED
            , nointerpolation uint instanceIndex : SV_InstanceID
#endif
           ) : SV_Target0 {
#ifdef BATCHED
    float modelAlpha = models[instanceIndex].modulation.a;
#else
    float modelAlpha = modelModulation.a;
#endif
#if SCRIPT_UV
    if (uvHeader.x != 0x31565556 || uvHeader.y == 0) discard;
#ifdef BATCHED
    uint rows, stride;
    scriptUVRows.GetDimensions(rows, stride);
    if (instanceIndex >= rows || stride != 16) discard;
    ScriptUVRow scriptUV = scriptUVRows[instanceIndex];
#else
    ScriptUVRow scriptUV = ordinaryUV;
#endif
    if (scriptUV.generation != uvHeader.y || !all(isfinite(scriptUV.value))) discard;
    float2 overlayUV = uv;
#if SCRIPT_UV_SCALE
    float2 center = float2(UV_X, UV_Y);
    uv = (uv - center) * scriptUV.value + center;
#else
    uv = (uv - 0.5) * float2(UV_X, UV_Y) + 0.5 + scriptUV.value;
#endif
#elif OPAQUE_PANEL || ALPHA_NOISE_PANEL
    float2 overlayUV = uv;
#elif VISUAL_NOISE
    RESOURCE_PROXY_PROGRAM
    float2 center = (uv - 0.5) * float2(LAYER2_SCALE_U, LAYER2_SCALE_V);
    float sine, cosine;
    sincos(LAYER2_ROTATION, sine, cosine);
    float2 overlayUV = float2(center.x * cosine - center.y * sine, center.x * sine + center.y * cosine);
    overlayUV += 0.5 + float2(LAYER2_TRANSLATE_U, LAYER2_TRANSLATE_V);
#elif TURNING_PANEL
    RESOURCE_PROXY_PROGRAM
    float2 overlayUV = uv;
    float2 center = uv - 0.5;
    float sine, cosine;
    sincos(LAYER1_ROTATION, sine, cosine);
    uv = float2(center.x * cosine - center.y * sine, center.x * sine + center.y * cosine) + 0.5;
#elif SINGLE_PANEL
    float2 overlayUV = uv;
#elif ADDITIVE_OVERLAY
    float phase = 6.283185307179586 * time / BASE_ROTATION_PERIOD;
    float degrees = lerp(BASE_ROTATION_MIN, BASE_ROTATION_MAX, 0.5 + 0.5 * sin(phase));
    float sine, cosine;
    sincos(radians(degrees), sine, cosine);
    float2 overlayUV = uv;
    float2 center = uv - 0.5;
    uv = float2(center.x * cosine - center.y * sine, center.x * sine + center.y * cosine) + 0.5;
#elif ROTATE_LAYER
    float sine, cosine;
    sincos(radians(fmod(time * ROTATION_RATE + ROTATION_START, 360)), sine, cosine);
    float2 centered = uv - 0.5;
    float2 overlayUV = float2(centered.x * cosine - centered.y * sine,
                             centered.x * sine + centered.y * cosine) + 0.5;
#else
    float2 scroll = frac(time * float2(SCROLL_U, SCROLL_V));
#if SCREEN_SQUARE
    float2 overlayUV = screen.xy * reciprocalTargetHeight * SCROLL_SCALE + scroll;
#else
    float2 overlayUV = uv * SCROLL_SCALE + scroll;
#endif
#endif
#ifdef CLAMP_0_S
    uv.x = clamp(uv.x, CLAMP_0_S, 1 - CLAMP_0_S);
#endif
#ifdef CLAMP_0_T
    uv.y = clamp(uv.y, CLAMP_0_T, 1 - CLAMP_0_T);
#endif
#ifdef CLAMP_1_S
    overlayUV.x = clamp(overlayUV.x, CLAMP_1_S, 1 - CLAMP_1_S);
#endif
#ifdef CLAMP_1_T
    overlayUV.y = clamp(overlayUV.y, CLAMP_1_T, 1 - CLAMP_1_T);
#endif
#if SINGLE_PANEL
    float4 layers = artwork.Sample(panelSampler,uv) * float4(panelTint,panelOpacity);
#else
    float4 layers = overlay.Sample(panelSampler, overlayUV);
#if !SCREEN_SQUARE
    layers *= artwork.Sample(panelSampler, uv);
#endif
#endif
#if NO_VERTEX_COLOR
    modulation.rgb = 1;
#endif
#if NO_VERTEX_ALPHA
    modulation.a = 1;
#endif
#if OPAQUE_PANEL
    float noise = lerp(COLOR_NOISE_MIN, COLOR_NOISE_MAX, proxyRandom(time, 0));
    float3 rgb = layers.rgb * noise;
#elif ALPHA_NOISE_PANEL
    float3 rgb = layers.rgb;
#else
    float3 rgb = layers.rgb * modulation.rgb;
#endif
#if VISUAL_NOISE
    rgb *= float3(LAYER1_TINT_R, LAYER1_TINT_G, LAYER1_TINT_B) *
           float3(LAYER2_TINT_R, LAYER2_TINT_G, LAYER2_TINT_B);
#endif
    rgb *= exposureLimit / max(0.00001, max(exposureLimit, max(rgb.r, max(rgb.g, rgb.b))));
    float gray = dot(rgb, float3(0.2126, 0.7152, 0.0722));
    rgb = desaturation != 0 ? gray.xxx : rgb;
#if OPAQUE_PANEL
    float alpha = 1;
#elif ALPHA_NOISE_PANEL
    float noise = lerp(ALPHA_NOISE_MIN, ALPHA_NOISE_MAX, proxyRandom(time, 0));
    float alpha = layers.a * noise * modelAlpha;
#else
    float alpha = layers.a * modulation.a * modelAlpha;
#endif
#ifdef ALPHA_TEST
    clip(alpha - ALPHA_TEST);
#endif
    return float4(rgb * alpha, alpha);
}
