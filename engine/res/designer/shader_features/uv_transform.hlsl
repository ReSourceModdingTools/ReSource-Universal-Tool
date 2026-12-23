// RUT shader designer feature uv_transform (resource-shader-feature-v1).
void rut_f_uv_transform(float2 uv_in, float2 scale, float2 offset, float rotation, float2 pivot, out float2 uv)
{
    float s, c;
    sincos(radians(rotation), s, c);
    float2 p = (uv_in - pivot) * scale;
    uv = float2(p.x * c - p.y * s, p.x * s + p.y * c) + pivot + offset;
}
