// RUT shader designer feature emissive (resource-shader-feature-v1).
void rut_f_emissive(float3 color_in, float mask, float3 color, float intensity, out float3 emissive)
{
    emissive = color_in * color * intensity * mask;
}
