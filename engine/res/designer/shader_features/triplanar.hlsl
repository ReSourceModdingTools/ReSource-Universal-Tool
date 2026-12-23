// RUT shader designer feature triplanar (resource-shader-feature-v1).
void rut_f_triplanar(float3 position, float3 normal, float scale, float sharpness, Texture2D<float4> map, SamplerState rut_sampler_, out float4 color, out float3 rgb)
{
    float3 w = pow(abs(normal), sharpness);
    w /= max(w.x + w.y + w.z, 1e-5);
    float3 p = position * scale;
    color = map.Sample(rut_sampler_, p.yz) * w.x + map.Sample(rut_sampler_, p.xz) * w.y + map.Sample(rut_sampler_, p.xy) * w.z;
    rgb = color.rgb;
}
