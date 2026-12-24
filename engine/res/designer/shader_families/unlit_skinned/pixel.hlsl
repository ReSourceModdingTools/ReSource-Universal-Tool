// RUT shader designer family skeleton: S3 skinned unlit (resource-shader-family-v1).
// Includes RUT's verified conversion template unchanged; its entry becomes rut_template_main so the generated entry
// keeps the template's exact input signature, MRT outputs, motion, focus and streaming feedback, and only replaces
// the colour with the designed surface. The family.json defines select the template variant (same flags as
// import_unlit_skn.py); the composer injects the design parameters into the template's reflected b0 buffer.
#define main rut_template_main
#include "../../../../../modules/RePort/porting/shader_tool/converter-prototype/skinned-unlit-ps.hlsl"
#undef main

RUT_SURFACE

Output main(centroid float2 uv : TEXCOORD0,
#ifdef RESOURCE_UNLIT_SCROLL_TINT
            centroid float4 modulation : TEXCOORD3,
#endif
            centroid float3 position : TEXCOORD4,
#ifdef RESOURCE_UNLIT_EMISSIVE_DISTORT
            centroid float3 normal : NORMAL,
#endif
            centroid float4 previous : TEXCOORD6, float4 screen : SV_Position)
{
    Output o = rut_template_main(uv,
#ifdef RESOURCE_UNLIT_SCROLL_TINT
                                 modulation,
#endif
                                 position,
#ifdef RESOURCE_UNLIT_EMISSIVE_DISTORT
                                 normal,
#endif
                                 previous, screen);
    RutSurfaceInput i = rut_default_input();
    i.uv0 = uv;
    i.uv1 = uv;
    i.positionWS = position;
    i.viewWS = -normalize(position);
    rut_derivative_frame(i);
#ifdef RESOURCE_UNLIT_EMISSIVE_DISTORT
    i.normalWS = normalize(normal);
#endif
#ifdef RESOURCE_UNLIT_SCROLL_TINT
    i.vertexColor = modulation;
#endif
#if defined(RESOURCE_UNLIT_SCROLL_TINT) || defined(RESOURCE_UNLIT_EMISSIVE_DISTORT)
    i.time = time;
#endif
    RutSurface s = rut_surface(i);
    float3 color = s.albedo * s.ao + s.emissive;
    o.color = float4(desaturate != 0 ? dot(color, float3(.2126, .7152, .0722)).xxx : color, 1);
    return o;
}
