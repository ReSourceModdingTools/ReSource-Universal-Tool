// RUT shader designer feature detail (resource-shader-feature-v1).
void rut_f_detail(float2 uv, float3 color_in, float2 scale, float strength, Texture2D<float4> map, SamplerState rut_sampler_, out float3 color)
{
    float3 d = map.Sample(rut_sampler_, uv * scale).rgb;
    color = lerp(color_in, saturate(color_in * d * 2), strength);
}
