// Season 3 float-position, skinned decal variants; RESOURCE_INSTANCED selects the t61 batch ABI.
cbuffer Camera : register(b2) {
    row_major float4x4 projection : packoffset(c1);
    row_major float4x4 previousProjection : packoffset(c6);
}
#ifndef RESOURCE_INSTANCED
cbuffer Model : register(b3) {
    float4 modelRows[6] : packoffset(c0);
}
#endif

struct Joint {
    float4 x;
    float4 y;
    float4 z;
};

StructuredBuffer<Joint> joints : register(t60);
StructuredBuffer<Joint> previousJoints : register(t62);

Joint blend(StructuredBuffer<Joint> palette, uint3 indices, float3 influence, uint jointBase) {
    Joint first = palette[jointBase + indices.x];
    Joint second = palette[jointBase + indices.y];
    Joint third = palette[jointBase + indices.z];
    Joint result;
    result.x = mad(third.x, influence.z, mad(second.x, influence.y, first.x * influence.x));
    result.y = mad(third.y, influence.z, mad(second.y, influence.y, first.y * influence.x));
    result.z = mad(third.z, influence.z, mad(second.z, influence.y, first.z * influence.x));
    return result;
}

float3 rotate(Joint joint, float3 direction) {
    return float3(dot(joint.x.xyz, direction), dot(joint.y.xyz, direction), dot(joint.z.xyz, direction));
}

float3 transform(Joint joint, float3 position, float3 modelTranslation) {
    precise float3 skinned = rotate(joint, position) + float3(joint.x.w, joint.y.w, joint.z.w);
    return skinned + modelTranslation;
}

float4 project(float4x4 cameraProjection, float3 position) {
    precise float4 clip;
    [unroll] for (uint row = 0; row < 4; ++row)
        clip[row] = dot(cameraProjection[row].xyz, position) + cameraProjection[row].w;
    return clip;
}

#ifdef RESOURCE_SKNC
void decodeFrame(uint frame, out float3 normal, out float4 tangent) {
    float lower = float(int((frame >> 10u) & 511u) - 256);
    float upper = float(int((frame >> 19u) & 511u) - 256);
    float dominant = (frame & (1u << 28u)) ? -255.0 : 255.0;
    float reciprocal = rsqrt(mad(lower, lower, mad(upper, upper, 65025.0)));
    float3 decoded = float3(lower, dominant, upper) * reciprocal;
    uint axis = (frame >> 29u) & 3u;
    normal = axis == 1u ? decoded.xyz : axis == 2u ? decoded.zxy : decoded.yzx;

    float3 across, alongside;
    if (normal.z < -0.9999) {
        across = float3(0, -1, 0);
        alongside = float3(-1, 0, 0);
    } else {
        float inverse = 1.0 / (1.0 + normal.z);
        float slope = -inverse * normal.x;
        float offAxis = normal.y * slope;
        across = float3(mad(slope, normal.x, 1.0), offAxis, -normal.x);
        alongside = float3(offAxis, mad(-inverse, normal.y * normal.y, 1.0), -normal.y);
    }
    float sine, cosine;
    sincos((frame & 1023u) * asfloat(0x3bc9422cu), sine, cosine);
    tangent = float4(mad(across, cosine, alongside * sine), frame >> 31u ? -1.0 : 1.0);
}
#endif

void main(
    float3 objectPosition : POSITION,
#ifdef RESOURCE_SKNC
    int2 packedWeights : BLENDWEIGHT,
    uint4 indices : BLENDINDICES,
    uint packedFrame : NORMAL,
#else
    float2 weights : BLENDWEIGHT,
    uint4 indices : BLENDINDICES,
    float3 objectNormal : NORMAL,
#endif
#ifndef RESOURCE_MESH_NO_COLOR
    float4 tint : COLOR0,
#endif
    float2 uv : TEXCOORD0,
#ifndef RESOURCE_SKNC
    float4 objectTangent : TANGENT,
#endif
    out float2 materialUV : TEXCOORD0,
    out float4 modulation : TEXCOORD3,
    out float3 relativeWorld : TEXCOORD4,
    out float3 normal : NORMAL,
    out float3 tangent : TANGENT,
    out float3 bitangent : BINORMAL,
    out float4 previousClip : TEXCOORD6,
    out precise float4 currentClip : SV_Position
#ifdef RESOURCE_INSTANCED
    , uint4 instance : COLOR1, out uint instanceID : SV_InstanceID
#endif
) {
#ifdef RESOURCE_SKNC
    float2 weights = (float2(packedWeights) + 1.0) / 32768.0;
    float3 objectNormal;
    float4 objectTangent;
    decodeFrame(packedFrame, objectNormal, objectTangent);
#endif
    float3 influence = float3(weights, 1.0 - (weights.x + weights.y));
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
    Joint current = blend(joints, indices.xyz, influence, jointBase.x);
    Joint previous = blend(previousJoints, indices.xyz, influence, jointBase.y);
    relativeWorld = transform(current, objectPosition, currentTranslation);
    currentClip = project(projection, relativeWorld);
    previousClip = project(previousProjection, transform(previous, objectPosition, previousTranslation));
    float3 transformedNormal = rotate(current, objectNormal);
    normal = transformedNormal * rcp(sqrt(dot(transformedNormal, transformedNormal)));
    tangent = normalize(rotate(current, objectTangent.xyz));
    bitangent = cross(normal, tangent) * objectTangent.w;
#ifdef RESOURCE_MESH_NO_COLOR
    modulation = 1;
#else
    modulation = float4(pow(abs(tint.rgb), 2.2), tint.a);
#endif
    materialUV = uv;
}
