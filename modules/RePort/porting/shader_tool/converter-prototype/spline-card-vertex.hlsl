// Expand renderer-provided Season 3 spline nodes into a textured ribbon.
cbuffer Material : register(b0) {
    float alphaAtEnd : packoffset(c0.x);
    float sizeAtEnd : packoffset(c0.y);
#ifdef RESOURCE_SPLINE_FOG
    float fogScale : packoffset(c1.z);
    float fogColorScale : packoffset(c1.w);
#endif
}
cbuffer ParticleDraw : register(b1) {
    float3 lineOrigin : packoffset(c2);
    uint branchFlags : packoffset(c2.w);
    float3 lineDirection : packoffset(c3);
}
cbuffer Camera : register(b2) {
    float3 cameraOrigin : packoffset(c0.y);
    row_major float4x4 cameraToClip : packoffset(c1);
#ifdef RESOURCE_SPLINE_MOTION
    row_major float4x4 previousCameraToClip : packoffset(c6);
#endif
#ifdef RESOURCE_SPLINE_FOG
    float4 fogDensity : packoffset(c11);
    float4 fogBase : packoffset(c12);
    float4 fogDirectional : packoffset(c13);
    float4 fogDirection : packoffset(c14);
    float4 fogHeight : packoffset(c15);
#endif
#ifdef RESOURCE_SPLINE_SCREEN
    float2 viewportBias : packoffset(c42.z);
    float2 viewportScale : packoffset(c43);
#endif
}
cbuffer Model : register(b3) {
    row_major float3x4 objectToCamera : packoffset(c0);
#ifdef RESOURCE_SPLINE_MOTION
    row_major float3x4 previousObjectToCamera : packoffset(c3);
#endif
}

struct SplineNode {
    float4 pointAndWidth;
    float3 facing;
    uint packedColor;
    uint frame;
    uint uvMode;
    uint2 padding;
};

StructuredBuffer<SplineNode> nodes : register(t63);

struct Outputs {
    float2 uv : TEXCOORD0;
    nointerpolation uint2 frames : TEXCOORD1;
    float4 color : COLOR0;
    float4 fade : TEXCOORD2;
#ifdef RESOURCE_SPLINE_FOG
    float4 fog : TEXCOORD3;
#endif
#ifdef RESOURCE_SPLINE_MOTION
    float4 previousClip : TEXCOORD4;
#endif
    precise float4 position : SV_Position;
};

float spacing(float4 difference) {
    return 0.001 + exp2(0.25 * log2(dot(difference, difference)));
}

float4 decodeColor(uint packed) {
    float4 tint = float4((packed >> uint4(0, 8, 16, 24)) & 255u) / 255.0;
    tint.rgb = 4.0 * (tint.rgb * tint.rgb);
    return tint;
}

#ifdef RESOURCE_SPLINE_FOG
float4 vertexFog(float3 relative) {
    float distanceSquared = dot(relative, relative);
    float distanceLimit = max(0.00001, fogBase.w + sqrt(distanceSquared));
    float3 direction = relative * rsqrt(distanceSquared);
    float vertexHeight = cameraOrigin.z + relative.z;
    float bottom = min(cameraOrigin.z, vertexHeight);
    float height = max(cameraOrigin.z, vertexHeight) - bottom;
    float2 ramps = saturate((fogHeight.xy - bottom) * rcp(max(0.00001, height)));
    float lowerDistance = ramps.x * distanceLimit;
    float rampDistance = mad(distanceLimit, ramps.y, -lowerDistance);
    float upperDistance = mad(-distanceLimit, ramps.y, distanceLimit);
    float2 coverage = saturate(float2(bottom - fogHeight.x, height) * fogHeight.z) * fogDensity.z;
    float atRampStart = fogDensity.x + coverage.x;
    float averageDensity = mad((coverage.y / distanceLimit) * rampDistance, 0.5, atRampStart);
    float opticalDepth = mad(averageDensity, rampDistance,
                             mad(fogDensity.x, lowerDistance, fogDensity.y * upperDistance));
    float intensity = fogDensity.w * (1.0 - exp2(-opticalDepth));
    float directional = saturate((-fogDirectional.w - dot(fogDirection.xyz, -direction)) * fogDirection.w);
    float3 color = mad(fogDirectional.xyz, directional * directional, fogBase.rgb);
    return float4(fogColorScale * color, fogScale * intensity);
}
#endif

