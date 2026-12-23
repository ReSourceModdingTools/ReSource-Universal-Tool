// Locally authored Season 3 particle vertex rule for camera-facing mode 0.
struct Particle { uint4 fields[5]; };
StructuredBuffer<Particle> particles : register(t63);
cbuffer Camera : register(b2) {
    row_major float4x4 projection : packoffset(c1);
#ifdef RESOURCE_CLIP
    float4 clipPlane : packoffset(c10);
#endif
};
cbuffer Model : register(b3) { row_major float3x4 objectToCamera : packoffset(c0); };

struct Output {
    float2 uv : TEXCOORD0;
    nointerpolation uint2 frames : TEXCOORD1;
    float4 color : COLOR0;
    float4 particle : TEXCOORD2;
    float3 world : TEXCOORD4;
    precise float4 position : SV_Position;
#ifdef RESOURCE_CLIP
    float clipDistance : SV_ClipDistance0;
#endif
};

float3 reconstruct(float4 clip) {
    float3 rowX = projection[0].xyz * clip.w - projection[3].xyz * clip.x;
    float3 rowY = projection[1].xyz * clip.w - projection[3].xyz * clip.y;
    float3 rowZ = projection[2].xyz * clip.w - projection[3].xyz * clip.z;
    float3 constants = float3(clip.x, clip.y, clip.z) * projection[3].w
                     - float3(projection[0].w, projection[1].w, projection[2].w) * clip.w;
    float3 cofactorX = cross(rowY, rowZ);
    float3 cofactorY = cross(rowZ, rowX);
    float3 cofactorZ = cross(rowX, rowY);
    return (constants.x * cofactorX + constants.y * cofactorY + constants.z * cofactorZ)
           / dot(rowX, cofactorX);
}

Output main(uint vertex : SV_VertexID) {
    Particle record = particles[vertex >> 2];
    uint packedColor = record.fields[0].w;
    float4 color = float4(packedColor & 255u, (packedColor >> 8) & 255u,
                         (packedColor >> 16) & 255u, packedColor >> 24) / 255.0;
    color.rgb = 4 * color.rgb * color.rgb;

    uint high = (vertex >> 1) & 1u;
    uint corner = (vertex & 3u) ^ high;
    uint uvBits = record.fields[2].y ^ corner;
    float2 signs = float2(int2(high, corner & 1u) * 2 - 1);
    float radius = color.a < 1.0 / 255.0 ? 0 : asfloat(record.fields[3].x);
    // This rule implements the uniform, unrotated quad workload.
    float2 cornerOffset = signs;
    float3 center = mul(objectToCamera, float4(asfloat(record.fields[0].xyz), 1));
    float4 clip = mul(projection, float4(center, 1));
    clip.xy += cornerOffset * radius * float2(length(projection[0].xyz), length(projection[1].xyz));

    Output result;
    result.position = clip;
#ifdef RESOURCE_CLIP
    result.clipDistance = dot(clip, clipPlane);
#endif
    result.world = reconstruct(clip);
    result.uv = float2(uvBits >> 1u, (~uvBits) & 1u);
    result.frames = uint2(record.fields[2].x & 65535u, record.fields[2].x >> 16u);
    result.particle = float4(asfloat(record.fields[2].z), asfloat(record.fields[3].z),
                             0, asfloat(record.fields[3].w));
    result.color = color;
    return result;
}
