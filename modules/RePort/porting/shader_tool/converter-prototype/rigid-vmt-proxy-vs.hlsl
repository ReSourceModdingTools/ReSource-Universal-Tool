// Season 3 uses the same packed position encoding for opaque and blended RGDP.
cbuffer Camera : register(b2) {
    row_major float4x4 projection : packoffset(c1);
    row_major float4x4 previousProjection : packoffset(c6);
};
#ifndef PROXY_INSTANCE
cbuffer Model : register(b3) {
    float4 modelRows[6] : packoffset(c0);
};
#endif

void main(
#if PROXY_FLOAT_POSITION
          float3 worldPosition : POSITION,
          uint frame : NORMAL,
          float4 vertexColor : COLOR0,
          float2 uv : TEXCOORD0,
#else
          uint2 packed : POSITION,
#if PROXY_VERTEX_COLOR || PROXY_VERTEX_ALPHA || PROXY_EDGE_NO_MODULATION || PROXY_RIGID_FRESNEL || PROXY_GODRAY
          uint frame : NORMAL,
#endif
#if PROXY_VERTEX_COLOR || PROXY_VERTEX_ALPHA || PROXY_EDGE_COLOR_STREAM
          float4 vertexColor : COLOR0,
#endif
          float2 uv : TEXCOORD0,
#endif
#ifdef PROXY_INSTANCE
          uint4 instance : COLOR1,
#endif
          out centroid float2 texcoord : TEXCOORD0,
#if PROXY_VERTEX_COLOR || PROXY_VERTEX_ALPHA || PROXY_EDGE_COLOR_STREAM
          out centroid float4 modulation : TEXCOORD3,
#endif
#if PROXY_GODRAY
          out centroid float4 positionAndRay : TEXCOORD4,
#else
          out centroid float3 position : TEXCOORD4,
#endif
#if PROXY_EDGE_NO_MODULATION || ((PROXY_GODRAY || PROXY_RIGID_FRESNEL || PROXY_DEPTH_EDGE) && (FRESNEL || FRESNEL2))
          out centroid float3 normal : NORMAL,
#endif
          out centroid float4 previousClip : TEXCOORD6,
          out precise float4 currentClip : SV_Position
#ifdef PROXY_INSTANCE
          , out uint instanceID : SV_InstanceID
#endif
          ) {
#if PROXY_FLOAT_POSITION
    float4 object = float4(worldPosition, 1);
#else
    uint3 quantized = uint3(packed.x & 0x1fffffu,
                            (packed.x >> 21u) | ((packed.y & 1023u) << 11u),
                            packed.y >> 10u);
    float4 object = float4(float3(quantized) / 1024.0 - float3(1024, 1024, 2048), 1);
#endif
#ifdef PROXY_INSTANCE
    instanceID = instance.x;
    float4 modelRows[6] = instanceModels[instanceID].modelRows;
#endif
    texcoord = uv;
#if PROXY_VERTEX_COLOR || PROXY_VERTEX_ALPHA
    modulation = float4(pow(abs(vertexColor.rgb), 2.2), vertexColor.a);
#elif PROXY_EDGE_COLOR_STREAM
    // Retain the physical model stream while the material skips vertex modulation.
    modulation = vertexColor;
#endif
#if PROXY_GODRAY
    float3 position = float3(dot(modelRows[0], object), dot(modelRows[1], object), dot(modelRows[2], object));
#else
    position = float3(dot(modelRows[0], object), dot(modelRows[1], object), dot(modelRows[2], object));
#endif
#if PROXY_GODRAY || PROXY_RIGID_FRESNEL || PROXY_EDGE_NO_MODULATION || (PROXY_DEPTH_EDGE && (FRESNEL || FRESNEL2))
    float lo = int((frame >> 10u) & 511u) - 256;
    float hi = int((frame >> 19u) & 511u) - 256;
    float dominant = (frame & (1u << 28u)) ? -255.0 : 255.0;
    uint axis = (frame >> 29u) & 3u;
    float3 n = axis == 1u ? float3(lo, dominant, hi) :
               axis == 2u ? float3(hi, lo, dominant) : float3(dominant, hi, lo);
    float3 worldNormal = normalize(float3(dot(modelRows[0].xyz, n),
                                          dot(modelRows[1].xyz, n),
                                          dot(modelRows[2].xyz, n)));
#if PROXY_GODRAY
    float ray = saturate((abs(dot(position, worldNormal)) - PROXY_GODRAY_MIN) * PROXY_GODRAY_SCALE);
    positionAndRay = float4(position, ray);
#endif
#if PROXY_EDGE_NO_MODULATION || FRESNEL || FRESNEL2
    normal = worldNormal;
#endif
#endif
    float3 previous = float3(dot(modelRows[3], object), dot(modelRows[4], object), dot(modelRows[5], object));
    currentClip = mul(projection, float4(position, 1));
    previousClip = mul(previousProjection, float4(previous, 1));
}
