// Original tutorial shader for ReSource Universal Tool. Written for the Buffers tutorials; no game content.
// Every field below becomes one row in the Buffers module.
cbuffer CBufUberStatic : register(b0)
{
    float3 albedo_tint;    // colour that multiplies the surface
    float gloss;          // 0 rough, 1 mirror like
    float3 emissive_color; // light the surface gives off
    float emissive_scale;  // strength of that light
    float2 uv_tiling;      // how often the pattern repeats
    float2 uv_offset;      // how far the pattern is moved
    bool use_stripes;      // pattern on or off
    float3 stripe_weights; // how much each axis adds to the stripes
};
float4 main(float2 uv : TEXCOORD0) : SV_Target
{
    float2 p = uv * uv_tiling + uv_offset;
    float stripes = use_stripes ? frac(dot(float3(p, 1), stripe_weights)) : 1;
    return float4(albedo_tint * stripes * (.5 + .5 * gloss) + emissive_color * emissive_scale, 1);
}
