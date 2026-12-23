// Experimental authored RGDP color stage.
Texture2D<float4> albedoMap : register(t0);
Texture2D<float4> uiOpacityMap : register(t13);
Texture2D<float4> normalMap : register(t1);
Texture2D<float4> glossMap : register(t2);
Texture2D<float4> specularMap : register(t3);
#ifdef RESOURCE_COLOR_FLOW
Texture2D<float4> flowMap : register(t9);
#endif
#ifdef RESOURCE_COLOR_DETAIL_NORMAL
Texture2D<float4> detailNormalMap : register(t8);
#endif
#ifdef RESOURCE_COLOR_LAYERED
Texture2D<float4> layerMaskMap : register(t9);
Texture2D<float4> albedo2Map : register(t10);
Texture2D<float4> normal2Map : register(t11);
Texture2D<float4> gloss2Map : register(t12);
Texture2D<float4> specular2Map : register(t13);
#endif
#if defined(RESOURCE_SKIN_COLOR) || defined(RESOURCE_COLOR_EMISSIVE)
Texture2D<float4> emissiveMap : register(t4);
#endif
#if defined(RESOURCE_SKIN_COLOR) || defined(RESOURCE_COLOR_AO_CAVITY) || defined(RESOURCE_RIGID_AO_CAVITY) || defined(RESOURCE_COLOR_AO)
Texture2D<float4> aoMap : register(t5);
#endif
#if defined(RESOURCE_SKIN_COLOR) || defined(RESOURCE_COLOR_AO_CAVITY) || defined(RESOURCE_RIGID_AO_CAVITY) || defined(RESOURCE_COLOR_CAVITY)
Texture2D<float4> cavityMap : register(t6);
#endif
#ifdef RESOURCE_COLOR_OPACITY_CUT
Texture2D<float4> opacityMap : register(t7);
#endif
#ifdef RESOURCE_EMISSIVE_MULTIPLY
Texture2D<float4> emissiveMultiplyMap : register(t10);
#endif
TextureCubeArray<float4> environment : register(t40);
StructuredBuffer<float> cubeScale : register(t72);
Texture2D<float> cascadeAtlas : register(t43);
Texture2D<float2> momentsAtlas : register(t44);
struct HardwareLight { float4 fields[8]; };
StructuredBuffer<HardwareLight> localLights : register(t62);
Texture2D<float4> cloudMask : register(t45);
Texture2D<float> staticAtlas : register(t46);
SamplerComparisonState compareDepthSampler : register(s0);
SamplerState environmentSampler : register(s1);
SamplerState materialSampler : register(s2);
cbuffer Material : register(b0) {
#ifdef RESOURCE_COMPATIBLE_MODEL
    float fogColorFactor : packoffset(c2.w);
    float opacity : packoffset(c9.x);
#endif
#if defined(RESOURCE_COLOR_DETAIL_NORMAL) || defined(RESOURCE_COLOR_FLOW)
    float2 detailUvX : packoffset(c0.x);
    float2 detailUvY : packoffset(c0.z);
    float2 detailUvTranslate : packoffset(c1.x);
#endif
#ifdef RESOURCE_COLOR_LAYERED
    float layerBlendRamp : packoffset(c1.z);
#endif
#ifdef RESOURCE_EMISSIVE_MULTIPLY
    float2 emissiveUvX : packoffset(c0.x);
    float2 emissiveUvY : packoffset(c0.z);
    float2 emissiveScroll : packoffset(c1.x);
#endif
#ifdef RESOURCE_EMISSIVE_SCREEN_EDGE
    float3 emissiveEdge : packoffset(c8.y);
#endif
#if defined(RESOURCE_COLOR_ALBEDO_CUT) || defined(RESOURCE_COLOR_OPACITY_CUT) || defined(RESOURCE_COLOR_VERTEX_ALPHA_CUT)
    float alphaCutoff : packoffset(c11.w);
#endif
#ifdef RESOURCE_COLOR_FLOW
    float2 flowUvX : packoffset(c3.x);
    float2 flowUvY : packoffset(c3.z);
    float2 flowScroll : packoffset(c4.x);
    float2 flowIntensity : packoffset(c7.x);
#endif
    float uiOpacity : packoffset(c9.x);
    float uiFogFactor : packoffset(c2.w);
    float shadowBias : packoffset(c12.y);
    float staticBias : packoffset(c12.z);
    uint responsive : packoffset(c13.w);
    float3 tint : packoffset(c22.y);
#if defined(RESOURCE_SKIN_COLOR) || defined(RESOURCE_COLOR_EMISSIVE)
    float3 emissiveTint : packoffset(c23.y);
#endif
};
cbuffer Draw : register(b1) {
    float desaturate : packoffset(c0.w);
    float nearDepthEnd : packoffset(c1.x);
    float4 dofWeights : packoffset(c2);
    uint materialId : packoffset(c3.x);
};
cbuffer Camera : register(b2) {
#if defined(RESOURCE_EMISSIVE_MULTIPLY) || defined(RESOURCE_COLOR_FLOW)
    float time : packoffset(c0.x);
#endif
    float3 cameraOrigin : packoffset(c0.y);
    float4 fogDensity : packoffset(c11);
    float4 fogBase : packoffset(c12);
    float4 fogDirectional : packoffset(c13);
    float4 fogOrientation : packoffset(c14);
    float4 fogBounds : packoffset(c15);
    float3 skyColor : packoffset(c16);
    float environmentScale : packoffset(c17.x);
    float3 sunColor : packoffset(c17.y);
    float3 sunDirection : packoffset(c18);
    float minimumVariance : packoffset(c18.w);
    float4 shadowOrigin : packoffset(c19);
    float4 shadowAxisX : packoffset(c20);
    float4 shadowAxisY : packoffset(c21);
    float4 shadowAxisZ : packoffset(c22);
    float4 cascadeScale : packoffset(c23);
    float4 cascadeBias : packoffset(c24);
    float4 atlasBase : packoffset(c25);
    float4 atlasScale : packoffset(c26);
    float4 atlasBias : packoffset(c27);
    float4 fourthCascade : packoffset(c28);
    float4 fourthDepth : packoffset(c29);
    float4 fourthAtlas : packoffset(c30);
    float3 localCascadeDirection : packoffset(c31);
    float staticDepthUnit : packoffset(c31.w);
    float4 localHorizontal : packoffset(c32);
    float4 localVertical : packoffset(c33);
    float2 localNearFar : packoffset(c34);
    float4 staticCoordinates : packoffset(c35);
    float4 staticDepth : packoffset(c36);
    float lightingLimit : packoffset(c37.y);
    float2 inverseTargetSize : packoffset(c38.z);
    float4 cloudX : packoffset(c39);
    float4 cloudYZ : packoffset(c40);
    float zNear : packoffset(c41.z);
    float viewportDepthMin : packoffset(c42.x);
    float2 inverseViewportScale : packoffset(c43.z);
    uint separateAmbient : packoffset(c45.x);
};
#ifdef RESOURCE_INSTANCED
static float3 entityColor;
static uint probe;
static float4 ambientR, ambientG, ambientB;
static float3 skyDirection;
static float bakedSunVisibility;
static uint4 selectedLights;
void selectModel(uint instanceID) {
    ModelInstance model = instanceModels[instanceID];
    entityColor = model.diffuseModulation.rgb;
    probe = asuint(model.cubemapID);
    ambientR = model.ambientSH[0];
    ambientG = model.ambientSH[1];
    ambientB = model.ambientSH[2];
    skyDirection = model.skyDirSunVis.xyz;
    bakedSunVisibility = model.skyDirSunVis.w;
    selectedLights = model.packedLightData;
}
#else
cbuffer Model : register(b3) {
#if defined(RESOURCE_TF_ENTITY_EMISSIVE) || defined(RESOURCE_TF_ENTITY_DIFFUSE)
    float3 entityColor : packoffset(c6);
#endif
    uint probe : packoffset(c7.x);
    float4 ambientR : packoffset(c8);
    float4 ambientG : packoffset(c9);
    float4 ambientB : packoffset(c10);
    float3 skyDirection : packoffset(c11);
    float bakedSunVisibility : packoffset(c11.w);
    uint4 selectedLights : packoffset(c12);
};
#endif

