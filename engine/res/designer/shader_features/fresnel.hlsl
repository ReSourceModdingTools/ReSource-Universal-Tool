// RUT shader designer feature fresnel (resource-shader-feature-v1).
void rut_f_fresnel(float3 normal, float3 view, float power, float bias, float scale, out float value)
{
    value = saturate(bias + scale * pow(1 - saturate(dot(normalize(normal), normalize(view))), power));
}
