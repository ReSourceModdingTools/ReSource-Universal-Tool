// RGDU projected decal vertices use unpacked position, normal, color and tangent.
cbuffer Camera : register(b2) {
    row_major float4x4 projection : packoffset(c1);
    row_major float4x4 previousProjection : packoffset(c6);
};
#ifdef RESOURCE_PROJECTED_INSTANCED
struct ModelInstance {
    float4 rows[6]; float4 modulation; int cubemapID; int lightmapID; float2 unused;
    float4 ambientSH[3]; float4 skyDirection; uint4 packedLightData;
};
StructuredBuffer<ModelInstance> instanceModels : register(t61);
#else
cbuffer Model : register(b3) {
    row_major float3x4 objectToCamera : packoffset(c0);
    row_major float3x4 previousObjectToCamera : packoffset(c3);
};
#endif

void main(
#ifdef RESOURCE_PROJECTED_INSTANCED
uint4 instance : COLOR1, out uint instanceID : SV_InstanceID,
#endif
float3 object : POSITION, float3 objectNormal : NORMAL, float4 color : COLOR,
          float2 uv : TEXCOORD0, float4 objectTangent : TANGENT,
          out float2 texcoord : TEXCOORD0, out float4 modulation : TEXCOORD3,
          out float3 position : TEXCOORD4, out float3 normal : NORMAL,
          out float3 tangent : TANGENT, out float3 bitangent : BINORMAL,
          out float4 previousClip : TEXCOORD6, out precise float4 currentClip : SV_Position) {
#ifdef RESOURCE_PROJECTED_INSTANCED
    ModelInstance model = instanceModels[instance.x];
    row_major float3x4 objectToCamera=float3x4(model.rows[0],model.rows[1],model.rows[2]);
    row_major float3x4 previousObjectToCamera=float3x4(model.rows[3],model.rows[4],model.rows[5]);
    instanceID=instance.x;
#endif
    texcoord = uv;
    modulation = float4(pow(abs(color.rgb), 2.2), color.a);
    position = mul(objectToCamera, float4(object, 1));
    normal = normalize(mul((float3x3)objectToCamera, objectNormal));
    tangent = normalize(mul((float3x3)objectToCamera, objectTangent.xyz));
    bitangent = normalize(cross(normal, tangent) * objectTangent.w);
    previousClip = mul(previousProjection, float4(mul(previousObjectToCamera, float4(object, 1)), 1));
    currentClip = mul(projection, float4(position, 1));
}
