// Season 3 vertex-stream contract for masked particle refraction.
cbuffer Camera : register(b2) {
    row_major float4x4 project : packoffset(c1);
#ifdef RESOURCE_REFRACT_MOTION
    row_major float4x4 previousProject : packoffset(c6);
#endif
    float2 viewportBias : packoffset(c42.z);
    float2 viewportScale : packoffset(c43);
}
cbuffer Model : register(b3) {
    row_major float3x4 objectToRelative : packoffset(c0);
#ifdef RESOURCE_REFRACT_MOTION
    row_major float3x4 previousObjectToRelative : packoffset(c3);
#endif
}

void main(float3 xyz : POSITION,
          float4 color : COLOR0,
          float3 texcoord : TEXCOORD0,
#ifdef RESOURCE_PARTICLE_ATLAS_RECTS
          out float3 uv : TEXCOORD0,
#else
          out float2 uv : TEXCOORD0,
#endif
          out float4 tint : COLOR0,
          out float3 screen : TEXCOORD2,
#ifdef RESOURCE_REFRACT_MOTION
          out float4 previousClip : TEXCOORD4,
#endif
          out precise float4 clip : SV_Position) {
    precise float3 relative;
    [unroll] for (uint axis = 0; axis < 3; ++axis)
        relative[axis] = dot(xyz, objectToRelative[axis].xyz) + objectToRelative[axis].w;
    precise float4 position;
    [unroll] for (uint row = 0; row < 4; ++row)
        position[row] = dot(relative, project[row].xyz) + project[row].w;
    clip = position;
#ifdef RESOURCE_PARTICLE_ATLAS_RECTS
    uv = texcoord;
#else
    uv = texcoord.xy;
#endif
    tint = float4(4.0 * (color.rgb * color.rgb), color.a);
    float2 adjusted = position.xy * float2(1.0, -1.0) + position.w;
    float screenW = 2.0 * position.w;
    screen = float3(mad(adjusted, viewportScale, viewportBias * screenW), screenW);
#ifdef RESOURCE_REFRACT_MOTION
    previousClip = mul(previousProject, float4(mul(previousObjectToRelative, float4(xyz,1.0)),1.0));
#endif
}
