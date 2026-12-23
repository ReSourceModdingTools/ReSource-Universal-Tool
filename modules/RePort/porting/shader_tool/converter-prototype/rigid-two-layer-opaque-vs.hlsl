// Packed RGDP and float RGDC positions for Season 3's ordinary and batched model draws.
cbuffer Camera : register(b2) {
    row_major float4x4 projection : packoffset(c1);
    row_major float4x4 previousProjection : packoffset(c6);
};
#ifndef BATCHED
cbuffer Model : register(b3) {
    float4 modelRows[6] : packoffset(c0);
};
#endif

void main(
#ifdef RESOURCE_FIX_FLOATPOS
          float3 objectPosition : POSITION,
#else
          uint2 packed : POSITION,
#endif
          float2 uv : TEXCOORD0,
#ifdef BATCHED
          uint4 instance : COLOR1,
#endif
          out float2 texcoord : TEXCOORD0, out float3 position : TEXCOORD4,
          out float4 previousClip : TEXCOORD6,
#ifdef BATCHED
          out uint instanceID : SV_InstanceID,
#endif
          out precise float4 currentClip : SV_Position) {
#ifdef RESOURCE_FIX_FLOATPOS
    float4 object = float4(objectPosition, 1);
#else
    uint3 quantized = uint3(packed.x & 0x1fffffu,
                            (packed.x >> 21u) | ((packed.y & 1023u) << 11u),
                            packed.y >> 10u);
    float4 object = float4(float3(quantized) / 1024.0 - float3(1024, 1024, 2048), 1);
#endif
#ifdef BATCHED
    instanceID = instance.x;
    float4 modelRows[6] = instanceModels[instanceID].modelRows;
#endif
    texcoord = uv;
    position = float3(dot(modelRows[0], object), dot(modelRows[1], object), dot(modelRows[2], object));
    float3 previous = float3(dot(modelRows[3], object), dot(modelRows[4], object), dot(modelRows[5], object));
    currentClip = mul(projection, float4(position, 1));
    previousClip = mul(previousProjection, float4(previous, 1));
}
