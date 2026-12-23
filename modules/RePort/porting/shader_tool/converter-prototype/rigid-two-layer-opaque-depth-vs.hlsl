// Position-only companion for the ordinary and instanced RGDP opaque passes.
cbuffer Camera : register(b2) { row_major float4x4 projection : packoffset(c1); };
#ifndef BATCHED
cbuffer Model : register(b3) { float4 modelRows[3] : packoffset(c0); };
#endif

void main(uint2 packed : POSITION,
#ifdef BATCHED
          uint4 instance : COLOR1,
#endif
#ifdef RESOURCE_VSM
          out float3 shadowPosition : TEXCOORD4,
#endif
          out precise float4 clip : SV_Position) {
    uint3 quantized = uint3(packed.x & 0x1fffffu,
                            (packed.x >> 21u) | ((packed.y & 1023u) << 11u),
                            packed.y >> 10u);
    float4 object = float4(float3(quantized) / 1024.0 - float3(1024, 1024, 2048), 1);
#ifdef BATCHED
    float3 camera = float3(dot(instanceModels[instance.x].modelRows[0], object),
                           dot(instanceModels[instance.x].modelRows[1], object),
                           dot(instanceModels[instance.x].modelRows[2], object));
#else
    float3 camera = float3(dot(modelRows[0], object), dot(modelRows[1], object), dot(modelRows[2], object));
#endif
#ifdef RESOURCE_VSM
    shadowPosition = camera;
#endif
    clip = mul(projection, float4(camera, 1));
}