Outputs main(float3 curve : POSITION, uint2 fade : TEXCOORD0) {
    uint packed = asuint(curve.z);
    uint index = packed & 0xffffffu;
    float across = float(packed >> 24) * 0.5;
    float t = curve.x;
    SplineNode start = nodes[index];
    SplineNode end = nodes[index + 1];

    float4 left = start.pointAndWidth - nodes[index - 1].pointAndWidth;
    float4 segment = end.pointAndWidth - start.pointAndWidth;
    float4 right = nodes[index + 2].pointAndWidth - end.pointAndWidth;
    float dt0 = spacing(left), dt1 = spacing(segment), dt2 = spacing(right);
    float4 m0 = dt1 * (left / dt0 - (left + segment) / (dt0 + dt1)) + segment;
    float4 m1 = dt1 * (right / dt2 - (segment + right) / (dt1 + dt2)) + segment;
    float4 quadratic = 3.0 * segment - 2.0 * m0 - m1;
    float4 cubic = -2.0 * segment + m0 + m1;
    float4 center = start.pointAndWidth + t * (m0 + t * (quadratic + t * cubic));

    uint facingMode = branchFlags & 7u;
    float3 tangent = m0.xyz + t * (2.0 * quadratic.xyz + (3.0 * t) * cubic.xyz);
    float3 view = float3(0.0, 0.0, 1.0);
    if (facingMode == 0u) {
        view = center.xyz - cameraOrigin;
    } else if (facingMode == 3u) {
        view = lerp(start.facing, end.facing, t);
    } else if (facingMode == 4u) {
        view = lineOrigin + dot(center.xyz - lineOrigin, lineDirection) * lineDirection - cameraOrigin;
        tangent = lineDirection;
    }
    float3 side = cross(view, tangent);
    float sideLength2 = dot(side, side);
    float viewLength2 = dot(view, view);
    float3 offsetDirection = (branchFlags & 8u) != 0
        ? side / sqrt(viewLength2 * dot(tangent, tangent))
        : side * rsqrt(sideLength2);
    float scale = 1.0 + t * (sizeAtEnd - 1.0);
    float rawAcross = across - 0.5;
    float offset = scale * center.w * rawAcross;

    if ((branchFlags & 16u) != 0 && facingMode == 0u) {
        float3 curvature = 2.0 * quadratic.xyz + (6.0 * t) * cubic.xyz;
        float limit = 0.925 * (sideLength2 / (viewLength2 * dot(offsetDirection, curvature)));
        if (offset / limit > 1.0) {
            across = rawAcross * (limit / offset) + 0.5;
            offset = limit;
        }
    }

    Outputs result;
    float3 vertex = center.xyz + offsetDirection * offset;
    float3 relative = mul(objectToCamera, float4(vertex, 1.0));
    result.position = mul(cameraToClip, float4(relative, 1.0));
#ifdef RESOURCE_SPLINE_MOTION
    float3 previous = mul(previousObjectToCamera, float4(vertex, 1.0));
    result.previousClip = mul(previousCameraToClip, float4(previous, 1.0));
#endif
    result.uv = float2((start.uvMode & 2u) != 0 ? across : 1.0 - across,
                       (start.uvMode & 1u) != 0 ? 1.0 - curve.y : curve.y);
    result.frames = start.frame.xx;
    result.color = lerp(decodeColor(start.packedColor), decodeColor(end.packedColor), t);
    result.color.a *= 1.0 + t * (alphaAtEnd - 1.0);
    result.fade = float4(0.0, f16tof32(fade.x), 0.0, f16tof32(fade.y));
#ifdef RESOURCE_SPLINE_DEPTH
    result.fade.z = result.position.w;
#endif
#ifdef RESOURCE_SPLINE_SCREEN
    // Refraction reads the picture behind the ribbon: screen position instead of the size fade.
    float screenW = 2.0 * result.position.w;
    float2 adjusted = result.position.xy * float2(1.0, -1.0) + result.position.w;
    result.fade = float4(adjusted * viewportScale + viewportBias * screenW, screenW, 0.0);
#endif
#ifdef RESOURCE_SPLINE_FOG
    result.fog = vertexFog(relative);
#endif
    return result;
}
