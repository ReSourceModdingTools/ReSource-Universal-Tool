#if FRAMES_0
Texture2DArray<float4> artwork : register(t0);
#else
Texture2D<float4> artwork : register(t0);
#endif
#if SINGLE_PANEL || LIVE_ROW
cbuffer Panel : register(b0) {
    float3 panelTint : packoffset(c22.y);
    float panelOpacity : packoffset(c9.x);
#if LIVE_ROW
    // port_vmt_live.py: 2 rows for each image transform, color and opacity, frame of each image.
    float4 liveValues[6] : packoffset(LIVE_REGISTER);
#endif
};
#endif
#if LIVE_ROW
float2 liveTransform(float2 uv, uint row) {
    return float2(dot(liveValues[row].xyw, float3(uv, 1)), dot(liveValues[row + 1].xyw, float3(uv, 1)));
}
#endif
#if !SINGLE_PANEL
#if FRAMES_1
Texture2DArray<float4> overlay : register(t1);
#else
Texture2D<float4> overlay : register(t1);
#endif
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

#if PANEL_LAYERS || OPAQUE_PANEL || ALPHA_NOISE_PANEL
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

#if PANEL_LAYERS
#ifndef RESOURCE_PROXY_PROGRAM
#define RESOURCE_PROXY_PROGRAM
#endif
#ifndef FRAME_RATE_0
#define FRAME_RATE_0 0
#endif
#ifndef FRAME_RATE_1
#define FRAME_RATE_1 0
#endif
float proxyGaussian(float time, uint stream, float mean, float halfwidth, float low, float high) {
    float size = sqrt(max(0, -2 * log(max(1e-6, proxyRandom(time, stream)))));
    return clamp(mean + halfwidth * size * cos(6.283185307179586 * proxyRandom(time, stream + 1)), low, high);
}
float proxyWrap(float value, float low, float high) {
    return high > low ? value - (high - low) * floor((value - low) / (high - low)) : low;
}
float2 layerUV(float2 uv, float2 scale, float turn, float2 center, float2 move) {
    float sine, cosine;
    sincos(turn, sine, cosine);
    uv = (uv - center) * scale;
    return float2(uv.x * cosine - uv.y * sine, uv.x * sine + uv.y * cosine) + center + move;
}
#endif

float4 main(centroid float2 uv : TEXCOORD0, centroid float4 modulation : TEXCOORD3
#if SCREEN_SQUARE || SCREEN_OVERLAY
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
#if OPAQUE_PANEL || ALPHA_NOISE_PANEL
    float2 overlayUV = uv;
#elif PANEL_LAYERS
    RESOURCE_PROXY_PROGRAM
#if SCREEN_OVERLAY
    float2 overlayUV = screen.xy * reciprocalTargetHeight;
#else
    float2 overlayUV = uv;
#endif
#if LIVE_UV1
    overlayUV = liveTransform(overlayUV, 2);
#elif MOVED_1
    overlayUV = layerUV(overlayUV, float2(LAYER2_SCALE_U, LAYER2_SCALE_V), LAYER2_ROTATION, float2(LAYER2_CENTER_U, LAYER2_CENTER_V),
                        float2(LAYER2_TRANSLATE_U, LAYER2_TRANSLATE_V));
#endif
#if LIVE_UV0
    uv = liveTransform(uv, 0);
#elif MOVED_0
    uv = layerUV(uv, float2(LAYER1_SCALE_U, LAYER1_SCALE_V), LAYER1_ROTATION, float2(LAYER1_CENTER_U, LAYER1_CENTER_V),
                 float2(LAYER1_TRANSLATE_U, LAYER1_TRANSLATE_V));
#endif
#elif SINGLE_PANEL
    float2 overlayUV = uv;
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
#if LIVE_FRAME0
#define FRAME_0 floor(max(0, liveValues[5].x))
#else
#define FRAME_0 floor(max(0, time) * FRAME_RATE_0)
#endif
#if LIVE_FRAME1
#define FRAME_1 floor(max(0, liveValues[5].y))
#else
#define FRAME_1 floor(max(0, time) * FRAME_RATE_1)
#endif
#if FRAMES_0
#define ARTWORK artwork.Sample(panelSampler, float3(uv, fmod(FRAME_0, FRAMES_0)))
#else
#define ARTWORK artwork.Sample(panelSampler, uv)
#endif
#if FRAMES_1
#define OVERLAY overlay.Sample(panelSampler, float3(overlayUV, fmod(FRAME_1, FRAMES_1)))
#else
#define OVERLAY overlay.Sample(panelSampler, overlayUV)
#endif
#if SINGLE_PANEL
#if LIVE_TINT
#define PANEL_TINT liveValues[4].rgb
#else
#define PANEL_TINT panelTint
#endif
#if LIVE_ALPHA
#define PANEL_OPACITY saturate(liveValues[4].a)
#else
#define PANEL_OPACITY panelOpacity
#endif
    float4 layers = ARTWORK * float4(PANEL_TINT, PANEL_OPACITY);
#ifdef GLOBAL_ALPHA  // A proxy writes the opacity in place of the material's own.
    layers.a = ARTWORK.a * saturate(GLOBAL_ALPHA);
#endif
#else
    float4 layers = OVERLAY;
#if !SCREEN_SQUARE
    layers *= ARTWORK;
#endif
#if PANEL_LAYERS
#if LIVE_TINT
#define PANEL_TINT liveValues[4].rgb
#else
#define PANEL_TINT float3(TINT_R, TINT_G, TINT_B)
#endif
#if LIVE_ALPHA
#define PANEL_OPACITY liveValues[4].a
#else
#define PANEL_OPACITY GLOBAL_ALPHA
#endif
    layers *= float4(PANEL_TINT, saturate(PANEL_OPACITY));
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
#if SOLID
    alpha = 1;
#endif
    return float4(rgb * alpha, alpha);
}
