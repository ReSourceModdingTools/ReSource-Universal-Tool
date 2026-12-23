// Locally authored S3 rigid variance shadow-map pixel output.
cbuffer Shadow : register(b1) { float inverseRange : packoffset(c0.x); };

float4 main(centroid float3 camera : TEXCOORD4) : SV_Target0 {
    return float4(saturate(length(camera) * inverseRange), 0, 0, 1);
}
