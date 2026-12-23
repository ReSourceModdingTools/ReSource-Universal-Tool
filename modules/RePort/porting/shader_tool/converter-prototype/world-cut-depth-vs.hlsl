cbuffer Camera : register(b2) {
    float4 projection[4] : packoffset(c1);
};
cbuffer Model : register(b3) {
    float4 objectToCameraRelative[3] : packoffset(c0);
};

struct Output {
    float2 uv : TEXCOORD0;
#ifdef RESOURCE_DEPTH_VERTEX_ALPHA
    float4 modulation : TEXCOORD3;
#endif
#ifdef RESOURCE_VSM
    float3 cameraRelative : TEXCOORD4;
#endif
    precise float4 clipPosition : SV_Position;
};

Output main(float3 position : POSITION, uint2 packedUV : TEXCOORD0
#ifdef RESOURCE_DEPTH_VERTEX_ALPHA
            , float4 color : COLOR
#endif
            ) {
    Output output;
#ifdef RESOURCE_DEPTH_VERTEX_ALPHA
    output.modulation = color;
#endif
    output.uv = float2(asint((packedUV >> 3) + 0xf0000000u)) * (1.0 / 16384.0);
    precise float3 cameraRelative;
    [unroll] for (uint row = 0; row < 3; ++row)
        cameraRelative[row] = dot(position, objectToCameraRelative[row].xyz) + objectToCameraRelative[row].w;
#ifdef RESOURCE_VSM
    output.cameraRelative = cameraRelative;
#endif
    precise float4 clipPosition;
    [unroll] for (uint axis = 0; axis < 4; ++axis)
        clipPosition[axis] = dot(cameraRelative, projection[axis].xyz) + projection[axis].w;
    output.clipPosition = clipPosition;
    return output;
}
