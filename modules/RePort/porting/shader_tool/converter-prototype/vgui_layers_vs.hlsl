// Ordinary and batched S3 RGDU panel vertex streams.
cbuffer Camera : register(b2) {
    float4 viewRows[4] : packoffset(c1);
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
    float4 objectRows[3] : packoffset(c0);
};
#endif

void main(float3 position : POSITION, float4 tint : COLOR0, float2 uv : TEXCOORD0,
#ifdef BATCHED
          uint4 draw : COLOR1,
#endif
          out float2 texcoord : TEXCOORD0, out float4 modulation : TEXCOORD3,
#ifdef BATCHED
          out uint instanceIndex : SV_InstanceID,
#endif
          out precise float4 clip : SV_Position) {
    const float4 positionVector = float4(position, 1);
#ifdef BATCHED
    instanceIndex = draw.x;
    ModelInstance model = models[draw.x];
    float4 world = float4(dot(positionVector, model.modelRows[0]), dot(positionVector, model.modelRows[1]),
                          dot(positionVector, model.modelRows[2]), 1);
#else
    float4 world = float4(dot(positionVector, objectRows[0]), dot(positionVector, objectRows[1]),
                          dot(positionVector, objectRows[2]), 1);
#endif
    clip = float4(dot(world, viewRows[0]), dot(world, viewRows[1]),
                  dot(world, viewRows[2]), dot(world, viewRows[3]));
    texcoord = uv;
    modulation = float4(pow(abs(tint.rgb), 2.2), tint.a);
}
