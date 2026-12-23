// RUT shader designer feature mix (resource-shader-feature-v1).
void rut_f_mix(float4 a, float4 b, float t, out float4 color, out float3 rgb, out float value)
{
    color = lerp(a, b, t);
    rgb = color.rgb;
    value = color.x;
}
