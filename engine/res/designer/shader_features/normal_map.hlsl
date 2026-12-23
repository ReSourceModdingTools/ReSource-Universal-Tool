// RUT shader designer feature normal_map (resource-shader-feature-v1).
void rut_f_normal_map(float2 uv, float strength, Texture2D<float4> map, SamplerState rut_sampler_, out float3 normal)
{
    float2 xy = (map.Sample(rut_sampler_, uv).xy * 2 - 1) * strength;
    normal = normalize(float3(xy, sqrt(saturate(1 - dot(xy, xy)))));
}
