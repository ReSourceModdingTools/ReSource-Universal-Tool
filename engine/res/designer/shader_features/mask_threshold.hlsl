// RUT shader designer feature mask_threshold (resource-shader-feature-v1).
void rut_f_mask_threshold(float value, float threshold, float softness, uint invert, out float mask)
{
    mask = smoothstep(threshold - softness, threshold + softness + 1e-5, value);
    mask = invert != 0 ? 1 - mask : mask;
}
