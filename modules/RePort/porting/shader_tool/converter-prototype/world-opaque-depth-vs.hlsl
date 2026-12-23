// Original opaque world depth adapter using the existing S3 world frame ABI.
cbuffer Camera : register(b2) { float4 projection[4] : packoffset(c1); };
cbuffer Model : register(b3) { float4 transform[3] : packoffset(c0); };
void main(float3 position : POSITION,
#ifdef RESOURCE_VSM
          out float3 cameraRelative : TEXCOORD4,
#endif
          out precise float4 clipPosition : SV_Position) {
    precise float3 cameraPoint;
    [unroll] for (uint row=0; row<3; ++row)
        cameraPoint[row] = dot(position, transform[row].xyz) + transform[row].w;
#ifdef RESOURCE_VSM
    cameraRelative = cameraPoint;
#endif
    [unroll] for (uint axis=0; axis<4; ++axis)
        clipPosition[axis] = dot(cameraPoint, projection[axis].xyz) + projection[axis].w;
}
