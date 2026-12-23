// Offline authored WLDU baseline. Enable RESOURCE_WLD_SUN for the directional-light path.
// Derived feature macros keep the #if lines short without line continuations.
#if defined(RESOURCE_WLD_UV_DISTORT) || defined(RESOURCE_WLD_WATER)
#define RESOURCE_WLD_ANIMATED_UV
#endif
#if defined(RESOURCE_WLD_VERTEX_TINT) || defined(RESOURCE_WLD_VERTEX_ALPHA)
#define RESOURCE_WLD_VERTEX_MODULATION
#endif
#if defined(RESOURCE_WLD_DETAIL_COLOR) && !defined(RESOURCE_WLD_DETAIL_NORMAL)
#define RESOURCE_WLD_DETAIL_COLOR_ONLY
#endif
Texture2D<float4> albedoTexture : register(t0);
Texture2D<float4> normalTexture : register(t1);
Texture2D<float4> glossTexture : register(t2);
Texture2D<float4> specularTexture : register(t3);
#ifdef RESOURCE_WLD_OPACITY_MAP
Texture2D<float4> opacityMultiplyTexture : register(t13);
#else
Texture2D<float4> opacityMultiplyTexture : register(t7);
#endif
#ifdef RESOURCE_WLD_AO
Texture2D<float4> aoTexture : register(t11);
#endif
#ifdef RESOURCE_WLD_EMISSION
Texture2D<float4> emissiveTexture : register(t4);
#endif
#ifdef RESOURCE_WLD_EMISSION_MULTIPLY
Texture2D<float4> emissiveMultiplyTexture : register(t17);
#endif
#if defined(RESOURCE_WLD_LAYERED) || defined(RESOURCE_WLD_ALPHA_LAYER)
Texture2D<float4> layerBlendTexture : register(t22);
#ifdef RESOURCE_WLD_LAYERED
Texture2D<float4> albedo2Texture : register(t23);
Texture2D<float4> normal2Texture : register(t24);
Texture2D<float4> gloss2Texture : register(t25);
Texture2D<float4> spec2Texture : register(t26);
#endif
#endif
#ifdef RESOURCE_WLD_CAVITY
Texture2D<float4> cavityTexture : register(t12);
#endif
#if defined(RESOURCE_WLD_DETAIL_COLOR) || defined(RESOURCE_WLD_DETAIL_NORMAL)
Texture2D<float4> detailTexture : register(t14);
Texture2D<float4> detailNormalTexture : register(t15);
#endif
#if defined(RESOURCE_WLD_UV_DISTORT) || defined(RESOURCE_WLD_WATER)
#ifdef RESOURCE_WLD_DISTORTION_NORMAL
Texture2D<float4> distortionNormalTexture : register(t15);
#endif
Texture2D<float4> uvDistortionTexture : register(t18);
#endif
#ifdef RESOURCE_WLD_WATER
Texture2D<float4> uvDistortion2Texture : register(t19);
#endif
TextureCubeArray<float4> environment : register(t40);
Texture2D<float4> lightmapColor : register(t41);
Texture2D<float4> lightmapDirection : register(t42);
Texture2D<uint> lightmapIDs : register(t65);
StructuredBuffer<float> probeNormalization : register(t72);
#ifdef RESOURCE_WLD_DITHER
Texture2D<float> ditherTexture : register(t64);
#endif
#ifdef RESOURCE_WLD_SUN
Texture2D<float> cascadeAtlas : register(t43);
Texture2D<float4> cloudMask : register(t45);
Texture2D<float> staticAtlas : register(t46);
SamplerComparisonState compareDepthSampler : register(s0);
#endif
#ifdef RESOURCE_WLD_REALTIME
struct WorldLight { float4 data[8]; };
StructuredBuffer<WorldLight> realtimeLights : register(t62);
Buffer<uint> lightLookup : register(t63);
Texture2D<float4> lightVisibilities : register(t66);
Texture2D<float2> shadowMoments : register(t44);
#endif
SamplerState lightSampler : register(s1);
SamplerState materialSampler : register(s2);