struct Input {
    centroid float2 uv : TEXCOORD0;
#if defined(RESOURCE_VERTEX_COLOR_AO) || defined(RESOURCE_VERTEX_COLOR_TINT) || defined(RESOURCE_VERTEX_COLOR_ALPHA) || defined(RESOURCE_COLOR_LAYERED)
    centroid float4 modulation : TEXCOORD3;
#endif
    centroid float3 relativeWorld : TEXCOORD4;
    centroid float3 normal : NORMAL;
    centroid float3 tangent : TANGENT;
    centroid float3 bitangent : BINORMAL;
    centroid float4 previousClip : TEXCOORD6;
    float4 position : SV_Position;
#ifdef RESOURCE_INSTANCED
    nointerpolation uint instanceID : SV_InstanceID;
#endif
};
struct Output {
    float4 color : SV_Target0;
    float4 motion : SV_Target1;
    float4 focus : SV_Target2;
    uint feedback : SV_Target3;
    float4 ambient : SV_Target4;
};
static const float3 luminance = float3(0.2126, 0.7152, 0.0722);

float pcf(Texture2D<float> image, float2 uv, float z) {
    float corners = dot(float4(image.SampleCmpLevelZero(compareDepthSampler, uv, z, int2(1,1)),
                              image.SampleCmpLevelZero(compareDepthSampler, uv, z, int2(-1,1)),
                              image.SampleCmpLevelZero(compareDepthSampler, uv, z, int2(1,-1)),
                              image.SampleCmpLevelZero(compareDepthSampler, uv, z, int2(-1,-1))), 0.0625);
    float sides = dot(float4(image.SampleCmpLevelZero(compareDepthSampler, uv, z, int2(1,0)),
                            image.SampleCmpLevelZero(compareDepthSampler, uv, z, int2(-1,0)),
                            image.SampleCmpLevelZero(compareDepthSampler, uv, z, int2(0,-1)),
                            image.SampleCmpLevelZero(compareDepthSampler, uv, z, int2(0,1))), 0.125);
    return image.SampleCmpLevelZero(compareDepthSampler, uv, z) * 0.25 + (corners + sides);
}

