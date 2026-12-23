// RESOURCE_SKIN_FLOAT_FRAME selects float POSITION/NORMAL/TANGENT, RESOURCE_INSTANCED the t61 batch ABI.
// Season 3 packed SKNP color vertex contract.
// Source model conversion emits the native variable-weight representation.
// A legacy three-weight stream must explicitly opt in to its separate decoder.
#if !defined(RESOURCE_SKIN_VARIABLE_WEIGHTS) && !defined(RESOURCE_SKIN_THREE_WEIGHTS)
#define RESOURCE_SKIN_VARIABLE_WEIGHTS 1
#endif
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

#ifdef RESOURCE_SKIN_VARIABLE_WEIGHTS
StructuredBuffer<uint> extraWeights : register(t1);

Joint blend(StructuredBuffer<Joint> palette, uint4 indices, int2 weights, uint jointBase) {
    float weight = (float(weights.x) + 1.0) / 32768.0;
    float sum = weight;
    Joint joint = palette[jointBase + indices.x];
    joint.x *= weight;
    joint.y *= weight;
    joint.z *= weight;
    uint offset = (indices.z << 16) | asuint(weights.y);
    for (uint i = 1; i < indices.w; ++i) {
        uint packedWeight = extraWeights[offset + i - 1];
        weight = (float(packedWeight & 65535u) + 1.0) / 32768.0;
        Joint next = palette[jointBase + ((packedWeight >> 16) & 255u)];
        joint.x = mad(next.x, weight, joint.x);
        joint.y = mad(next.y, weight, joint.y);
        joint.z = mad(next.z, weight, joint.z);
        sum += weight;
    }
    Joint last = palette[jointBase + indices.y];
    joint.x = mad(last.x, 1 - sum, joint.x);
    joint.y = mad(last.y, 1 - sum, joint.y);
    joint.z = mad(last.z, 1 - sum, joint.z);
    return joint;
}
#else
Joint blend(StructuredBuffer<Joint> palette, uint3 indices, float3 weights, uint jointBase) {
    Joint first = palette[jointBase + indices.x], second = palette[jointBase + indices.y],
          third = palette[jointBase + indices.z];
    Joint joint;
    joint.x = mad(third.x, weights.z, mad(second.x, weights.y, first.x * weights.x));
    joint.y = mad(third.y, weights.z, mad(second.y, weights.y, first.y * weights.x));
    joint.z = mad(third.z, weights.z, mad(second.z, weights.y, first.z * weights.x));
    return joint;
}

#endif

float3 rotate(Joint joint, float3 value) {
    return float3(dot(value, joint.x.xyz), dot(value, joint.y.xyz), dot(value, joint.z.xyz));
}

float3 translate(Joint joint, float3 value, float3 modelTranslation) {
    return rotate(joint, value) + float3(joint.x.w, joint.y.w, joint.z.w)
           + modelTranslation;
}

#ifdef RESOURCE_SKIN_FLOAT_FRAME
void main(float3 sourcePosition : POSITION,
#else
void main(uint2 packed : POSITION,
#endif
          int2 packedWeights : BLENDWEIGHT, uint4 indices : BLENDINDICES,
#ifndef RESOURCE_SKIN_UNLIT
#ifdef RESOURCE_SKIN_FLOAT_FRAME
          float3 sourceNormal : NORMAL,
          float4 sourceTangent : TANGENT,
#else
          uint frame : NORMAL,
#endif
#endif
#ifdef RESOURCE_SKIN_VERTEX_COLOR
#ifndef RESOURCE_MESH_NO_COLOR
          float4 color : COLOR0,
#endif
#endif
          float2 uv : TEXCOORD0,
#ifdef RESOURCE_INSTANCED
          uint4 instance : COLOR1,
#endif
          out float2 texcoord : TEXCOORD0,
#ifdef RESOURCE_SKIN_VERTEX_COLOR
          out float4 modulation : TEXCOORD3,
#endif
          out float3 position : TEXCOORD4,
#ifndef RESOURCE_SKIN_UNLIT
          out float3 normal : NORMAL,
#ifndef RESOURCE_SKIN_HOLOGRAM
          out float3 tangent : TANGENT, out float3 bitangent : BINORMAL,
#endif
#endif
          out float4 previousClip : TEXCOORD6, out precise float4 currentClip : SV_Position
#ifdef RESOURCE_INSTANCED
          , out uint instanceID : SV_InstanceID
#endif
          ) {
#ifdef RESOURCE_SKIN_FLOAT_FRAME
    float3 objectPosition = sourcePosition;
#else
    uint3 quantized = uint3(packed.x & 0x1fffffu,
                           (packed.x >> 21u) | ((packed.y & 1023u) << 11u), packed.y >> 10u);
    float3 objectPosition = float3(quantized) / 1024.0 - float3(1024, 1024, 2048);
#endif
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
#ifdef RESOURCE_SKIN_VARIABLE_WEIGHTS
    Joint current = blend(joints, indices, packedWeights, jointBase.x);
    Joint previous = blend(previousJoints, indices, packedWeights, jointBase.y);
#else
    float2 weights = (float2(packedWeights) + 1.0) / 32768.0;
    float3 influence = float3(weights, 1 - (weights.x + weights.y));
    Joint current = blend(joints, indices.xyz, influence, jointBase.x);
    Joint previous = blend(previousJoints, indices.xyz, influence, jointBase.y);
#endif

#ifndef RESOURCE_SKIN_UNLIT
#ifdef RESOURCE_SKIN_FLOAT_FRAME
    normal = rotate(current, sourceNormal);
#ifndef RESOURCE_SKIN_HOLOGRAM
    tangent = rotate(current, sourceTangent.xyz);
    bitangent = cross(normal, tangent) * sourceTangent.w;
#endif
#else
    float lo = int((frame >> 10u) & 511u) - 256;
    float hi = int((frame >> 19u) & 511u) - 256;
    float dominant = (frame & (1u << 28u)) ? -255.0 : 255.0;
    uint axis = (frame >> 29u) & 3u;
    float3 n = normalize(axis == 1u ? float3(lo, dominant, hi) :
                         axis == 2u ? float3(hi, lo, dominant) : float3(dominant, hi, lo));
#ifdef RESOURCE_SKIN_HOLOGRAM
    normal = normalize(rotate(current, n));
#else
    float3 tangentA, tangentB;
    if (n.z < -0.9999) {
        tangentA = float3(0, -1, 0);
        tangentB = float3(-1, 0, 0);
    } else {
        float inv = 1.0 / (1.0 + n.z);
        float crossXY = -n.x * n.y * inv;
        tangentA = float3(1.0 - n.x * n.x * inv, crossXY, -n.x);
        tangentB = float3(crossXY, 1.0 - n.y * n.y * inv, -n.y);
    }
    float sine, cosine;
    sincos((frame & 1023u) * asfloat(0x3bc9422cu), sine, cosine);
    normal = normalize(rotate(current, n));
    tangent = normalize(rotate(current, tangentA * cosine + tangentB * sine));
    bitangent = cross(normal, tangent) * ((frame >> 31u) ? -1.0 : 1.0);
#endif
#endif
#endif
    texcoord = uv;
#ifdef RESOURCE_SKIN_VERTEX_COLOR
#ifdef RESOURCE_MESH_NO_COLOR
    modulation = 1;
#else
    modulation = float4(pow(abs(color.rgb), 2.2), color.a);
#endif
#endif
    position = translate(current, objectPosition, currentTranslation);
    currentClip = mul(projection, float4(position, 1));
    previousClip = mul(previousProjection, float4(translate(previous, objectPosition, previousTranslation), 1));
}
