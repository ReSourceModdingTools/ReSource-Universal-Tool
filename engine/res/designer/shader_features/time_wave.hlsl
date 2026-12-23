// RUT shader designer feature time_wave (resource-shader-feature-v1).
void rut_f_time_wave(float time, float speed, float phase, float minimum, float maximum, int wave, out float value)
{
    float t = frac(time * speed + phase);
    float w = wave == 0 ? 0.5 + 0.5 * sin(t * 6.28318530718) : wave == 1 ? 1 - abs(t * 2 - 1) : wave == 2 ? step(0.5, t) : t;
    value = lerp(minimum, maximum, w);
}
