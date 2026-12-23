// Packed Season 3 skin stream with only the inputs consumed by unlit cards.
cbuffer Camera : register(b2) {
    row_major float4x4 projection : packoffset(c1);
    row_major float4x4 previousProjection : packoffset(c6);
};
#ifndef RESOURCE_INSTANCED
cbuffer Model : register(b3) { float4 modelRows[6] : packoffset(c0); };
#endif
struct Joint { float4 x; float4 y; float4 z; };
StructuredBuffer<Joint> joints : register(t60);
StructuredBuffer<Joint> previousJoints : register(t62);

float3 transform(StructuredBuffer<Joint> palette, uint3 indices, float3 weight, float3 position, float3 modelTranslation,
                 uint jointBase, bool direction) {
    Joint first = palette[jointBase + indices.x], second = palette[jointBase + indices.y],
          third = palette[jointBase + indices.z];
    float4 x = mad(third.x, weight.z, mad(second.x, weight.y, first.x * weight.x));
    float4 y = mad(third.y, weight.z, mad(second.y, weight.y, first.y * weight.x));
    float4 z = mad(third.z, weight.z, mad(second.z, weight.y, first.z * weight.x));
    float3 rotated = float3(dot(position, x.xyz), dot(position, y.xyz), dot(position, z.xyz));
    if (direction) return rotated;
    return rotated + float3(x.w, y.w, z.w) + modelTranslation;
}

#ifdef RESOURCE_SKIN_FLOAT_FRAME
void main(float3 sourcePosition : POSITION,
#else
void main(uint2 packed : POSITION,
#endif
          int2 packedWeights : BLENDWEIGHT, uint4 indices : BLENDINDICES,
#ifdef RESOURCE_UNLIT_GODRAY
#ifdef RESOURCE_SKIN_FLOAT_FRAME
          float3 sourceNormal : NORMAL,
#else
          uint frame : NORMAL,
#endif
#endif
#ifdef RESOURCE_UNLIT_VERTEX_ALPHA
#ifndef RESOURCE_MESH_NO_COLOR
          float4 color : COLOR0,
#endif
#endif
          float2 uv : TEXCOORD0,
#ifdef RESOURCE_INSTANCED
          uint4 instance : COLOR1,
#endif
          out float2 texcoord : TEXCOORD0,
#ifdef RESOURCE_UNLIT_VERTEX_ALPHA
          out float4 modulation : TEXCOORD3,
#endif
#ifndef RESOURCE_UNLIT_NO_FOG
          out float3 position : TEXCOORD4,
#endif
#ifdef RESOURCE_UNLIT_MOTION
          out float4 previous : TEXCOORD6,
#endif
#ifdef RESOURCE_UNLIT_GODRAY
          out float3 normal : NORMAL,
#endif
          out precise float4 current : SV_Position
#ifdef RESOURCE_INSTANCED
          , out uint instanceID : SV_InstanceID
#endif
          ) {
#ifdef RESOURCE_SKIN_FLOAT_FRAME
    float3 objectPosition = sourcePosition;
#else
    uint3 quantized = uint3(packed.x & 0x1fffffu, (packed.x >> 21u) | ((packed.y & 1023u) << 11u), packed.y >> 10u);
    float3 objectPosition = float3(quantized) / 1024.0 - float3(1024, 1024, 2048);
#endif
    float2 weights = (float2(packedWeights) + 1.0) / 32768.0;
    float3 weight = float3(weights, 1 - (weights.x + weights.y));
#ifdef RESOURCE_INSTANCED
    ModelInstance model = instanceModels[instance.x];
    instanceID = instance.x;
    uint2 jointBase = instance.yz;
    float3 currentTranslation = float3(model.modelRows[0].w, model.modelRows[1].w, model.modelRows[2].w);
    float3 previousTranslation = float3(model.modelRows[3].w, model.modelRows[4].w, model.modelRows[5].w);
#else
    const uint2 jointBase = 0;
    float3 currentTranslation = float3(modelRows[0].w, modelRows[1].w, modelRows[2].w);
    float3 previousTranslation = float3(modelRows[3].w, modelRows[4].w, modelRows[5].w);
#endif
    float3 camera = transform(joints, indices.xyz, weight, objectPosition, currentTranslation, jointBase.x, false);
#ifdef RESOURCE_UNLIT_GODRAY
#ifdef RESOURCE_SKIN_FLOAT_FRAME
    float3 n = sourceNormal;
#else
    float lo = int((frame >> 10u) & 511u) - 256;
    float hi = int((frame >> 19u) & 511u) - 256;
    float dominant = (frame & (1u << 28u)) ? -255.0 : 255.0;
    uint axis = (frame >> 29u) & 3u;
    float3 n = normalize(axis == 1u ? float3(lo, dominant, hi) :
                         axis == 2u ? float3(hi, lo, dominant) : float3(dominant, hi, lo));
#endif
    normal = normalize(transform(joints, indices.xyz, weight, n, currentTranslation, jointBase.x, true));
#endif
    texcoord = uv;
#ifdef RESOURCE_UNLIT_VERTEX_ALPHA
#ifdef RESOURCE_MESH_NO_COLOR
    modulation = 1;
#else
    modulation = float4(pow(abs(color.rgb), 2.2), color.a);
#endif
#endif
#ifndef RESOURCE_UNLIT_NO_FOG
    position = camera;
#endif
#ifdef RESOURCE_UNLIT_MOTION
    float3 previousCamera = transform(previousJoints, indices.xyz, weight, objectPosition,
                                      previousTranslation, jointBase.y, false);
    previous = mul(previousProjection, float4(previousCamera, 1));
#endif
    current = mul(projection, float4(camera, 1));
}