float cascadeWeight(float2 coord) {
    float2 weights = saturate(abs(coord) * shadowAxisY.w + shadowAxisZ.w);
    return weights.x * weights.y;
}

float sunVisibility(float3 world, float3 geometricNormal) {
    if (asuint(shadowOrigin.w) == 0)
        return bakedSunVisibility;
    float3 shifted = world + shadowBias * geometricNormal;
    float3 coordinates = shadowOrigin.xyz + shifted.x * shadowAxisX.xyz
                       + shifted.y * shadowAxisY.xyz + shifted.z * shadowAxisZ.xyz;
    float2 nearCoord = coordinates.xy;
    float4 outer = nearCoord.xyxy * cascadeScale + cascadeBias;
    float2 staticCoord = nearCoord * staticCoordinates.xy + staticCoordinates.zw;
    float4 weights = float4(cascadeWeight(nearCoord), cascadeWeight(outer.xy),
                            cascadeWeight(outer.zw), cascadeWeight(staticCoord));
    float2 nearAtlasUv = nearCoord * atlasBase.xy + atlasBase.zw;
    float4 outerAtlasUv = outer * atlasScale + atlasBias;
    float staticZ = dot(shifted, staticDepth.xyz) + (staticBias * staticDepthUnit + staticDepth.w);
    float staticVisibility = pcf(staticAtlas, staticCoord * 0.5 + 0.5, staticZ);
    float weight, primary, fallback = bakedSunVisibility;
    if (weights.x > 0) {
        weight = weights.x;
        primary = pcf(cascadeAtlas, nearAtlasUv, coordinates.z);
        if (weight < 1 && cascadeScale.x != 0)
            fallback = pcf(cascadeAtlas, outerAtlasUv.xy, coordinates.z);
    } else if (weights.y > 0) {
        weight = weights.y;
        primary = pcf(cascadeAtlas, outerAtlasUv.xy, coordinates.z);
        if (weight < 1 && cascadeScale.x != 0)
            fallback = pcf(cascadeAtlas, outerAtlasUv.zw, coordinates.z);
    } else if (weights.z > 0) {
        weight = weights.z;
        primary = pcf(cascadeAtlas, outerAtlasUv.zw, coordinates.z);
        if (weight < 1 && staticCoordinates.x != 0)
            fallback = staticVisibility;
    } else {
        weight = weights.w;
        primary = weight > 0 ? staticVisibility : pcf(cascadeAtlas, float2(0, 0), coordinates.z);
    }
    float visibility = fallback + weight * (primary - fallback);
    float2 fourth = nearCoord * fourthCascade.xy + fourthCascade.zw;
    if (all(abs(fourth) <= 1) && asint(shadowAxisX.w) == 1) {
        float fourthZ = dot(shifted, fourthDepth.xyz) + fourthDepth.w;
        visibility = min(visibility, pcf(cascadeAtlas, fourth * fourthAtlas.xy + fourthAtlas.zw, fourthZ));
    }
    return visibility;
}

