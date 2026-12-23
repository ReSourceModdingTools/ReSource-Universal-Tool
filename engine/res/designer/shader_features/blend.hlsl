// RUT shader designer feature blend (resource-shader-feature-v1).
void rut_f_blend(float4 base, float4 layer, float amount, int blend, float opacity, out float4 color, out float3 rgb)
{
    color = lerp(base, rut_blend_by_index(blend, base, layer), saturate(amount * opacity));
    rgb = color.rgb;
}
