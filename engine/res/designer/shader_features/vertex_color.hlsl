// RUT shader designer feature vertex_color (resource-shader-feature-v1).
void rut_f_vertex_color(float4 color_in, float strength, out float4 color, out float3 rgb, out float alpha)
{
    color = lerp(float4(1, 1, 1, 1), color_in, strength);
    rgb = color.rgb;
    alpha = color.a;
}