cbuffer Material : register(b0) {
#if defined(RESOURCE_WLD_LAYERED) || defined(RESOURCE_WLD_ALPHA_LAYER)
    float layerBlendRamp : packoffset(c1.z);
#endif
#ifdef RESOURCE_WLD_EMISSION
    float3 emissionTint : packoffset(c2.x);
#endif
#if defined(RESOURCE_WLD_UV1) || defined(RESOURCE_WLD_DETAIL) || defined(RESOURCE_WLD_ANIMATED_UV)
    float2 detailRotX : packoffset(c0.x);
    float2 detailRotY : packoffset(c0.z);
    float2 detailTranslate : packoffset(c1.x);
#endif
#ifdef RESOURCE_WLD_MAPPED_FOG
    float fogColorFactor : packoffset(c2.w);
#endif
#if defined(RESOURCE_WLD_UV2) || defined(RESOURCE_WLD_UV_DISTORT) || defined(RESOURCE_WLD_WATER)
    float2 uv2RotX : packoffset(c3.x);
    float2 uv2RotY : packoffset(c3.z);
    float2 uv2Translate : packoffset(c4.x);
    float2 distortionIntensity : packoffset(c7.x);
#endif
#if defined(RESOURCE_WLD_UV3) || defined(RESOURCE_WLD_WATER)
    float2 uv3RotX : packoffset(c5.x);
    float2 uv3RotY : packoffset(c5.z);
    float2 uv3Translate : packoffset(c6.x);
    float2 distortion2Intensity : packoffset(c7.z);
    float depthAlphaThreshold : packoffset(c8.x);
#endif
    float opacity : packoffset(c9.x);
    float modulateSpecular : packoffset(c9.y);
    float modulateEmissive : packoffset(c10.y);
#ifdef RESOURCE_WLD_OPAQUE_CUT
    float alphaThreshold : packoffset(c11.w);
#endif
#ifdef RESOURCE_WLD_SUN
    float shadowBias : packoffset(c12.y);
    float staticBias : packoffset(c12.z);
#endif
    float focusLuminance : packoffset(c12.w);
    float motionAlphaThreshold : packoffset(c13.y);
    float motionAlphaRamp : packoffset(c13.z);
    uint responsive : packoffset(c13.w);
    float3 tint : packoffset(c22.y);
};
cbuffer Draw : register(b1) {
    float desaturate : packoffset(c0.w);
    float nearDepthEnd : packoffset(c1.x);
    float4 focusWeights : packoffset(c2);
    uint materialId : packoffset(c3.x);
};
cbuffer Camera : register(b2) {
#if defined(RESOURCE_WLD_UV_DISTORT) || defined(RESOURCE_WLD_WATER)
    float gameTime : packoffset(c0.x);
#endif
#ifdef RESOURCE_WLD_SUN
    float3 cameraOrigin : packoffset(c0.y);
    float4 fogDensity : packoffset(c11);
    float4 fogBase : packoffset(c12);
    float4 fogDirectional : packoffset(c13);
    float4 fogOrientation : packoffset(c14);
    float4 fogBounds : packoffset(c15);
#endif
    float3 skyColor : packoffset(c16);
    float environmentScale : packoffset(c17.x);
#ifdef RESOURCE_WLD_SUN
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
    float staticDepthUnit : packoffset(c31.w);
    float4 staticCoordinates : packoffset(c35);
    float4 staticDepth : packoffset(c36);
    float4 cloudX : packoffset(c39);
    float4 cloudYZ : packoffset(c40);
#endif
    float lightingLimit : packoffset(c37.y);
    float2 inverseTargetSize : packoffset(c38.z);
    float zNear : packoffset(c41.z);
    float viewportDepthMin : packoffset(c42.x);
    float2 inverseViewportScale : packoffset(c43.z);
    uint separateAmbient : packoffset(c45.x);
};
cbuffer Model : register(b3) {
    float opacityMultiplier : packoffset(c6.w);
#ifdef RESOURCE_WLD_REALTIME
    uint drawLights : packoffset(c12.w);
#endif
};

