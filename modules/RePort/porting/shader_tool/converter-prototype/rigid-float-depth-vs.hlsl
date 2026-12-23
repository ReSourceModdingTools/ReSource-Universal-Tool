// Season 3 RGDC depth passes use float positions.
cbuffer Camera : register(b2) { row_major float4x4 projection : packoffset(c1); };
#ifndef RESOURCE_INSTANCED
cbuffer Model : register(b3) { row_major float3x4 objectToCamera : packoffset(c0); };
#endif

void main(float3 object : POSITION,
#ifdef RESOURCE_DEPTH_CUT
          float2 uv : TEXCOORD0, out float2 texcoord : TEXCOORD0,
#endif
#ifdef RESOURCE_VSM
          out float3 shadowPosition : TEXCOORD4,
#endif
#ifdef RESOURCE_DEPTH_VERTEX_ALPHA
#ifndef RESOURCE_MESH_NO_COLOR
          float4 modulation : COLOR0,
#endif
          out float4 outModulation : TEXCOORD3,
#endif
#ifdef RESOURCE_INSTANCED
          uint4 instance : COLOR1,
#endif
          out precise float4 clip : SV_Position) {
#ifdef RESOURCE_DEPTH_VERTEX_ALPHA
#ifdef RESOURCE_MESH_NO_COLOR
    outModulation = 1;
#else
    outModulation = float4(1,1,1,modulation.a);
#endif
#endif
#ifdef RESOURCE_INSTANCED
    ModelInstance model = instanceModels[instance.x];
    float3x4 objectToCamera = float3x4(model.modelRows[0], model.modelRows[1], model.modelRows[2]);
#endif
    float3 camera = mul(objectToCamera, float4(object, 1));
#ifdef RESOURCE_DEPTH_CUT
    texcoord = uv;
#endif
#ifdef RESOURCE_VSM
    shadowPosition = camera;
#endif
    clip = mul(projection, float4(camera, 1));
}
