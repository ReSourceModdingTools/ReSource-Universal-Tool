// Uninstanced projected RGDU pixel path. Projector geometry supplies fade
// and tint through the native vertex-color stream.
Texture2D<float4> baseTexture : register(t0);
Texture2D<float4> secondaryTexture : register(t1);
SamplerState materialSampler : register(s2);
cbuffer Camera : register(b2) { float gameTime : packoffset(c0.x); };
#ifdef RESOURCE_PROJECTED_INSTANCED
struct ModelInstance { float4 rows[6]; float4 modulation; int cubemapID; int lightmapID; float2 unused; float4 ambientSH[3]; float4 skyDirection; uint4 packedLightData; };
StructuredBuffer<ModelInstance> instanceModels : register(t61);
#else
cbuffer Model : register(b3) { float4 entityModulation : packoffset(c6); };
#endif

struct Input {
#ifdef RESOURCE_PROJECTED_INSTANCED
uint instanceID : SV_InstanceID;
#endif
    float2 uv : TEXCOORD0;
    float4 modulation : TEXCOORD3;
    float3 position : TEXCOORD4;
    float3 normal : NORMAL;
    float3 tangent : TANGENT;
    float3 bitangent : BINORMAL;
    float4 previousClip : TEXCOORD6;
    float4 screen : SV_Position;
};

struct Output {
    float4 color : SV_Target0;
    float4 motion : SV_Target1;
    float4 focus : SV_Target2;
    uint feedback : SV_Target3;
    float4 ambient : SV_Target4;
};

float coordinate(float uv, float clampMargin) {
    return clampMargin > 0 ? clamp(uv, clampMargin, 1-clampMargin) : uv;
}

Output main(Input input) {
    float time = gameTime;
#ifdef RESOURCE_PROJECTED_INSTANCED
float4 entityModulation=instanceModels[input.instanceID].modulation;
#endif
    RESOURCE_PROXY_PROGRAM
    float2 baseUV = float2(coordinate(input.uv.x, CLAMP_0_S), coordinate(input.uv.y, CLAMP_0_T));
    float2 centered = (input.uv-.5)*float2(SECONDARY_SCALE_U, SECONDARY_SCALE_V);
    float sine, cosine;
    sincos(LAYER2_ROTATION, sine, cosine);
    float2 warped = .5 + float2(centered.x*cosine-centered.y*sine, centered.x*sine+centered.y*cosine);
    warped += float2(LAYER2_TRANSLATE_U, LAYER2_TRANSLATE_V);
    warped = float2(coordinate(warped.x, CLAMP_1_S), coordinate(warped.y, CLAMP_1_T));
    float4 first = baseTexture.Sample(materialSampler, baseUV);
    float4 second = secondaryTexture.Sample(materialSampler, warped);
    float4 modulation = input.modulation*entityModulation;
    float alpha = saturate(first.a*second.a*modulation.a*SECONDARY_ALPHA);
#ifdef ALPHA_EROSION
    // The texture dissolves along its own alpha while the impact fades.
    float coverage = first.a*second.a*SECONDARY_ALPHA;
    float width = clamp(1-ALPHA_EROSION, 1e-5, 1);
    float eroded = saturate((1-modulation.a-(coverage-width))/(2*width));
    alpha = min(coverage*10, 1)*(1-eroded*eroded*(3-2*eroded));
#endif
    float3 rgb = min(first.rgb*second.rgb*modulation.rgb*float3(SECONDARY_TINT_R, SECONDARY_TINT_G, SECONDARY_TINT_B), COLOR_LIMIT);
    Output output;
    output.color = float4(rgb*alpha, alpha);
    output.motion = 0;
    output.focus = float4(0,-alpha,0,alpha);
    output.feedback = 0;
    output.ambient = float4(0,0,0,alpha);
    return output;
}
