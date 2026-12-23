// RUT shader designer feature remap (resource-shader-feature-v1).
void rut_f_remap(float value_in, float in_min, float in_max, float out_min, float out_max, uint clamp_, out float value)
{
    float t = (value_in - in_min) / (abs(in_max - in_min) > 1e-6 ? in_max - in_min : 1e-6);
    t = clamp_ != 0 ? saturate(t) : t;
    value = lerp(out_min, out_max, t);
}
