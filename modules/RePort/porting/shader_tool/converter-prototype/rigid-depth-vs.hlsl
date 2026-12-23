// Locally authored S3 rigid RGDP depth vertex conversion.
cbuffer Camera : register(b2) { row_major float4x4 projection : packoffset(c1); };
#ifndef RESOURCE_INSTANCED
cbuffer Model : register(b3) { row_major float3x4 objectToCamera : packoffset(c0); };
#endif

void main(uint2 packed : POSITION,
#ifdef RESOURCE_VSM
          out float3 shadowPosition : TEXCOORD4,
#endif
#ifdef RESOURCE_INSTANCED
          uint4 instance : COLOR1,
#endif
          out precise float4 clip : SV_Position) {
    uint3 quantized = uint3(packed.x & 0x1fffffu,
                            (packed.x >> 21u) | ((packed.y & 1023u) << 11u),
                            packed.y >> 10u);
    float3 object = float3(quantized) / 1024.0 - float3(1024, 1024, 2048);
#ifdef RESOURCE_INSTANCED
    ModelInstance model = instanceModels[instance.x];
    float3x4 objectToCamera = float3x4(model.modelRows[0], model.modelRows[1], model.modelRows[2]);
#endif
    float3 camera = mul(objectToCamera, float4(object, 1));
#ifdef RESOURCE_VSM
    shadowPosition = camera;
#endif
    clip = mul(projection, float4(camera, 1));
}
