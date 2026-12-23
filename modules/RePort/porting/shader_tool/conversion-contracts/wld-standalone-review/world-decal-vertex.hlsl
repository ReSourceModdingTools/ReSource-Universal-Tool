// Season 3 uninstanced world decal interface, with unsigned lightmap coordinates.
// Every layer/tint/alpha variant reads the vertex color stream and passes it on as modulation.
#if defined(RESOURCE_WLD_LAYERED) || defined(RESOURCE_WLD_ALPHA_LAYER) || defined(RESOURCE_WLD_VERTEX_ALPHA) \
    || defined(RESOURCE_WLD_VERTEX_TINT)
#define RESOURCE_WLD_VERTEX_COLOR 1
#endif
cbuffer Camera : register(b2) {
    float4 cameraPadding0;
    float4 currentProjection[4];
    float4 cameraPadding1;
    float4 previousProjection[4];
};

cbuffer Model : register(b3) {
    float4 currentTransform[3];
    float4 previousTransform[3];
};

struct Vertex {
    float3 position : POSITION;
#if defined(RESOURCE_WLD_OPAQUE) || defined(RESOURCE_WLD_PACKED)
    uint normal : NORMAL;
#ifdef RESOURCE_WLD_VERTEX_COLOR
    float4 color : COLOR;
#endif
    uint2 uv : TEXCOORD0;
    uint2 lightmapUV : TEXCOORD1;
#else
    float3 normal : NORMAL;
    float4 color : COLOR;
    float2 uv : TEXCOORD0;
    uint2 lightmapUV : TEXCOORD1;
    float4 tangent : TANGENT;
#endif
};

struct Raster {
    float2 uv : TEXCOORD0;
    float2 lightmapUV : TEXCOORD5;
#if !defined(RESOURCE_WLD_OPAQUE) || defined(RESOURCE_WLD_VERTEX_COLOR)
    float4 modulation : TEXCOORD3;
#endif
    float3 world : TEXCOORD4;
    float3 normal : NORMAL;
    float3 tangent : TANGENT;
    float3 binormal : BINORMAL;
    float4 previousPosition : TEXCOORD6;
    nointerpolation uint cubemap : CUBEMAP_ID;
    precise float4 clipPosition : SV_Position;
};

float3 transformPoint(float3 position, float4 rows[3]) {
    return float3(dot(position, rows[0].xyz), dot(position, rows[1].xyz), dot(position, rows[2].xyz))
        + float3(rows[0].w, rows[1].w, rows[2].w);
}

float3 transformDirection(float3 direction, float4 rows[3]) {
    return float3(dot(direction, rows[0].xyz), dot(direction, rows[1].xyz), dot(direction, rows[2].xyz));
}

float4 project(float3 position, float4 rows[4]) {
    return float4(dot(position, rows[0].xyz), dot(position, rows[1].xyz),
                  dot(position, rows[2].xyz), dot(position, rows[3].xyz))
        + float4(rows[0].w, rows[1].w, rows[2].w, rows[3].w);
}

Raster main(Vertex input) {
    Raster output;
#if defined(RESOURCE_WLD_OPAQUE) || defined(RESOURCE_WLD_PACKED)
#ifdef RESOURCE_WLD_VERTEX_COLOR
    output.modulation = float4(pow(abs(input.color.rgb), 2.2), input.color.a);
#elif !defined(RESOURCE_WLD_OPAQUE)
    output.modulation = 1;
#endif
    output.uv = float2(asint((input.uv >> 3) + 0xf0000000u)) * (1.0 / 16384.0);
    float2 secondary = float2((input.normal >> uint2(10, 19)) & 511u) - 256;
    float dominant = (input.normal & (1u << 28)) ? -255 : 255;
    float3 normal = float3(secondary.x, dominant, secondary.y)
                    * rsqrt(mad(secondary.x, secondary.x, mad(secondary.y, secondary.y, 65025)));
    uint normalAxis = (input.normal >> 29) & 3u;
    normal = normalAxis == 1 ? normal : normalAxis == 2 ? normal.zxy : normal.yzx;
    float reciprocal = rcp(1 + normal.z);
    float offset = -normal.x * reciprocal;
    float crossTerm = normal.y * offset;
    bool nearPole = normal.z < -0.9999;
    float3 basisX = nearPole ? float3(0,-1,0) : float3(mad(offset, normal.x, 1), crossTerm, -normal.x);
    float3 basisY = nearPole ? float3(-1,0,0) : float3(crossTerm, mad(-reciprocal, normal.y * normal.y, 1), -normal.y);
    float angleSine, angleCosine;
    sincos(float(input.normal & 1023u) * asfloat(0x3bc9422cu), angleSine, angleCosine);
    float3 tangent = mad(angleCosine, basisX, angleSine * basisY);
    output.normal = normalize(transformDirection(normal, currentTransform));
    output.tangent = normalize(transformDirection(tangent, currentTransform));
    output.binormal = normalize(cross(output.normal, output.tangent) * ((input.normal >> 31) ? -1 : 1));
    output.cubemap = ((input.uv.y & 7u) << 3) | (input.uv.x & 7u);
#else
    output.uv = input.uv;
    output.modulation = float4(pow(abs(input.color.rgb), 2.2), input.color.a);
    output.normal = normalize(transformDirection(input.normal, currentTransform));
    output.tangent = normalize(transformDirection(input.tangent.xyz, currentTransform));
    output.binormal = normalize(cross(output.normal, output.tangent) * input.tangent.w);
    output.cubemap = 0;
#endif
    output.lightmapUV = float2(input.lightmapUV) * (1.0 / 64.0);
    output.world = transformPoint(input.position, currentTransform);
    output.previousPosition = project(transformPoint(input.position, previousTransform), previousProjection);
    output.clipPosition = project(output.world, currentProjection);
    return output;
}
