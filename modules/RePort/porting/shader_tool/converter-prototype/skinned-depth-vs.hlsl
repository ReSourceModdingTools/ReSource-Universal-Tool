// Season 3 packed native variable-weight skinned depth vertex rule.
#if !defined(RESOURCE_DEPTH_VARIABLE_WEIGHTS) && !defined(RESOURCE_DEPTH_THREE_WEIGHTS)
#define RESOURCE_DEPTH_VARIABLE_WEIGHTS 1
#endif
cbuffer Camera : register(b2) { row_major float4x4 projection : packoffset(c1); };
#ifndef RESOURCE_INSTANCED
cbuffer Model : register(b3) { float4 modelRows[3] : packoffset(c0); };
#endif
struct Joint { float4 x; float4 y; float4 z; };
StructuredBuffer<Joint> joints : register(t60);
#if defined(RESOURCE_DEPTH_MASK) || defined(RESOURCE_DEPTH_VARIABLE_WEIGHTS)
StructuredBuffer<uint> extraWeights : register(t1);
#endif

#ifdef RESOURCE_SKIN_FLOAT_FRAME
void main(float3 sourcePosition : POSITION,
#else
void main(uint2 packed : POSITION,
#endif
          int2 packedWeights : BLENDWEIGHT,
          uint4 indices : BLENDINDICES,
#ifdef RESOURCE_DEPTH_VERTEX_ALPHA
#ifndef RESOURCE_MESH_NO_COLOR
          float4 color : COLOR0,
#endif
#endif
#ifdef RESOURCE_DEPTH_CUT
          float2 uv : TEXCOORD0, out float2 texcoord : TEXCOORD0,
#endif
#ifdef RESOURCE_DEPTH_VERTEX_ALPHA
          out float4 modulation : TEXCOORD3,
#endif
#ifdef RESOURCE_VSM
          out float3 shadowPosition : TEXCOORD4,
#endif
#ifdef RESOURCE_INSTANCED
          uint4 instance : COLOR1,
#endif
          out precise float4 clip : SV_Position) {
#ifdef RESOURCE_SKIN_FLOAT_FRAME
    float3 position = sourcePosition;
#else
    uint3 quantized = uint3(packed.x & 0x1fffffu,
                            (packed.x >> 21u) | ((packed.y & 1023u) << 11u), packed.y >> 10u);
    float3 position = float3(quantized) / 1024.0 - float3(1024, 1024, 2048);
#endif
#ifdef RESOURCE_INSTANCED
    ModelInstance model = instanceModels[instance.x];
    uint jointBase = instance.y;
    float3 modelTranslation = float3(model.modelRows[0].w, model.modelRows[1].w, model.modelRows[2].w);
#else
    const uint jointBase = 0;
    float3 modelTranslation = float3(modelRows[0].w, modelRows[1].w, modelRows[2].w);
#endif
#if defined(RESOURCE_DEPTH_MASK) || defined(RESOURCE_DEPTH_VARIABLE_WEIGHTS)
    float weight = (float(packedWeights.x) + 1.0) / 32768.0;
    float sum = weight;
    Joint start = joints[jointBase + indices.x];
    float4 x = start.x * weight, y = start.y * weight, z = start.z * weight;
    uint offset = (indices.z << 16) | asuint(packedWeights.y);
    for (uint i = 1; i < indices.w; ++i) {
        uint packedWeight = extraWeights[offset + i - 1];
        weight = (float(packedWeight & 65535) + 1.0) / 32768.0;
        Joint next = joints[jointBase + ((packedWeight >> 16) & 255)];
        x = mad(next.x, weight, x);
        y = mad(next.y, weight, y);
        z = mad(next.z, weight, z);
        sum += weight;
    }
    Joint final = joints[jointBase + indices.y];
    x = mad(final.x, 1 - sum, x);
    y = mad(final.y, 1 - sum, y);
    z = mad(final.z, 1 - sum, z);
#else
    float2 weights = (float2(packedWeights) + 1.0) / 32768.0;
    float third = 1.0 - (weights.x + weights.y);
    Joint first = joints[jointBase + indices.x], second = joints[jointBase + indices.y],
          last = joints[jointBase + indices.z];
    float4 x = mad(last.x, third, mad(second.x, weights.y, first.x * weights.x));
    float4 y = mad(last.y, third, mad(second.y, weights.y, first.y * weights.x));
    float4 z = mad(last.z, third, mad(second.z, weights.y, first.z * weights.x));
#endif
    float3 camera = float3(dot(position, x.xyz), dot(position, y.xyz), dot(position, z.xyz))
                  + float3(x.w, y.w, z.w) + modelTranslation;
#ifdef RESOURCE_VSM
    shadowPosition = camera;
#endif
#ifdef RESOURCE_DEPTH_CUT
    texcoord = uv;
#endif
#ifdef RESOURCE_DEPTH_VERTEX_ALPHA
#ifdef RESOURCE_MESH_NO_COLOR
    modulation = 1;
#else
    modulation = float4(pow(abs(color.rgb), 2.2), color.a);
#endif
#endif
    // Keep projection rounding identical to the skinned color pass.
    clip = mul(projection, float4(camera, 1));
}
