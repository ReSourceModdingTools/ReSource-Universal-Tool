// Locally authored vertex stage for the Season 3 packed rigid color contract.
cbuffer Camera : register(b2) {
    row_major float4x4 projection : packoffset(c1);
    row_major float4x4 previousProjection : packoffset(c6);
};
#ifndef RESOURCE_INSTANCED
cbuffer Model : register(b3) {
    row_major float3x4 objectToCamera : packoffset(c0);
    row_major float3x4 previousObjectToCamera : packoffset(c3);
};
#endif

#ifdef RESOURCE_RIGID_FLOAT_POSITION
void main(float3 object : POSITION,
#else
void main(uint2 packed : POSITION,
#endif
#ifdef RESOURCE_RIGID_FLOAT_FRAME
          float3 sourceNormal : NORMAL, float4 sourceTangent : TANGENT,
#else
          uint frame : NORMAL,
#endif
#ifdef RESOURCE_RIGID_VERTEX_COLOR
#ifndef RESOURCE_MESH_NO_COLOR
          float4 color : COLOR0,
#endif
#endif
          float2 uv : TEXCOORD0, out float2 texcoord : TEXCOORD0,
#ifdef RESOURCE_RIGID_VERTEX_COLOR
          out float4 modulation : TEXCOORD3,
#endif
          out float3 position : TEXCOORD4,
          out float3 normal : NORMAL,
#ifndef RESOURCE_RIGID_HOLOGRAM
          out float3 tangent : TANGENT, out float3 bitangent : BINORMAL,
#endif
          out float4 previousClip : TEXCOORD6, out precise float4 currentClip : SV_Position
#ifdef RESOURCE_INSTANCED
          , uint4 instance : COLOR1, out uint instanceID : SV_InstanceID
#endif
          ) {
#ifndef RESOURCE_RIGID_FLOAT_POSITION
    uint3 quantized = uint3(packed.x & 0x1fffffu,
                            (packed.x >> 21u) | ((packed.y & 1023u) << 11u),
                            packed.y >> 10u);
    float3 object = float3(quantized) / 1024.0 - float3(1024, 1024, 2048);
#endif
#ifdef RESOURCE_INSTANCED
    ModelInstance model = instanceModels[instance.x];
    float3x4 objectToCamera = float3x4(model.modelRows[0], model.modelRows[1], model.modelRows[2]);
    float3x4 previousObjectToCamera = float3x4(model.modelRows[3], model.modelRows[4], model.modelRows[5]);
    instanceID = instance.x;
#endif

#ifdef RESOURCE_RIGID_FLOAT_FRAME
    // Same arithmetic as the source vertex program; a zero input stays zero.
    normal = normalize(mul((float3x3)objectToCamera, sourceNormal));
    tangent = normalize(mul((float3x3)objectToCamera, sourceTangent.xyz));
    bitangent = normalize(cross(normal, tangent)) * sourceTangent.w;
#else
    float lo = int((frame >> 10u) & 511u) - 256;
    float hi = int((frame >> 19u) & 511u) - 256;
    float dominant = (frame & (1u << 28u)) ? -255.0 : 255.0;
    uint axis = (frame >> 29u) & 3u;
    float3 n = normalize(axis == 1u ? float3(lo, dominant, hi) :
                         axis == 2u ? float3(hi, lo, dominant) : float3(dominant, hi, lo));
    normal = normalize(mul((float3x3)objectToCamera, n));
#ifndef RESOURCE_RIGID_HOLOGRAM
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
    float3 t = tangentA * cosine + tangentB * sine;
    tangent = normalize(mul((float3x3)objectToCamera, t));
    bitangent = normalize(cross(normal, tangent)) * ((frame >> 31u) ? -1.0 : 1.0);
#endif
#endif

    texcoord = uv;
#ifdef RESOURCE_RIGID_VERTEX_COLOR
#ifdef RESOURCE_MESH_NO_COLOR
    modulation = 1;
#else
    modulation = float4(pow(abs(color.rgb), 2.2), color.a);
#endif
#endif
    position = mul(objectToCamera, float4(object, 1));
    currentClip = mul(projection, float4(position, 1));
    previousClip = mul(previousProjection, float4(mul(previousObjectToCamera, float4(object, 1)), 1));
}
