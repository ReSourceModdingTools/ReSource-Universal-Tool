// RUT shader designer feature uv_scroll (resource-shader-feature-v1).
void rut_f_uv_scroll(float2 uv_in, float time, float2 speed, out float2 uv)
{
    uv = uv_in + speed * time;
}
