// RUT shader designer feature tint (resource-shader-feature-v1).
void rut_f_tint(float3 color_in, float3 tint, float strength, out float3 color)
{
    color = color_in * lerp(float3(1, 1, 1), tint, strength);
}