struct Input {
    centroid float2 uv : TEXCOORD0;
    centroid float2 lightmapUV : TEXCOORD5;
#if !defined(RESOURCE_WLD_OPAQUE) || defined(RESOURCE_WLD_LAYERED) || defined(RESOURCE_WLD_ALPHA_LAYER) || \
    defined(RESOURCE_WLD_VERTEX_MODULATION)
    centroid float4 modulation : TEXCOORD3;
#endif
    centroid float3 world : TEXCOORD4;
    centroid float3 normal : NORMAL;
    centroid float3 tangent : TANGENT;
    centroid float3 bitangent : BINORMAL;
    centroid float4 previousClip : TEXCOORD6;
    nointerpolation uint cubemap : CUBEMAP_ID;
    float4 position : SV_Position;
};
struct Output {
    float4 color : SV_Target0;
#ifndef RESOURCE_WLD_UNLIT_TRANS
    float4 motion : SV_Target1;
    float4 focus : SV_Target2;
    uint feedback : SV_Target3;
    float4 ambient : SV_Target4;
#endif
};
static const float3 luminance = float3(0.2126, 0.7152, 0.0722);

#ifdef RESOURCE_WLD_SUN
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

float sunVisibility(float3 world, float3 geometricNormal, float bakedSunVisibility) {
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

struct Lighting {
    float3 diffuse;
    float3 bounce;
    float3 specular;
};

void addLighting(float3 direction, float3 specDirection, float3 radiance, float visibility,
                 float specIntensity, float3 normal, float3 view, float facing,
                 float roughness2, float3 specular, inout Lighting lighting) {
    float nl = saturate(dot(normal, direction));
    float weight = nl * visibility;
    if (weight == 0)
        return;
#ifdef RESOURCE_WLD_TF2_PROBE
    // Opaque TF2 uberSamp2222_wld. Diffuse already includes N.L.
    float edge = 1 - nl * (1 - 0.5 * facing);
    float diffuse = lerp(nl, 0.85 * (1 - edge * edge), sqrt(roughness2));
    lighting.diffuse += (visibility * diffuse) * radiance;
    float3 halfVector = normalize(specDirection + view);
    float nh = saturate(dot(normal, halfVector));
    const float maskingFloor = 0.125;
#else
    const float maskingFloor = 0.00125;
    float3 halfVector = normalize(direction + view);
    float nh = saturate(dot(normal, halfVector));
    float lightView = saturate(0.5 * (1 + dot(direction, view)));
    float specularLuma = dot(specular, luminance);
    float diffuseGrazing = 1 - nl;
    float diffuseGrazing2 = diffuseGrazing * diffuseGrazing;
    float diffuseResponse = 1 - 0.5 * (diffuseGrazing2 * diffuseGrazing2 * diffuseGrazing);
    float lambert = 1.05 * diffuseResponse * diffuseResponse;
    float roughDiffuse = (0.9375 - 0.416666657 * lightView) * lightView * (0.5 + nh) / max(0.05, nh);
    float base = lerp(lambert, roughDiffuse * (1 - specularLuma), roughness2);
    float bounce = 0.379270822 * roughness2 * (1 - specularLuma);
    lighting.diffuse += (weight * base) * radiance;
    lighting.bounce += (weight * bounce) * radiance;

    halfVector = normalize(specDirection + view);
    nh = saturate(dot(normal, halfVector));
#endif
    float grazing = 1 - saturate(dot(specDirection, halfVector));
    float grazing2 = grazing * grazing;
    float3 fresnel = lerp(specular, 1.0, grazing2 * grazing2 * grazing);
    float roughness4 = roughness2 * roughness2;
    float distribution = (roughness4 - 1) * nh * nh + 1;
    float specFacing = saturate(dot(normal, specDirection));
    float cosineProduct = 2 * facing * specFacing;
    float masking = max(maskingFloor, cosineProduct + roughness2 * (facing + specFacing - cosineProduct));
    float specularFactor = roughness4 / (2 * masking * distribution * distribution);
    lighting.specular += ((specularFactor * weight * specIntensity) * fresnel) * radiance;
}

void sunLighting(float3 world, float3 geometricNormal, float3 normal, float3 view,
                 float facing, float roughness2, float3 specular, float bakedSun, inout Lighting lighting) {
    if (bakedSun <= 0)
        return;
    float visibility = sunVisibility(world, geometricNormal, bakedSun);
    float2 cloudUV = cloudX.xy + world.x * cloudX.zw + world.y * cloudYZ.xy + world.z * cloudYZ.zw;
    float3 radiance = cloudMask.Sample(lightSampler, cloudUV).rgb * sunColor;
    addLighting(sunDirection, sunDirection, radiance, visibility, 1, normal, view,
                facing, roughness2, specular, lighting);
}

#ifdef RESOURCE_WLD_REALTIME
void applyLocal(uint index, float visibility, bool mapLight, float3 world, float3 normal, float3 view,
                float3 reflectionRay, float facing, float roughness2, float3 specular, inout Lighting lighting) {
    WorldLight light = realtimeLights[index];
    float radius = light.data[0].y;
    uint flags = asuint(light.data[0].z);
    float3 delta = light.data[1].xyz - (world + cameraOrigin);
    float3 direction = normalize(delta);
    float3 specDirection = direction;
    float distance2 = dot(delta, delta);
    float reciprocalDistance = rsqrt(distance2);
    float specularIntensity = light.data[2].w;
    if (radius > 0) {
        float3 rayToLight = dot(delta, reflectionRay) * reflectionRay - delta;
        specDirection = normalize(delta + saturate(radius / length(rayToLight)) * rayToLight);
        float softening = roughness2 / saturate(0.5 * radius * reciprocalDistance + roughness2);
        specularIntensity *= softening * softening;
    }

    float3 scaled = delta * light.data[1].w;
    float scaledDistance2 = saturate(max(dot(scaled, scaled), light.data[2].x));
    float attenuation;
    if (flags & 1u) {
        float falloff = max(0, 1 - pow(light.data[2].x * distance2, 2));
        attenuation = falloff * falloff / (distance2 + 1);
    } else {
        float falloff = rsqrt(scaledDistance2) * light.data[2].y + light.data[2].z;
        attenuation = scaledDistance2 * falloff + 1;
    }
    if (flags & 2u) {
        float spot = saturate(dot(light.data[3].xyz, direction) + light.data[3].w);
        attenuation *= light.data[4].w * (spot * spot - spot) + spot;
    }
    if (attenuation != 0 && mapLight && asuint(light.data[5].w) != 0) {
        float2 relativeUV = float2(dot(light.data[4].xyz, direction), dot(light.data[5].xyz, direction))
                          / scaledDistance2 + 0.5;
        float2 shadowUV = relativeUV * light.data[7].zw + light.data[7].xy;
        float2 moments = shadowMoments.SampleLevel(lightSampler, shadowUV, 0);
        float variance = max(light.data[1].w * minimumVariance, moments.y - moments.x * moments.x);
        float distance = distance2 * reciprocalDistance - light.data[6].w;
        float separation = max(0, distance * light.data[1].w - moments.x);
        attenuation *= variance / (separation * separation + variance);
    }
    addLighting(direction, specDirection, light.data[6].rgb, visibility * attenuation, specularIntensity,
                normal, view, facing, roughness2, specular, lighting);
}

void worldLighting(float2 uv, uint2 atlasSize, float3 world, float3 normal, float3 view,
                   float3 reflectionRay, float facing, float roughness2, float3 specular, inout Lighting lighting) {
    uint ids = lightmapIDs.Load(int3(uv * atlasSize, 0));
    float2 top = lightVisibilities.Sample(lightSampler, uv * float2(1, 0.5)).rg;
    float2 bottom = lightVisibilities.Sample(lightSampler, uv * float2(1, 0.5) + float2(0, 0.5)).rg;

    uint row = ids >> 24u;
    // Each 12-bit sentinel mask covers TWO six-bit light IDs. S3 retains
    // four independent contributions through its page-local lookup table.
    float4 weights = float4((ids & 4095u) == 4095u ? 0 : top,
                            (ids & 0x00fff000u) == 0x00fff000u ? 0 : bottom);
    for (uint slot = 0; slot < 4; ++slot) {
        uint local = (ids >> (slot * 6u)) & 63u;
        if (local != 63u) {
            uint index = lightLookup[row * 63u + local] + 32u;
            applyLocal(index, weights[slot], true, world, normal, view, reflectionRay, facing,
                       roughness2, specular, lighting);
        }
    }

    for (uint list = drawLights; list; list >>= 8u) {
        applyLocal(list & 127u, 1, false, world, normal, view, reflectionRay, facing,
                   roughness2, specular, lighting);
    }
}
#endif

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
#endif

Output main(Input input) {
    float2 surfaceUV = input.uv;
    float2 normalUV = input.uv;
#if defined(RESOURCE_WLD_UV_DISTORT) || defined(RESOURCE_WLD_WATER)
    float2 uv1 = float2(dot(input.uv, detailRotX), dot(input.uv, detailRotY));
    float2 uv2 = float2(dot(input.uv, uv2RotX), dot(input.uv, uv2RotY)) + uv2Translate * gameTime;
#ifdef RESOURCE_WLD_WATER
    uv1 += detailTranslate * gameTime;
    float2 uv3 = float2(dot(input.uv, uv3RotX), dot(input.uv, uv3RotY)) + uv3Translate * gameTime;
    float2 warp = (uvDistortionTexture.Sample(materialSampler, uv3).rg * 2 - 1) * distortionIntensity;
    warp += (uvDistortion2Texture.Sample(materialSampler, uv1).rg * 2 - 1) * distortion2Intensity;
#else
#ifdef RESOURCE_WLD_UV3
    uv1 += detailTranslate * gameTime;
    float2 uv3 = float2(dot(input.uv, uv3RotX), dot(input.uv, uv3RotY)) + uv3Translate * gameTime;
    float2 warp = (uvDistortionTexture.Sample(materialSampler, uv3).rg * 2 - 1) * distortionIntensity;
#else
    uv1 += detailTranslate;
    float2 warp = (uvDistortionTexture.Sample(materialSampler, uv2).rg * 2 - 1) * distortionIntensity;
#endif
#endif
    surfaceUV = uv1 + warp * float2(detailRotX.x, detailRotY.y);
#if defined(RESOURCE_WLD_WATER) || defined(RESOURCE_WLD_UV3)
    normalUV = uv2 + warp * float2(uv2RotX.x, uv2RotY.y);
#else
    normalUV = surfaceUV;
#endif
#endif
    float2 detailUV = input.uv;
    float2 maskUV = input.uv;
    float2 secondUV = input.uv;
#ifdef RESOURCE_WLD_UV1
    float2 transformed = float2(dot(input.uv, detailRotX), dot(input.uv, detailRotY)) + detailTranslate;
#if defined(RESOURCE_WLD_UV3) || defined(RESOURCE_WLD_OPACITY_MAP)
    surfaceUV = normalUV = transformed;
#elif defined(RESOURCE_WLD_EMISSION_MULTIPLY) || defined(RESOURCE_WLD_DETAIL_COLOR_ONLY)
    detailUV = transformed;
#elif defined(RESOURCE_WLD_LAYERED) && defined(RESOURCE_WLD_UV2)
    maskUV = transformed;
#elif defined(RESOURCE_WLD_DETAIL_NORMAL)
    detailUV = transformed;
#else
    secondUV = transformed;
#endif
#ifdef RESOURCE_WLD_UV2
    float2 transformed2 = float2(dot(input.uv, uv2RotX), dot(input.uv, uv2RotY)) + uv2Translate;
#if defined(RESOURCE_WLD_UV3) || defined(RESOURCE_WLD_DETAIL_NORMAL)
    detailUV = transformed2;
#else
    secondUV = transformed2;
#endif
#endif
#ifdef RESOURCE_WLD_UV3
    secondUV = float2(dot(input.uv, uv3RotX), dot(input.uv, uv3RotY)) + uv3Translate;
#endif
#endif
    float4 albedo = albedoTexture.Sample(materialSampler, surfaceUV);
#if defined(RESOURCE_WLD_LAYERED) || defined(RESOURCE_WLD_ALPHA_LAYER)
    float layerMask = layerBlendTexture.Sample(materialSampler, maskUV).r;
    float layerWeight = saturate(input.modulation.a * (1 + layerBlendRamp)
                                 + layerMask * layerBlendRamp - layerBlendRamp);
#ifndef RESOURCE_WLD_ALPHA_LAYER
    albedo.rgb = lerp(albedo.rgb, albedo2Texture.Sample(materialSampler, secondUV).rgb, layerWeight);
#endif
#endif
#ifdef RESOURCE_WLD_VERTEX_TINT
    albedo.rgb *= input.modulation.rgb;
#endif
#ifdef RESOURCE_WLD_DETAIL_COLOR
    albedo.rgb *= 2 * saturate(detailTexture.Sample(materialSampler, detailUV).rgb - (1.0 / 510.0));
#endif
#ifdef RESOURCE_WLD_OPAQUE
#ifdef RESOURCE_WLD_OPAQUE_CUT
#ifdef RESOURCE_WLD_ALBEDO_CUT
#ifdef RESOURCE_WLD_VERTEX_ALPHA
    clip(mad(albedo.a, input.modulation.a, -alphaThreshold));
#else
    clip(albedo.a - alphaThreshold);
#endif
#else
    clip(mad(albedo.a, opacityMultiplyTexture.Sample(materialSampler, input.uv).r, -alphaThreshold));
#endif
#endif
#ifdef RESOURCE_WLD_DITHER
    clip(mad(opacity, opacityMultiplier, -ditherTexture.Load(int3(int2(input.position.xy) & 15, 0))));
#endif
    const float alpha = 1;
#else
#ifdef RESOURCE_WLD_ALPHA_LAYER
    float alpha = (1 - layerWeight) * albedo.a * opacity * opacityMultiplier;
#else
#ifdef RESOURCE_WLD_ALBEDO_ALPHA
    float alpha = albedo.a * opacity * opacityMultiplier;
#ifdef RESOURCE_WLD_OPACITY_MAP
    alpha *= opacityMultiplyTexture.Sample(materialSampler, surfaceUV).r;
#endif
#ifdef RESOURCE_WLD_VERTEX_ALPHA
    alpha *= input.modulation.a;
#endif
#else
    float alpha = opacityMultiplyTexture.Sample(materialSampler, input.uv).r * albedo.a;
    alpha *= input.modulation.a * opacity * opacityMultiplier;
#endif
#endif
    if (modulateSpecular == 0 || modulateEmissive == 0)
        alpha = max(alpha, 1e-5);
#ifdef RESOURCE_WLD_WATER
    if (depthAlphaThreshold != 0) clip(alpha - depthAlphaThreshold);
#endif
#endif
#ifdef RESOURCE_WLD_UNLIT
    float3 view = -normalize(input.world);
    float3 color = albedo.rgb * tint;
    float3 ambient = 0;
#else
    float2 perturbation = normalTexture.Sample(materialSampler, normalUV).rg * 2.86766052 - 1.43945312;
#ifdef RESOURCE_WLD_DETAIL_NORMAL
    perturbation += detailNormalTexture.Sample(materialSampler, detailUV).rg * 2.86766052 - 1.43945312;
#endif
#ifdef RESOURCE_WLD_LAYERED
    float2 secondNormal = normal2Texture.Sample(materialSampler, secondUV).rg * 2.86766052 - 1.43945312;
    perturbation = lerp(perturbation, secondNormal, layerWeight);
#endif
#ifdef RESOURCE_WLD_DISTORTION_NORMAL
    perturbation += distortionNormalTexture.Sample(materialSampler, surfaceUV).rg * 2.86766052 - 1.43945312;
#endif
    float3 normal = normalize(input.normal + perturbation.x * input.tangent + perturbation.y * input.bitangent);
    float3 geometricNormal = normalize(input.normal);
    float3 view = -normalize(input.world);
    float gloss = glossTexture.Sample(materialSampler, normalUV).r;
#ifdef RESOURCE_WLD_LAYERED
    gloss = lerp(gloss, gloss2Texture.Sample(materialSampler, secondUV).r, layerWeight);
#endif
    float roughness = max(0.04, 1 - gloss);
    float3 specular = specularTexture.Sample(materialSampler, normalUV).rgb;
#ifdef RESOURCE_WLD_LAYERED
    specular = lerp(specular, spec2Texture.Sample(materialSampler, secondUV).rgb, layerWeight);
#endif

    uint width, height;
    lightmapIDs.GetDimensions(width, height);
    float2 lightmapUV = min(input.lightmapUV * rcp(min(float2(width, height), 1024)), 0.999999);
    float4 baked = lightmapColor.Sample(lightSampler, lightmapUV);
    float3 bakedColor = baked.rgb * (baked.a * 3.984375 + 0.015625);
    float4 lightDirection = lightmapDirection.Sample(lightSampler, lightmapUV);
    float3 skyDirection = lightDirection.rgb * 2.007874 - 1;
    float skySize = dot(skyDirection, skyDirection);
    float skyLength = sqrt(skySize);
    float skyDot = dot(normal, skyDirection);
    float skyVisibility = saturate((skyDot + max(skySize, skyDot)) * (0.5 * skyLength));
    float3 diffuse = (bakedColor * saturate(dot(normal, geometricNormal)) + skyColor * skyVisibility)
                   * (albedo.rgb * tint);

    float facing = saturate(dot(normal, view));
#ifdef RESOURCE_WLD_TF2_PROBE
    float roughness2 = roughness * roughness;
    float probeWeight = saturate(probeNormalization[input.cubemap] * dot(bakedColor + skyLength * skyColor, luminance));
    float nv = dot(normal, view);
    float3 ray = 2 * nv * normal - view;
    float bend = 1 - abs(nv);
    float smoothness = 1 - roughness;
    float3 fresnel = lerp(specular, max(specular, smoothness * smoothness),
                          bend * bend * bend * bend * bend);
    float3 reflection = environment.SampleLevel(lightSampler, float4(ray, input.cubemap), 6 * roughness).rgb
                      * fresnel * probeWeight;
#else
    float3 ray = 2 * facing * normal - view;
    float bend = 1 - facing;
    float roughness2 = roughness * roughness;
    float roughness3 = roughness * roughness2;
    float roughness4 = roughness2 * roughness2;
    float directMip = 22.6 * roughness4 - 44.9 * roughness3 + 26.8 * roughness2 + 3.69 * roughness - 0.185;
    float grazingMip = -11 * roughness4 + 23.5 * roughness3 - 11.4 * roughness2 + 3.55 * roughness - 0.0882;
    float mip = clamp(lerp(directMip, grazingMip, bend * bend), 0, 8);
    float3 fresnel = lerp(specular, 1, bend * bend * bend * bend * bend);
    float geometric = max(0.00125, 2 * facing * facing + roughness2 * (2 * facing - 2 * facing * facing));
    float roughnessFade = 1 - 0.5 * saturate(2 * (roughness - 0.5));
    float probeWeight = saturate(probeNormalization[input.cubemap] * dot(bakedColor + skyLength * skyColor, luminance));
    probeWeight *= saturate(1 + 1.3 * dot(ray, geometricNormal));
    float3 reflection = environment.SampleLevel(lightSampler, float4(ray, input.cubemap), mip).rgb
                      * fresnel * (4 * facing * facing * roughnessFade * probeWeight / (2 * geometric));
#endif
    float3 directDiffuse = 0;
    float3 directSpecular = 0;
#ifdef RESOURCE_WLD_SUN
    Lighting direct = (Lighting)0;
    float bakedSun = lightDirection.a;
#ifdef RESOURCE_WLD_TF2_PROBE
    // TF|2 tests the current texel's light ID before filtering visibility.
    // The converted atlas reserves zero alpha for texels without a sun ID.
    float sunSelector = lightmapDirection.Load(int3(lightmapUV * uint2(width, height), 0)).a;
    bakedSun = sunSelector > 0 ? max(bakedSun, 1e-5) : 0;
#endif
    sunLighting(input.world, geometricNormal, normal, view, facing, roughness2, specular, bakedSun, direct);
#ifdef RESOURCE_WLD_REALTIME
    worldLighting(lightmapUV, uint2(width, height), input.world, normal, view, ray, facing, roughness2,
                  specular, direct);
#endif
    float3 baseColor = albedo.rgb * tint;
    directDiffuse = (direct.bounce * baseColor + direct.diffuse) * baseColor;
    directSpecular = direct.specular;
#endif
#ifdef RESOURCE_WLD_AO
    float3 occlusion = aoTexture.Sample(materialSampler, input.uv).rgb;
    diffuse *= occlusion;
    reflection *= occlusion;
#endif
    float3 combinedSpecular = directSpecular + reflection * environmentScale;
#ifdef RESOURCE_WLD_CAVITY
    combinedSpecular *= cavityTexture.Sample(materialSampler, input.uv).r;
#endif
#ifndef RESOURCE_WLD_OPAQUE
    combinedSpecular *= modulateSpecular ? 1 : rcp(alpha);
#endif
    float3 color = ((separateAmbient ? 0 : diffuse) + directDiffuse) + combinedSpecular;
    float3 ambient = separateAmbient ? diffuse : 0;
#endif
#ifdef RESOURCE_WLD_TF2_PROBE
    // Bound the complete lit result before emission, including separate ambient.
    float3 totalLighting = color + ambient;
    float peakLighting = max(totalLighting.r, max(totalLighting.g, totalLighting.b));
    float lightingScale = lightingLimit * rcp(max(lightingLimit, peakLighting));
    color *= lightingScale;
    ambient *= lightingScale;
#else
    color = (lightingLimit * color) * rcp(max(lightingLimit, max(color.r, max(color.g, color.b))));
#endif
#ifdef RESOURCE_WLD_EMISSION
    float3 emission = emissiveTexture.Sample(materialSampler, surfaceUV).rgb * emissionTint;
#ifdef RESOURCE_WLD_EMISSION_MULTIPLY
    emission *= emissiveMultiplyTexture.Sample(materialSampler, detailUV).rgb;
#endif
#ifdef RESOURCE_WLD_ALPHA_LAYER
    emission *= 1 - layerWeight;
#endif
#ifdef RESOURCE_WLD_OPAQUE
    color += emission;
#else
    color += modulateEmissive <= 0 ? emission / alpha : emission;
#endif
#endif
#ifdef RESOURCE_WLD_SUN
    float fog = fogOpacity(input.world);
    float directionalFog = saturate(fogOrientation.w * (-fogDirectional.w - dot(fogOrientation.xyz, view)));
    float3 fogColor = fogBase.xyz + fogDirectional.xyz * (directionalFog * directionalFog);
#ifdef RESOURCE_WLD_MAPPED_FOG
    fogColor *= fogColorFactor;
#endif
    color += fog * (fogColor - color);
    ambient *= 1 - fog;
#endif
    color *= alpha;
    ambient *= alpha;
    float visibleLuminance = dot(color, luminance);

#ifndef RESOURCE_WLD_UNLIT_TRANS
    float4 outputMotion = 0;
    float2 previousUV = input.previousClip.xy / input.previousClip.w * float2(0.5,-0.5) + 0.5;
    float2 motion = (input.position.xy * inverseTargetSize * inverseViewportScale - previousUV) * 1024;
#ifdef RESOURCE_WLD_OPAQUE
    const float motionAlpha = 1;
#else
    float motionAlpha = saturate((alpha - motionAlphaThreshold) * motionAlphaRamp);
#endif
    outputMotion.xy = motionAlpha * float2(motion.x, asfloat((asuint(motion.y) & 0xffff8000u) | responsive));
    outputMotion.w = motionAlpha;
    float depth = zNear / (input.position.z - viewportDepthMin);
    bool nearField = depth < nearDepthEnd;
    float2 weights = nearField ? focusWeights.xy : focusWeights.zw;
    float focus = saturate(depth * weights.x + weights.y);
#ifdef RESOURCE_WLD_OPAQUE
    const float focusAlpha = 1;
#else
    float focusAlpha = saturate(visibleLuminance * focusLuminance + alpha);
#endif
    float2 dx = ddx_coarse(input.uv) * 4096;
    float2 dy = ddy_coarse(input.uv) * 4096;
    uint mipWord = min(65535u, (uint)max(dot(dx, dx), dot(dy, dy)));
    bool feedback = all((uint2(input.position.xy) & 1u) != 0) && dx.x != 0 && dy.x != 0;

#endif
    Output output;
#ifdef RESOURCE_WLD_UNLIT_TRANS
    output.color = float4(color, alpha);
#else
    output.color = float4(desaturate ? visibleLuminance.xxx : color, alpha);
#endif
#ifndef RESOURCE_WLD_UNLIT_TRANS
    output.ambient = float4(desaturate ? dot(ambient, luminance).xxx : ambient, alpha);
    output.motion = outputMotion;
    output.focus = focusAlpha * float4(nearField ? -focus : focus, -1, 0, 1);
    output.feedback = feedback ? ((materialId & 65535u) << 16u) | mipWord : 0u;
#endif
    return output;
}
