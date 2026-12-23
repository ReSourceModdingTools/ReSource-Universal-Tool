// Authored S3 packed rigid/color vertex adapter. No skin palette or billboard ABI.
cbuffer Camera : register(b2) {
    row_major float4x4 projection : packoffset(c1);
    row_major float4x4 previousProjection : packoffset(c6);
};
#ifdef RESOURCE_FIX_INSTANCED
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
#ifdef RESOURCE_FIX_FLOATPOS
    float3 object : POSITION,
#else
    uint2 packed : POSITION,
#endif
    uint frame : NORMAL,
#ifndef RESOURCE_FIX_SCROLL_ONLY
#ifndef RESOURCE_MESH_NO_COLOR
    float4 color : COLOR0,
#endif
#endif
#ifdef RESOURCE_FIX_INSTANCED
    uint4 instance : COLOR1, out uint instanceID : SV_InstanceID,
#endif
    float2 uv : TEXCOORD0, out float2 texcoord : TEXCOORD0,
    out float4 modulation : TEXCOORD3, out float3 position : TEXCOORD4,
#ifdef RESOURCE_FIX_EDGE
    out float3 normal : NORMAL,
#endif
    out float4 previousClip : TEXCOORD6, out precise float4 clip : SV_Position) {
#ifndef RESOURCE_FIX_FLOATPOS
    uint3 q=uint3(packed.x & 0x1fffffu,
        (packed.x >> 21u) | ((packed.y & 1023u) << 11u), packed.y >> 10u);
    float3 object=float3(q)/1024.0-float3(1024,1024,2048);
#endif
#ifdef RESOURCE_FIX_INSTANCED
    ModelInstance record=instanceModels[instance.x];
    row_major float3x4 objectToCamera=float3x4(record.rows[0],record.rows[1],record.rows[2]);
    row_major float3x4 previousObjectToCamera=float3x4(record.rows[3],record.rows[4],record.rows[5]);
    instanceID=instance.x;
#endif
    texcoord=uv;
#ifdef RESOURCE_FIX_SCROLL_ONLY
    modulation=1;
#else
#ifdef RESOURCE_MESH_NO_COLOR
    modulation = 1;
#else
    modulation=float4(pow(abs(color.rgb),2.2),color.a);
#endif
#endif
    position=mul(objectToCamera,float4(object,1));
#ifdef RESOURCE_FIX_EDGE
    float lo=int((frame>>10u)&511u)-256, hi=int((frame>>19u)&511u)-256;
    float dominant=(frame&(1u<<28u))?-255.0:255.0;
    uint axis=(frame>>29u)&3u;
    float3 n=normalize(axis==1u?float3(lo,dominant,hi):
        axis==2u?float3(hi,lo,dominant):float3(dominant,hi,lo));
    normal=normalize(mul((float3x3)objectToCamera,n));
#endif
    clip=mul(projection,float4(position,1));
    previousClip=mul(previousProjection,float4(mul(previousObjectToCamera,float4(object,1)),1));
}