float3 lightColor(float3 lightDirection, float3 specularDirection, float3 radiance,
                  float visibility, float specularStrength, float3 n,
                  float3 view, float roughness, float3 specular, float3 albedo, float cavity) {
    float nl = saturate(dot(n, lightDirection));
    if (nl * visibility == 0)
        return 0;
#ifdef RESOURCE_TF2_UBER_BRDF
    // Measured TF2 Uber response. In particular its grazing masking floor is
    // 0.125, not the unrelated response's 0.00125. Keep native S3 light inputs.
    float nv = saturate(dot(n, view));
    float diffuseEdge = 1 - nl * (1 - 0.5 * nv);
    float diffuse = lerp(nl, 0.85 * (1 - diffuseEdge * diffuseEdge), roughness);
    float3 halfVector = normalize(specularDirection + view);
    float nh = saturate(dot(n, halfVector));
    float grazing = 1 - saturate(dot(specularDirection, halfVector));
    float grazing2 = grazing * grazing;
    float3 fresnel = lerp(specular, 1.0, grazing2 * grazing2 * grazing);
    float rough2 = roughness * roughness;
    float rough4 = rough2 * rough2;
    float distribution = 1 + (rough4 - 1) * nh * nh;
    float ns = saturate(dot(n, specularDirection));
    float cosineProduct = 2 * ns * nv;
    float masking = max(0.125, cosineProduct + rough2 * (ns + nv - cosineProduct));
    float spec = rough4 / (2 * masking * distribution * distribution);
    return radiance * visibility * (diffuse * albedo + nl * fresnel * spec * specularStrength * cavity);
#else
    float nv = clamp(dot(n, view), 1.19209304e-7, 1.0);
    float3 halfVector = normalize(lightDirection + view);
    float nh = saturate(dot(n, halfVector));
    float lightView = saturate(0.5 * (1 + dot(lightDirection, view)));
    float rough2 = roughness * roughness;
    float rough4 = rough2 * rough2;
    float specularLuma = dot(specular, luminance);
    float diffuseGrazing = 1 - nl;
    float diffuseGrazing2 = diffuseGrazing * diffuseGrazing;
    float diffuseResponse = 1 - 0.5 * (diffuseGrazing2 * diffuseGrazing2 * diffuseGrazing);
    float lambert = 1.05 * diffuseResponse * diffuseResponse;
    float roughDiffuse = (0.9375 - 0.416666657 * lightView) * lightView * (0.5 + nh) / max(0.05, nh);
    float diffuse = lerp(lambert, roughDiffuse * (1 - specularLuma), rough2);
    float bounce = 0.379270822 * rough2 * (1 - specularLuma);
    halfVector = normalize(specularDirection + view);
    nh = saturate(dot(n, halfVector));
    float grazing = 1 - saturate(dot(specularDirection, halfVector));
    float grazing2 = grazing * grazing;
    float3 fresnel = lerp(specular, 1.0, grazing2 * grazing2 * grazing);
    float distribution = (rough4 - 1) * nh * nh + 1;
    float ns = saturate(dot(n, specularDirection));
    float cosineProduct = 2 * ns * nv;
    float masking = max(0.00125, cosineProduct + rough2 * (ns + nv - cosineProduct));
    float spec = rough4 / (2 * masking * distribution * distribution);
    return radiance * (nl * visibility) * ((diffuse + bounce * albedo) * albedo + fresnel * spec * specularStrength * cavity);
#endif
}

