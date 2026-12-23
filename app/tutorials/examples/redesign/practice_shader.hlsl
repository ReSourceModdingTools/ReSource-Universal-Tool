// Practice shader for the ReDesign tutorials. Written for RUT; contains no game code or data.
// 5 textures and a small, named material buffer, so every ReDesign control has something to show.
Texture2DArray<float4> albedoTexture : register(t0);
Texture2DArray<float4> normalTexture : register(t1);
Texture2DArray<float4> glossTexture : register(t2);
Texture2DArray<float4> specularTexture : register(t3);
Texture2DArray<float4> aoTexture : register(t4);
SamplerState materialSampler : register(s1);

cbuffer Material : register(b0)
{
    float3 c_albedoTint;
    float c_glossScale;
    float3 c_specularTint;
    float c_normalStrength;
    float3 c_emissiveColor;
    bool c_useAmbientOcclusion;
    float c_opacity;
    float2 c_uvScale;
};

struct Input
{
    float2 uv : TEXCOORD0;
    nointerpolation uint2 frames : TEXCOORD1;
    float4 color : COLOR0;
    float4 particle : TEXCOORD2;
    float3 world : TEXCOORD4;
    float4 position : SV_Position;
};

float4 main(Input input) : SV_Target0
{
    const float3 uv = float3(input.uv * c_uvScale, 0);
    float4 base = albedoTexture.Sample(materialSampler, uv);
    float3 normal = normalTexture.Sample(materialSampler, uv).xyz * 2 - 1;
    normal = normalize(float3(normal.xy * c_normalStrength, max(normal.z, 0.001)));
    const float gloss = saturate(glossTexture.Sample(materialSampler, uv).r * c_glossScale);
    const float3 specular = specularTexture.Sample(materialSampler, uv).rgb * c_specularTint;
    const float ao = c_useAmbientOcclusion ? aoTexture.Sample(materialSampler, uv).r : 1;
    const float3 light = normalize(float3(0.4, 0.5, 0.8));
    const float diffuse = saturate(dot(normal, light));
    const float shine = pow(saturate(dot(normal, normalize(light + float3(0, 0, 1)))), exp2(1 + gloss * 9));
    float3 color = base.rgb * c_albedoTint * input.color.rgb * (0.2 * ao + diffuse) + specular * shine + c_emissiveColor;
    return float4(color, base.a * input.color.a * c_opacity);
}
