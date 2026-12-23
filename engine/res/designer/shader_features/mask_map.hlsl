// RUT shader designer feature mask_map (resource-shader-feature-v1).
void rut_f_mask_map(float2 uv, int channel, Texture2D<float4> map, SamplerState rut_sampler_, out float mask)
{
    float4 c = map.Sample(rut_sampler_, uv);
    mask = channel == 0 ? c.r : channel == 1 ? c.g : channel == 2 ? c.b : c.a;
}
