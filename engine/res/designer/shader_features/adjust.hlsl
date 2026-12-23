// RUT shader designer feature adjust (resource-shader-feature-v1).
void rut_f_adjust(float3 color_in, float brightness, float contrast, float saturation, out float3 color)
{
    float3 c = (color_in - 0.5) * contrast + 0.5 + brightness;
    float l = dot(c, float3(0.2126, 0.7152, 0.0722));
    color = lerp(l.xxx, c, saturation);
}
