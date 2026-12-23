// RUT shader designer feature normal_blend (resource-shader-feature-v1).
void rut_f_normal_blend(float3 base, float3 detail, float strength, out float3 normal)
{
    float3 d = normalize(lerp(float3(0, 0, 1), detail, strength));
    float3 t = base + float3(0, 0, 1);
    float3 u = d * float3(-1, -1, 1);
    normal = normalize(t * dot(t, u) / max(t.z, 1e-5) - u);
}
