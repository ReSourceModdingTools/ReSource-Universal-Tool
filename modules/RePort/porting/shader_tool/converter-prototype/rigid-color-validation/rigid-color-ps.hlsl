// Experimental authored RGDP color stage.
#ifdef RESOURCE_COLOR_DETAIL_COLOR
Texture2D<float4> detailColorMap : register(t14);
#ifdef RESOURCE_DETAIL_MASK
Texture2D<float4> detailMaskMap : register(t15);
#endif
#endif
Texture2D<float4> albedoMap : register(t0);
#ifdef RESOURCE_TRANSLUCENT_OPACITY_MAP
Texture2D<float4> opacityMap : register(t7);
#endif
#ifdef RESOURCE_SKIN_DETAIL_MASK_REGISTER
Texture2D<float4> detailMaskMap : register(RESOURCE_SKIN_DETAIL_MASK_REGISTER);
#endif
#if defined(RESOURCE_SKIN_DETAIL_OVERLAY) || defined(RESOURCE_SKIN_DETAIL_MULTIPLY)
Texture2D<float4> detailMap : register(t8);
#endif
#ifdef RESOURCE_SKIN_DETAIL_NORMAL
Texture2D<float4> detailNormalMap : register(t9);
#endif
#ifdef RESOURCE_LAYERED_WINDOW
Texture2D<float4> detailColorMap : register(t8);
Texture2D<float4> detailNormalMap : register(t9);
Texture2D<float4> layerBlendMap : register(t12);
Texture2D<float4> albedo2Map : register(t13);
Texture2D<float4> normal2Map : register(t14);
Texture2D<float4> gloss2Map : register(t15);
Texture2D<float4> spec2Map : register(t16);
#endif
#ifdef RESOURCE_SECOND_WARP
Texture2D<float4> warpTexture : register(t11);
#endif
#ifdef RESOURCE_SOURCE_UVS
RESOURCE_SOURCE_UV_TEXTURES
#endif
#ifdef RESOURCE_ALPHA_LAYER
Texture2D<float4> alphaLayer : register(t9);
#endif
Texture2D<float4> normalMap : register(t1);
Texture2D<float4> glossMap : register(t2);
Texture2D<float4> specularMap : register(t3);
#ifdef RESOURCE_COLOR_FLOW
Texture2D<float4> flowMap : register(t9);
#ifdef RESOURCE_FLOW_SECOND
Texture2D<float4> flowSecond : register(t11);
#endif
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
#if defined(RESOURCE_SKIN_COLOR) || defined(RESOURCE_COLOR_AO_CAVITY) || \
    defined(RESOURCE_RIGID_AO_CAVITY) || defined(RESOURCE_COLOR_AO)