float fogOpacity(float3 world) {
    float distance = max(1e-5, length(world) + fogBase.w);
    float span = abs(world.z);
    float low = cameraOrigin.z + min(world.z, 0);
    float2 fractions = saturate((fogBounds.xy - low) / max(1e-5, span));
    float middle = distance * (fractions.y - fractions.x);
    float density = fogDensity.x + fogDensity.z * saturate((low - fogBounds.x) * fogBounds.z);
    float slope = fogDensity.z * saturate(span * fogBounds.z) / distance;
    float integral = distance * (fogDensity.x * fractions.x + fogDensity.y * (1 - fractions.y))
                   + middle * (density + 0.5 * slope * middle);
    return fogDensity.w * (1 - exp2(-integral));
}

float3 localLight(uint index, float weight, bool weighted, float3 world, float3 normal, float3 view,
                  float roughness, float3 specular, float3 albedo, float cavity) {
    HardwareLight record = localLights[index];
    float4 source = record.fields[1];
    float3 lightDirection = source.xyz;
    float3 specularDirection = source.xyz;
    float visibility = weight;
    float specularStrength = 1;
    if (source.w != 0) {
        float3 delta = source.xyz - (cameraOrigin + world);
        float distance2 = dot(delta, delta);
        float inverseDistance = rsqrt(distance2);
        lightDirection = delta * inverseDistance;
        specularDirection = lightDirection;
        float4 attenuation = record.fields[2];
        specularStrength = attenuation.w;
        float radius = record.fields[0].y;
        if (radius > 0) {
            float nv = clamp(dot(normal, view), 1.19209304e-7, 1);
            float3 reflected = 2 * nv * normal - view;
            float3 correction = dot(delta, reflected) * reflected - delta;
            specularDirection = normalize(delta + correction * saturate(radius / length(correction)));
            float rough2 = roughness * roughness;
            float scale = rough2 / saturate(.5 * radius * inverseDistance + rough2);
            specularStrength *= scale * scale;
        }
        uint flags = asuint(record.fields[0].z);
        if (flags & 1u) {
            float scaled = distance2 * attenuation.x;
            float falloff = max(0, 1 - scaled * scaled);
            visibility *= falloff * falloff / (1 + distance2);
        } else {
            float3 scaled = delta * source.w;
            float range = saturate(max(attenuation.x, dot(scaled, scaled)));
            visibility *= range * (rsqrt(range) * attenuation.y + attenuation.z) + 1;
        }
        if (flags & 2u) {
            float spot = saturate(dot(record.fields[3].xyz, lightDirection) + record.fields[3].w);
            visibility *= spot + record.fields[4].w * (spot * spot - spot);
        }
        if (weighted) {
            float shadow = 1;
            if (asuint(record.fields[5].w)) {
                float q = dot(record.fields[3].xyz, lightDirection);
                float2 uv = float2(dot(record.fields[4].xyz, lightDirection),
                                  dot(record.fields[5].xyz, lightDirection)) / q;
                uv = (uv + .5) * record.fields[7].zw + record.fields[7].xy;
                float2 moments = momentsAtlas.SampleLevel(environmentSampler, uv, 0);
                float variance = max(moments.y - moments.x * moments.x, minimumVariance * source.w);
                float z = max(0, (sqrt(distance2) - record.fields[6].w) * source.w - moments.x);
                shadow = variance / (z * z + variance);
            }
            if (asuint(shadowAxisX.w) == index + 2u) {
                float q = dot(localCascadeDirection, lightDirection);
                float2 ndc = float2(dot(localHorizontal.xyz, lightDirection) * localHorizontal.w,
                                   dot(localVertical.xyz, lightDirection) * localVertical.w) / q;
                if (all(abs(ndc) <= 1)) {
                    float projected = dot(localCascadeDirection, delta);
                    float z = localNearFar.y * (projected - localNearFar.x)
                            / (projected * (localNearFar.y - localNearFar.x));
                    shadow = min(shadow, pcf(cascadeAtlas, ndc * fourthAtlas.xy + fourthAtlas.zw, z));
                }
            }
            visibility *= shadow;
        }
    }
    return lightColor(lightDirection, specularDirection, record.fields[6].rgb, visibility, specularStrength,
                      normal, view, roughness, specular, albedo, cavity);
}

