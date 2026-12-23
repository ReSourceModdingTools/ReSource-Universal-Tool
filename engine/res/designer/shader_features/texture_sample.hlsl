// RUT shader designer feature texture_sample (resource-shader-feature-v1).
void rut_f_texture_sample(float2 uv, Texture2D<float4> map, SamplerState rut_sampler_, out float4 color, out float3 rgb, out float alpha)
{
    color = map.Sample(rut_sampler_, uv);
    rgb = color.rgb;
    alpha = color.a;
}
