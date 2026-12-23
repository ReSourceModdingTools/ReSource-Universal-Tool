// RUT shader designer feature mask_gradient (resource-shader-feature-v1).
void rut_f_mask_gradient(float2 uv, float2 direction, float start, float end, out float mask)
{
    float d = dot(uv, normalize(direction + 1e-6));
    mask = saturate((d - start) / max(end - start, 1e-5));
}
