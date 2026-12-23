// RUT shader designer feature surface_values (resource-shader-feature-v1).
void rut_f_surface_values(float gloss_in, float3 specular_in, float ao_in, float opacity_in, out float gloss, out float3 specular, out float ao, out float opacity)
{
    gloss = gloss_in;
    specular = specular_in;
    ao = ao_in;
    opacity = opacity_in;
}
