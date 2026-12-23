// RUT shader designer feature color (resource-shader-feature-v1).
void rut_f_color(float4 value, out float4 color, out float3 rgb)
{
    color = value;
    rgb = value.rgb;
}