Texture2D<float4> aoMap : register(t5);
#endif
#if defined(RESOURCE_SKIN_COLOR) || defined(RESOURCE_COLOR_AO_CAVITY) || \
    defined(RESOURCE_RIGID_AO_CAVITY) || defined(RESOURCE_COLOR_CAVITY)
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
// The UV of each map. A converter overrides them where the source gives its maps different UV sets.
#ifndef RESOURCE_ALBEDO_UV
#define RESOURCE_ALBEDO_UV surfaceUV
#endif
#ifndef RESOURCE_NORMAL_UV
#define RESOURCE_NORMAL_UV input.uv
#endif
#ifndef RESOURCE_GLOSS_UV
#define RESOURCE_GLOSS_UV surfaceUV
#endif
#ifndef RESOURCE_SPECULAR_UV
#define RESOURCE_SPECULAR_UV surfaceUV
#endif
#ifndef RESOURCE_OPACITY_UV
#define RESOURCE_OPACITY_UV opacityUV
#endif
#ifndef RESOURCE_EMISSIVE_UV
#define RESOURCE_EMISSIVE_UV input.uv
#endif
#ifndef RESOURCE_AO_UV
#define RESOURCE_AO_UV surfaceUV
#endif
#ifndef RESOURCE_CAVITY_UV
#define RESOURCE_CAVITY_UV surfaceUV
#endif
cbuffer Material : register(b0) {
#ifdef RESOURCE_LAYERED_WINDOW
    float2 normalUvX : packoffset(c0.x);
    float2 normalUvY : packoffset(c0.z);
    float2 normalUvOffset : packoffset(c1.x);
    float2 detailUvX : packoffset(c1.z);
    float2 detailUvY : packoffset(c2.x);
    float2 detailUvOffset : packoffset(c2.z);
    float layerBlendRamp : packoffset(c7.y);
#endif
#ifdef RESOURCE_SKIN_DETAIL
    float2 detailUvX : packoffset(c0.x);
    float2 detailUvY : packoffset(c0.z);
    float2 detailUvTranslate : packoffset(c1.x);
#endif
#ifdef RESOURCE_TRANSLUCENT
    float opacity : packoffset(c9.x);
    float modulateSpecular : packoffset(c9.y);
    float rimPower : packoffset(c9.z);
    float rimMin : packoffset(c9.w);
    float rimMax : packoffset(c10.x);
    float modulateEmissive : packoffset(c10.y);
    float focusLuminance : packoffset(c12.w);
    float motionDiscardThreshold : packoffset(c13.x);
    float motionAlphaThreshold : packoffset(c13.y);
    float motionAlphaRamp : packoffset(c13.z);
#endif
#ifdef RESOURCE_COMPATIBLE_MODEL
    float fogColorFactor : packoffset(c2.w);
    float opacity : packoffset(c9.x);
#endif
#if defined(RESOURCE_LAYER_UV) || defined(RESOURCE_FLOW_NORMAL) || defined(RESOURCE_FLOW_SECOND) || \
    defined(RESOURCE_SCROLL_DETAIL)
    float2 secondaryUvX : packoffset(c5.x);
    float2 secondaryUvY : packoffset(c5.z);
    float2 secondaryTranslate : packoffset(c6.x);
#endif
#if (defined(RESOURCE_COLOR_DETAIL_NORMAL) && !defined(RESOURCE_DETAIL_BASE_UV)) || defined(RESOURCE_COLOR_FLOW) || \
    defined(RESOURCE_LAYER_UV) || defined(RESOURCE_SURFACE_UV) || defined(RESOURCE_COLOR_DETAIL_COLOR) || \
    defined(RESOURCE_LAYER_SECOND_UV1)
    float2 detailUvX : packoffset(c0.x);
    float2 detailUvY : packoffset(c0.z);
    float2 detailUvTranslate : packoffset(c1.x);
#define RESOURCE_DETAIL_UV_FIELDS 1
#endif
#if defined(RESOURCE_COLOR_LAYERED) || defined(RESOURCE_ALPHA_LAYER)
    float layerBlendRamp : packoffset(c1.z);
#endif
#ifdef RESOURCE_EMISSIVE_MULTIPLY
#ifdef RESOURCE_DETAIL_UV_FIELDS
// The source has one uv1 transform; the emissive multiply consumes the same fields as the surface/detail UV.
#define emissiveUvX detailUvX
#define emissiveUvY detailUvY
#define emissiveScroll detailUvTranslate
#else
    float2 emissiveUvX : packoffset(c0.x);
    float2 emissiveUvY : packoffset(c0.z);
    float2 emissiveScroll : packoffset(c1.x);
#endif
#endif
#if defined(RESOURCE_EMISSIVE_SCREEN_EDGE) || defined(RESOURCE_EMISSIVE_RIM)
    float emissiveEdgeExponent : packoffset(c8.y);
    float emissiveEdgeInner : packoffset(c8.z);
    float emissiveEdgeOuter : packoffset(c8.w);
#endif
#ifdef RESOURCE_SOURCE_UVS
    float4 sourceUvFields[6] : packoffset(c25);
#endif
#if defined(RESOURCE_COLOR_ALBEDO_CUT) || defined(RESOURCE_COLOR_OPACITY_CUT) || \
    defined(RESOURCE_COLOR_VERTEX_ALPHA_CUT)
    float alphaCutoff : packoffset(c11.w);
#endif
#ifdef RESOURCE_COLOR_FLOW
    float2 flowUvX : packoffset(c3.x);
    float2 flowUvY : packoffset(c3.z);
    float2 flowScroll : packoffset(c4.x);
    float2 flowIntensity : packoffset(c7.x);
#ifdef RESOURCE_FLOW_SECOND
    float2 flowSecondIntensity : packoffset(c7.z);
#endif
#endif
#ifdef RESOURCE_ASPECT_V
    float aspectRatioMulV : packoffset(c10.z);
#endif
#ifdef RESOURCE_DISTANCE_FADE
    float2 distanceFade : packoffset(c10.z);
#endif
#ifdef RESOURCE_SECOND_WARP
    float2 distortionStrength : packoffset(c7.x);
#endif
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
#if defined(RESOURCE_EMISSIVE_MULTIPLY) || defined(RESOURCE_COLOR_FLOW) || defined(RESOURCE_SCROLL_DETAIL) || \
    defined(RESOURCE_SOURCE_UVS)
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
#ifdef RESOURCE_TRANSLUCENT
static float opacityMultiplier;
#endif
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
#ifdef RESOURCE_TRANSLUCENT
    opacityMultiplier = model.diffuseModulation.a;
#endif
}
#else
cbuffer Model : register(b3) {
#ifdef RESOURCE_TRANSLUCENT
    float opacityMultiplier : packoffset(c6.w);
#endif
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
#if defined(RESOURCE_VERTEX_COLOR_AO) || defined(RESOURCE_VERTEX_COLOR_TINT) || defined(RESOURCE_VERTEX_COLOR_ALPHA) || \
    defined(RESOURCE_COLOR_LAYERED)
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
#ifndef RESOURCE_TRANSLUCENT_NO_FEEDBACK
    uint feedback : SV_Target3;
#endif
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
    return radiance * (nl * visibility) *
           ((diffuse + bounce * albedo) * albedo + fresnel * spec * specularStrength * cavity);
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
#ifdef RESOURCE_SOURCE_UVS
    RESOURCE_SOURCE_UV_CODE
#endif
#ifdef RESOURCE_SURFACE_UV
    surfaceUV = float2(dot(input.uv, detailUvX), dot(input.uv, detailUvY)) + detailUvTranslate;
#ifdef RESOURCE_SCROLL_DETAIL
    surfaceUV += detailUvTranslate * (time - 1);
#endif
#endif
#ifdef RESOURCE_COLOR_LAYERED
    float2 maskUV = input.uv, layerUV = input.uv;
#ifdef RESOURCE_LAYER_SECOND_UV1
    layerUV = float2(dot(input.uv, detailUvX), dot(input.uv, detailUvY)) + detailUvTranslate;
#endif
#ifdef RESOURCE_LAYER_UV
    maskUV = float2(dot(input.uv, detailUvX), dot(input.uv, detailUvY)) + detailUvTranslate;
    layerUV = float2(dot(input.uv, secondaryUvX), dot(input.uv, secondaryUvY)) + secondaryTranslate;
#endif
#endif
#ifdef RESOURCE_COLOR_FLOW
    float2 baseUV = float2(dot(input.uv, detailUvX), dot(input.uv, detailUvY)) + detailUvTranslate;
    float2 flowUV = float2(dot(input.uv, flowUvX), dot(input.uv, flowUvY)) + flowScroll * time;
    float2 warp = (flowMap.Sample(materialSampler, flowUV).rg * 2 - 1) * flowIntensity;
#ifdef RESOURCE_FLOW_SECOND
    float2 otherUV = float2(dot(input.uv, secondaryUvX), dot(input.uv, secondaryUvY)) + secondaryTranslate * time;
    warp += (flowSecond.Sample(materialSampler, otherUV).rg * 2 - 1) * flowSecondIntensity;
#endif
#ifdef RESOURCE_FLOW_NORMAL
    baseUV += detailUvTranslate * (time - 1);
    float2 normalUV = float2(dot(input.uv, secondaryUvX), dot(input.uv, secondaryUvY))
                    + secondaryTranslate * time + warp * float2(secondaryUvX.x, secondaryUvY.y);
#endif
    surfaceUV = baseUV + warp * float2(detailUvX.x, detailUvY.y);
#endif
#ifdef RESOURCE_ASPECT_V
    surfaceUV.y *= aspectRatioMulV;
#endif
#ifdef RESOURCE_SECOND_WARP
    surfaceUV += (warpTexture.Sample(materialSampler, surfaceUV).rg * 2 - 1) * distortionStrength;
#endif
    float4 albedoSample = albedoMap.Sample(materialSampler, RESOURCE_ALBEDO_UV);
#ifdef RESOURCE_RIM_FADE
    float edgeFactor = max(0, 1 - abs(dot(normalize(input.normal), -normalize(input.relativeWorld))));
    albedoSample.a *= max(0, mad(pow(edgeFactor,rimPower),rimMax-rimMin,rimMin));
#endif
#ifdef RESOURCE_DISTANCE_FADE
    albedoSample.a *= saturate(length(input.relativeWorld)*distanceFade.x+distanceFade.y);
#endif
#ifdef RESOURCE_ALPHA_LAYER
    albedoSample.a *= saturate(input.modulation.a * (1 + layerBlendRamp) +
                               alphaLayer.Sample(materialSampler, surfaceUV).r * layerBlendRamp - layerBlendRamp);
#endif
#ifdef RESOURCE_COLOR_LAYERED
    float layerMask = layerMaskMap.Sample(materialSampler, maskUV).r;
    float layerWeight =
        saturate(input.modulation.a * (1 + layerBlendRamp) + layerMask * layerBlendRamp - layerBlendRamp);
    albedoSample.rgb = lerp(albedoSample.rgb, albedo2Map.Sample(materialSampler, layerUV).rgb, layerWeight);
#endif
#if defined(RESOURCE_COLOR_OPACITY_CUT)
    clip(mad(albedoSample.a, opacityMap.Sample(materialSampler, surfaceUV).r, -alphaCutoff));
#elif defined(RESOURCE_COLOR_VERTEX_ALPHA_CUT)
    clip(mad(albedoSample.a, input.modulation.a, -alphaCutoff));
#elif defined(RESOURCE_COLOR_ALBEDO_CUT)
    clip(albedoSample.a - alphaCutoff);
#endif
#ifdef RESOURCE_LAYERED_WINDOW
    float2 normalUv = float2(dot(input.uv, normalUvX), dot(input.uv, normalUvY)) + normalUvOffset;
    float2 detailUv = float2(dot(input.uv, detailUvX), dot(input.uv, detailUvY)) + detailUvOffset;
    float blend = layerBlendMap.Sample(materialSampler, input.uv).r;
    float vertexWeight = input.modulation.a;
    float layer = saturate(mad(layerBlendRamp, blend, -layerBlendRamp)
                           + mad(layerBlendRamp, vertexWeight, vertexWeight));
    float4 secondaryAlbedo = albedo2Map.Sample(materialSampler, input.uv);
    float3 detailColor = saturate(detailColorMap.Sample(materialSampler, detailUv).rgb - 0.00196078431);
    float3 albedo = 2 * (lerp(albedoSample.rgb, secondaryAlbedo.rgb, layer) * detailColor * tint);
#elif defined(RESOURCE_SKIN_DETAIL)
    float2 detailUv = float2(dot(input.uv, detailUvX), dot(input.uv, detailUvY)) + detailUvTranslate;
#ifdef RESOURCE_SKIN_DETAIL_MASK_REGISTER
    float mask = detailMaskMap.Sample(materialSampler, input.uv).r;
#endif
#if defined(RESOURCE_SKIN_DETAIL_OVERLAY) || defined(RESOURCE_SKIN_DETAIL_MULTIPLY)
    float3 detail = saturate(detailMap.Sample(materialSampler, detailUv).rgb - 0.00196078431);
#endif
#ifdef RESOURCE_SKIN_DETAIL_OVERLAY
    float3 base = sqrt(albedoSample.rgb);
    detail = mad(mask, detail - 0.5, 0.5);
    float3 lower = 2 * detail * base;
    float3 upper = 1 - (2 * (1 - detail)) * (1 - base);
    float3 overlay = float3(detail.r < 0.5 ? lower.r : upper.r,
                            detail.g < 0.5 ? lower.g : upper.g,
                            detail.b < 0.5 ? lower.b : upper.b);
    float3 albedo = tint * (overlay * overlay);
#elif defined(RESOURCE_SKIN_DETAIL_MULTIPLY)
    float3 albedo = 2 * (albedoSample.rgb * detail * tint);
#else
    float3 albedo = tint * albedoSample.rgb;
#endif
#else
    float3 albedo = tint * albedoSample.rgb;
#endif
#ifdef RESOURCE_TRANSLUCENT
#ifdef RESOURCE_SURFACE_UV
    float2 opacityUV = surfaceUV;
#else
    float2 opacityUV = input.uv;
#endif
#ifdef RESOURCE_LAYERED_WINDOW
    float alpha = lerp(albedoSample.a * opacityMap.Sample(materialSampler, RESOURCE_OPACITY_UV).r, secondaryAlbedo.a, layer);
#else
#ifdef RESOURCE_TRANSLUCENT_OPACITY_MAP
    float alpha = opacityMap.Sample(materialSampler, RESOURCE_OPACITY_UV).r * albedoSample.a;
#else
    float alpha = albedoSample.a;
#endif
#ifdef RESOURCE_VERTEX_COLOR_ALPHA
    alpha *= input.modulation.a;
#endif
#endif
    alpha *= opacity * opacityMultiplier;
#ifdef RESOURCE_TRANSLUCENT_ENTITY_FADE
    float viewEdge = max(0, 1 - abs(dot(normalize(input.normal), -normalize(input.relativeWorld))));
    alpha *= max(0, mad(pow(viewEdge, rimPower), rimMax - rimMin, rimMin));
#endif
    if (modulateSpecular == 0 || modulateEmissive == 0) alpha = max(alpha, 1e-5);
#ifdef RESOURCE_TRANSLUCENT_ALPHA_DISCARD
    if (motionDiscardThreshold != 0) clip(alpha - motionDiscardThreshold);
#endif
#ifdef RESOURCE_TRANSLUCENT_PREMULTIPLIED
    float specularAlpha = modulateSpecular != 0 ? alpha : 1;
#else
    float specularAlpha = modulateSpecular != 0 ? 1 : rcp(alpha);
#endif
#endif
#ifdef RESOURCE_TF_ENTITY_DIFFUSE
    albedo *= entityColor;
#endif
#ifdef RESOURCE_COLOR_DETAIL_COLOR
    float2 detailColorUV = float2(dot(input.uv, detailUvX), dot(input.uv, detailUvY)) + detailUvTranslate;
#ifdef RESOURCE_SCROLL_DETAIL
    detailColorUV = float2(dot(input.uv, secondaryUvX), dot(input.uv, secondaryUvY)) + secondaryTranslate * time;
#endif
#ifdef RESOURCE_DETAIL_COLOR_UV
    detailColorUV = RESOURCE_DETAIL_COLOR_UV;
#endif
    float3 detailMultiplier = 2 * saturate(detailColorMap.Sample(materialSampler, detailColorUV).rgb - (1.0 / 510.0));
#ifdef RESOURCE_DETAIL_MASK
    detailMultiplier = lerp(1,detailMultiplier,detailMaskMap.Sample(materialSampler,input.uv).r);
#endif
    albedo *= detailMultiplier;
#endif
#ifdef RESOURCE_VERTEX_COLOR_TINT
    albedo *= input.modulation.rgb;
#endif
#ifdef RESOURCE_COLOR_UNLIT
    float3 view = -normalize(input.relativeWorld);
    float3 color = albedo;
#ifdef RESOURCE_COLOR_EMISSIVE
#ifdef RESOURCE_SOURCE_UVS
    float3 emissive = emissiveMap.Sample(materialSampler, RESOURCE_EMISSIVE_UV).rgb;
#else
    float3 emissive = emissiveMap.Sample(materialSampler, surfaceUV).rgb;
#endif
#endif
    float3 ambient = 0;
#else
#ifdef RESOURCE_COLOR_GEOMETRIC_NORMAL
    float3 normal = normalize(input.normal);
#else
#ifdef RESOURCE_FLOW_NORMAL
    float2 perturbation = normalMap.Sample(materialSampler, normalUV).xy * 2.86766052 - 1.43945312;
#else
#ifdef RESOURCE_LAYERED_WINDOW
    float2 basePerturbation = normalMap.Sample(materialSampler, normalUv).xy * 2.86766052 - 1.43945312;
    float2 secondaryPerturbation = normal2Map.Sample(materialSampler, input.uv).xy * 2.86766052 - 1.43945312;
    float2 perturbation = lerp(basePerturbation, secondaryPerturbation, layer);
    perturbation = mad(detailNormalMap.Sample(materialSampler, detailUv).xy, 2.86766052, perturbation) - 1.43945312;
#else
    float2 perturbation = normalMap.Sample(materialSampler, RESOURCE_NORMAL_UV).xy * 2.86766052 - 1.43945312;
#endif
#ifdef RESOURCE_SKIN_DETAIL_NORMAL
    float2 detailNormal = detailNormalMap.Sample(materialSampler, detailUv).xy;
#ifdef RESOURCE_SKIN_DETAIL_MASK_REGISTER
    perturbation = mad(detailNormal * 2.86766052 - 1.43945312, mask, perturbation);
#else
    perturbation = mad(detailNormal, 2.86766052, perturbation) - 1.43945312;
#endif
#endif
#endif
#ifdef RESOURCE_COLOR_DETAIL_NORMAL
#ifdef RESOURCE_DETAIL_BASE_UV
    float2 detailUV = input.uv;
#else
    float2 detailUV = float2(dot(input.uv, detailUvX), dot(input.uv, detailUvY)) + detailUvTranslate;
#endif
#ifdef RESOURCE_FLOW_NORMAL
    detailUV = surfaceUV;
#endif
#ifdef RESOURCE_SCROLL_DETAIL
    detailUV = float2(dot(input.uv, secondaryUvX), dot(input.uv, secondaryUvY)) + secondaryTranslate * time;
#endif
    perturbation += detailNormalMap.Sample(materialSampler, detailUV).rg * 2.86766052 - 1.43945312;
#endif
#ifdef RESOURCE_COLOR_LAYERED
    float2 secondNormal = normal2Map.Sample(materialSampler, layerUV).rg * 2.86766052 - 1.43945312;
    perturbation = lerp(perturbation, secondNormal, layerWeight);
#endif
    float3 normal = normalize(input.normal + perturbation.x * input.tangent + perturbation.y * input.bitangent);
#endif
    float3 view = -normalize(input.relativeWorld);
    float surfaceGloss = glossMap.Sample(materialSampler, RESOURCE_GLOSS_UV).r;
#ifdef RESOURCE_LAYERED_WINDOW
    surfaceGloss = lerp(surfaceGloss, gloss2Map.Sample(materialSampler, input.uv).r, layer);
#endif
#ifdef RESOURCE_COLOR_LAYERED
    surfaceGloss = lerp(surfaceGloss, gloss2Map.Sample(materialSampler, layerUV).r, layerWeight);
#endif
    float roughness = max(0.04, 1 - surfaceGloss);
    float3 specular = specularMap.Sample(materialSampler, RESOURCE_SPECULAR_UV).rgb;
#ifdef RESOURCE_LAYERED_WINDOW
    specular = lerp(specular, spec2Map.Sample(materialSampler, input.uv).rgb, layer);
#endif
#ifdef RESOURCE_COLOR_LAYERED
    specular = lerp(specular, specular2Map.Sample(materialSampler, layerUV).rgb, layerWeight);
#endif
#if defined(RESOURCE_SKIN_COLOR) || defined(RESOURCE_COLOR_AO_CAVITY) || \
    defined(RESOURCE_RIGID_AO_CAVITY) || defined(RESOURCE_COLOR_AO)
    float ao = aoMap.Sample(materialSampler, RESOURCE_AO_UV).r;
#else
    const float ao = 1;
#endif
#if defined(RESOURCE_SKIN_COLOR) || defined(RESOURCE_COLOR_AO_CAVITY) || \
    defined(RESOURCE_RIGID_AO_CAVITY) || defined(RESOURCE_COLOR_CAVITY)
    float cavity = cavityMap.Sample(materialSampler, RESOURCE_CAVITY_UV).r;
#else
    const float cavity = 1;
#endif
#if defined(RESOURCE_SKIN_COLOR) || defined(RESOURCE_COLOR_EMISSIVE)
    float3 emissive = emissiveMap.Sample(materialSampler, RESOURCE_EMISSIVE_UV).rgb;
#endif
#ifdef RESOURCE_RIGID_AO_CAVITY
#ifdef RESOURCE_TF_RGB_AO
    float3 ambientOcclusion = min(aoMap.Sample(materialSampler, RESOURCE_AO_UV).rgb, cavity);
#else
    float ambientOcclusion = min(ao, cavity);
#endif
    float probeOcclusion = min(ao, cavity);
    float directSpecularOcclusion = 1;
    float directOcclusion = cavity;
#else
#ifdef RESOURCE_TF_RGB_AO
    float3 ambientOcclusion = aoMap.Sample(materialSampler, RESOURCE_AO_UV).rgb;
#else
    float ambientOcclusion = ao;
#endif
    float probeOcclusion = cavity;
    float directSpecularOcclusion = cavity;
    const float directOcclusion = 1;
#endif
#ifdef RESOURCE_TRANSLUCENT
    directSpecularOcclusion *= specularAlpha;
    probeOcclusion *= specularAlpha;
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
    float3 ambientSH =
        max(0, float3(dot(ambientR, ambientInput), dot(ambientG, ambientInput), dot(ambientB, ambientInput)));
#if !defined(RESOURCE_TF2_DIRECT_AMBIENT_SH) || defined(RESOURCE_SKIN_COLOR)
    ambientSH *= saturate(dot(normal, normalize(input.normal)));
#endif
    float3 diffuse = (albedo * (ambientSH + skyColor * skyVisibility)) * ambientOcclusion;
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
#ifdef RESOURCE_TF2_UBER_BRDF
    // TF2 bounds the complete lit result before emission. S3 may split diffuse
    // ambient into its SSAO target; apply the SAME scale to both MRT terms so
    // recombining them retains the source bound instead of bypassing it.
    float3 totalLighting = color + ambient;
    float lightingScale =
        lightingLimit * rcp(max(lightingLimit, max(totalLighting.r, max(totalLighting.g, totalLighting.b))));
    color *= lightingScale;
    ambient *= lightingScale;
#else
    color = (lightingLimit * color) * rcp(max(lightingLimit, max(color.r, max(color.g, color.b))));
#endif
#if defined(RESOURCE_SKIN_COLOR) || defined(RESOURCE_COLOR_EMISSIVE)
#ifdef RESOURCE_EMISSIVE_MULTIPLY
#ifdef RESOURCE_EMISSIVE_MULTIPLY_UV
    emissive *= emissiveMultiplyMap.Sample(materialSampler, RESOURCE_EMISSIVE_MULTIPLY_UV).rgb;
#else
#ifdef RESOURCE_EMISSIVE_SCREEN_EDGE
    float2 emissiveUv = input.position.xy * inverseTargetSize;
#else
    float2 emissiveUv = input.uv;
#endif
    emissiveUv = mad(emissiveScroll, time, float2(dot(emissiveUv, emissiveUvX), dot(emissiveUv, emissiveUvY)));
    emissive *= emissiveMultiplyMap.Sample(materialSampler, emissiveUv).rgb;
#endif
#endif
#if defined(RESOURCE_EMISSIVE_SCREEN_EDGE) || defined(RESOURCE_EMISSIVE_RIM)
    float grazingEdge = max(0, 1 - abs(dot(normalize(input.normal), view)));
    emissive *= max(0, lerp(emissiveEdgeInner, emissiveEdgeOuter, pow(grazingEdge, emissiveEdgeExponent)));
#endif
#ifdef RESOURCE_TF_ENTITY_EMISSIVE
    emissive *= entityColor;
#endif
#if defined(RESOURCE_TRANSLUCENT) && defined(RESOURCE_TRANSLUCENT_PREMULTIPLIED)
    color += emissive * emissiveTint * (modulateEmissive > 0 ? alpha : 1);
#elif defined(RESOURCE_TRANSLUCENT)
    color += emissive * emissiveTint * (modulateEmissive != 0 ? 1 : rcp(alpha));
#else
    color += emissive * emissiveTint;
#endif
#endif
    float fog = fogOpacity(input.relativeWorld);
    float directionalFog = saturate(fogOrientation.w * (-fogDirectional.w - dot(fogOrientation.xyz, view)));
    float3 fogColor = fogBase.xyz + fogDirectional.xyz * (directionalFog * directionalFog);
#ifdef RESOURCE_COMPATIBLE_MODEL
    fogColor *= fogColorFactor;
#endif
#ifdef RESOURCE_TRANSLUCENT_ADDITIVE
    color = mad(fog, -color, color);
#else
    color += fog * (fogColor - color);
#endif
    ambient *= 1 - fog;
#if defined(RESOURCE_TRANSLUCENT) && !defined(RESOURCE_TRANSLUCENT_PREMULTIPLIED)
    color *= alpha;
    ambient *= alpha;
#endif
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
    Output output;
#ifdef RESOURCE_TRANSLUCENT
    output.color = float4(desaturate ? dot(color, luminance).xxx : color, alpha);
    output.ambient = float4(desaturate ? dot(ambient, luminance).xxx : ambient, alpha);
#ifdef RESOURCE_TRANSLUCENT_ADDITIVE
    float motionCoverage = max(output.color.r, max(output.color.g, output.color.b));
#else
    float motionCoverage = alpha;
#endif
    float motionAlpha = saturate((motionCoverage - motionAlphaThreshold) * motionAlphaRamp);
    output.motion = float4(motionAlpha * float2(motion.x, asfloat((asuint(motion.y) & 0xffff8000u) | responsive)),
                           0, motionAlpha);
    output.focus = saturate(dot(color, luminance) * focusLuminance + alpha)
                 * float4(nearField ? -focus : focus, -1, 0, 1);
#else
    output.color = float4(desaturate ? dot(color, luminance).xxx : color, 1);
    output.ambient = float4(desaturate ? dot(ambient, luminance).xxx : ambient, 1);
    output.motion = float4(motion.x, asfloat((asuint(motion.y) & 0xffff8000u) | responsive), 0, 1);
    output.focus = float4(nearField ? -focus : focus, -1, 0, 1);
#endif
#ifndef RESOURCE_TRANSLUCENT_NO_FEEDBACK
    output.feedback = feedback ? ((materialId & 65535u) << 16u) | mipWord : 0u;
#endif
    return output;
}