Output main(Input input) {
#ifdef RESOURCE_INSTANCED
    selectModel(input.instanceID);
#endif
    float2 surfaceUV = input.uv;
#ifdef RESOURCE_COLOR_FLOW
    float2 baseUV = float2(dot(input.uv, detailUvX), dot(input.uv, detailUvY)) + detailUvTranslate;
    float2 flowUV = float2(dot(input.uv, flowUvX), dot(input.uv, flowUvY)) + flowScroll * time;
    float2 warp = (flowMap.Sample(materialSampler, flowUV).rg * 2 - 1) * flowIntensity;
    surfaceUV = baseUV + warp * float2(detailUvX.x, detailUvY.y);
#endif
    float4 albedoSample = albedoMap.Sample(materialSampler, surfaceUV);
#ifdef RESOURCE_COLOR_LAYERED
    float layerMask = layerMaskMap.Sample(materialSampler, input.uv).r;
    float layerWeight = saturate(input.modulation.a * (1 + layerBlendRamp) + layerMask * layerBlendRamp - layerBlendRamp);
    albedoSample.rgb = lerp(albedoSample.rgb, albedo2Map.Sample(materialSampler, input.uv).rgb, layerWeight);
#endif
#if defined(RESOURCE_COLOR_OPACITY_CUT)
    clip(mad(albedoSample.a, opacityMap.Sample(materialSampler, surfaceUV).r, -alphaCutoff));
#elif defined(RESOURCE_COLOR_VERTEX_ALPHA_CUT)
    clip(mad(albedoSample.a, input.modulation.a, -alphaCutoff));
#elif defined(RESOURCE_COLOR_ALBEDO_CUT)
    clip(albedoSample.a - alphaCutoff);
#endif
    float3 albedo = tint * albedoSample.rgb;
#ifdef RESOURCE_TF_ENTITY_DIFFUSE
    albedo *= entityColor;
#endif
#ifdef RESOURCE_VERTEX_COLOR_TINT
    albedo *= input.modulation.rgb;
#endif
#ifdef RESOURCE_COLOR_UNLIT
    float3 view = -normalize(input.relativeWorld);
    float3 color = albedo;
    float3 ambient = 0;
#else
#ifdef RESOURCE_COLOR_GEOMETRIC_NORMAL
    float3 normal = normalize(input.normal);
#else
    float2 perturbation = normalMap.Sample(materialSampler, input.uv).xy * 2.86766052 - 1.43945312;
#ifdef RESOURCE_COLOR_DETAIL_NORMAL
    float2 detailUV = float2(dot(input.uv, detailUvX), dot(input.uv, detailUvY)) + detailUvTranslate;
    perturbation += detailNormalMap.Sample(materialSampler, detailUV).rg * 2.86766052 - 1.43945312;
#endif
#ifdef RESOURCE_COLOR_LAYERED
    float2 secondNormal = normal2Map.Sample(materialSampler, input.uv).rg * 2.86766052 - 1.43945312;
    perturbation = lerp(perturbation, secondNormal, layerWeight);
#endif
    float3 normal = normalize(input.normal + perturbation.x * input.tangent + perturbation.y * input.bitangent);
#endif
    float3 view = -normalize(input.relativeWorld);
    float surfaceGloss = glossMap.Sample(materialSampler, surfaceUV).r;
#ifdef RESOURCE_COLOR_LAYERED
    surfaceGloss = lerp(surfaceGloss, gloss2Map.Sample(materialSampler, input.uv).r, layerWeight);
#endif
    float roughness = max(0.04, 1 - surfaceGloss);
    float3 specular = specularMap.Sample(materialSampler, surfaceUV).rgb;
#ifdef RESOURCE_COLOR_LAYERED
    specular = lerp(specular, specular2Map.Sample(materialSampler, input.uv).rgb, layerWeight);
#endif
#if defined(RESOURCE_SKIN_COLOR) || defined(RESOURCE_COLOR_AO_CAVITY) || defined(RESOURCE_RIGID_AO_CAVITY) || defined(RESOURCE_COLOR_AO)
    float ao = aoMap.Sample(materialSampler, input.uv).r;
#else
    const float ao = 1;
#endif
#if defined(RESOURCE_SKIN_COLOR) || defined(RESOURCE_COLOR_AO_CAVITY) || defined(RESOURCE_RIGID_AO_CAVITY) || defined(RESOURCE_COLOR_CAVITY)
    float cavity = cavityMap.Sample(materialSampler, surfaceUV).r;
#else
    const float cavity = 1;
#endif
#if defined(RESOURCE_SKIN_COLOR) || defined(RESOURCE_COLOR_EMISSIVE)
    float3 emissive = emissiveMap.Sample(materialSampler, input.uv).rgb;
#ifdef RESOURCE_EMISSIVE_MULTIPLY
#ifdef RESOURCE_EMISSIVE_SCREEN_EDGE
    float2 emissiveUv = input.position.xy * inverseTargetSize;
#else
    float2 emissiveUv = input.uv;
#endif
    emissiveUv = mad(emissiveScroll, time, float2(dot(emissiveUv, emissiveUvX), dot(emissiveUv, emissiveUvY)));
    emissive *= emissiveMultiplyMap.Sample(materialSampler, emissiveUv).rgb;
#ifdef RESOURCE_EMISSIVE_SCREEN_EDGE
    float grazingEdge = max(0, 1 - abs(dot(normalize(input.normal), view)));
    emissive *= max(0, lerp(emissiveEdge.y, emissiveEdge.z, pow(grazingEdge, emissiveEdge.x)));
#endif
#endif
#endif
#ifdef RESOURCE_RIGID_AO_CAVITY
#ifdef RESOURCE_TF_RGB_AO
    float3 ambientOcclusion = min(aoMap.Sample(materialSampler, input.uv).rgb, cavity);
#else
    float ambientOcclusion = min(ao, cavity);
#endif
    float probeOcclusion = min(ao, cavity);
    const float directSpecularOcclusion = 1;
    float directOcclusion = cavity;
#else
#ifdef RESOURCE_TF_RGB_AO
    float3 ambientOcclusion = aoMap.Sample(materialSampler, input.uv).rgb;
#else
    float ambientOcclusion = ao;
#endif
    float probeOcclusion = cavity;
    float directSpecularOcclusion = cavity;
    const float directOcclusion = 1;
#endif
    float facing = dot(normal, view);
    float grazing = 1 - abs(facing);
    float rimSquared = grazing * grazing;
    float gloss = 1 - roughness;
    float3 fresnel = lerp(specular, max(specular, gloss * gloss), rimSquared * rimSquared * grazing);
    float3 ray = 2 * facing * normal - view;
    float3 ambientBase = float3(ambientR.w, ambientG.w, ambientB.w);
    float skyLengthSquared = dot(skyDirection, skyDirection);
    float skyLength = sqrt(skyLengthSquared);
    float skyDot = dot(normal, skyDirection);
    float skyVisibility = saturate(0.5 * skyLength * (skyDot + max(skyDot, skyLengthSquared)));
    float4 ambientInput = float4(normal, 1);
    float3 ambientSH = max(0, float3(dot(ambientR, ambientInput), dot(ambientG, ambientInput), dot(ambientB, ambientInput)));
    float3 diffuse = (albedo * (ambientSH * saturate(dot(normal, normalize(input.normal))) + skyColor * skyVisibility)) * ambientOcclusion;
#ifdef RESOURCE_VERTEX_COLOR_AO
    diffuse *= input.modulation.rgb;
#endif
#ifdef RESOURCE_COLOR_NO_ENVIRONMENT
    // The source pixel programs declare no cube resource. Keep direct specular
    // lighting; do not introduce a target cubemap reflection on such surfaces.
    const float3 reflection = 0;
#else
    float probeWeight = saturate(cubeScale[probe] * dot(ambientBase + skyLength * skyColor, luminance));
    float3 reflection = environment.SampleLevel(environmentSampler, float4(ray, probe), 6 * roughness).rgb
                      * fresnel * (probeWeight * environmentScale);
#endif
    float3 sunlight = 0;
    if (bakedSunVisibility > 0) {
        float3 world = input.relativeWorld;
        float2 cloudUv = cloudX.xy + world.x * cloudX.zw + world.y * cloudYZ.xy + world.z * cloudYZ.zw;
        float3 sunRadiance = sunColor * cloudMask.Sample(environmentSampler, cloudUv).rgb;
        sunlight = lightColor(sunDirection, sunDirection, sunRadiance, sunVisibility(world, normalize(input.normal)),
                              1, normal, view, roughness, specular, albedo, directSpecularOcclusion);
    }
    uint packedWeights = selectedLights.x;
    for (uint slot = 0; packedWeights != 0; ++slot, packedWeights >>= 8u) {
        uint weight = packedWeights & 255u;
        if (weight != 0) {
            uint indices = slot < 2 ? selectedLights.y : selectedLights.z;
            uint index = (indices >> ((slot & 1u) * 16u)) & 65535u;
            sunlight += localLight(index, weight / 255.0, true, input.relativeWorld,
                                   normal, view, roughness, specular, albedo, directSpecularOcclusion);
        }
    }
    for (uint lights = selectedLights.w; lights != 0; lights >>= 8u)
        sunlight += localLight(lights & 127u, 1, false, input.relativeWorld, normal, view,
                               roughness, specular, albedo, directSpecularOcclusion);
    float3 color = probeOcclusion * reflection + directOcclusion * sunlight + (separateAmbient ? 0 : diffuse);
    float3 ambient = separateAmbient ? diffuse : 0;
#endif
    color = (lightingLimit * color) * rcp(max(lightingLimit, max(color.r, max(color.g, color.b))));
#if defined(RESOURCE_SKIN_COLOR) || defined(RESOURCE_COLOR_EMISSIVE)
#ifdef RESOURCE_TF_ENTITY_EMISSIVE
    emissive *= entityColor;
#endif
    color += emissive * emissiveTint;
#endif
    float fog = fogOpacity(input.relativeWorld);
    float directionalFog = saturate(fogOrientation.w * (-fogDirectional.w - dot(fogOrientation.xyz, view)));
    float3 fogColor = fogBase.xyz + fogDirectional.xyz * (directionalFog * directionalFog);
#ifdef RESOURCE_COMPATIBLE_MODEL
    fogColor *= fogColorFactor;
#endif
    color += fog * (fogColor * uiFogFactor - color);
    ambient *= 1 - fog;
    float2 previousUV = input.previousClip.xy / input.previousClip.w * float2(0.5,-0.5) + 0.5;
    float2 motion = (input.position.xy * inverseTargetSize * inverseViewportScale - previousUV) * 1024;
    float depth = zNear / (input.position.z - viewportDepthMin);
    bool nearField = depth < nearDepthEnd;
    float2 weights = nearField ? dofWeights.xy : dofWeights.zw;
    float focus = saturate(depth * weights.x + weights.y);
    float2 dx = ddx_coarse(input.uv) * 4096;
    float2 dy = ddy_coarse(input.uv) * 4096;
    uint mipWord = min(65535u, (uint)max(dot(dx, dx), dot(dy, dy)));
    bool feedback = all((uint2(input.position.xy) & 1u) != 0) && dx.x != 0 && dy.x != 0;
    float uiAlpha=albedoSample.a*uiOpacityMap.Sample(materialSampler,surfaceUV).r*uiOpacity;
    color*=uiAlpha;
    Output output;
    output.color = float4(desaturate ? dot(color, luminance).xxx : color, uiAlpha);
    output.ambient = float4(desaturate ? dot(ambient, luminance).xxx : ambient, uiAlpha);
    output.motion = float4(motion.x, asfloat((asuint(motion.y) & 0xffff8000u) | responsive), 0, 1);
    output.focus = float4(nearField ? -focus : focus, -1, 0, 1);
    output.feedback = feedback ? ((materialId & 65535u) << 16u) | mipWord : 0u;
    return output;
}


