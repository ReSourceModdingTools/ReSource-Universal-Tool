// Authored proxy translation, using the established Season 3 SKNP output ABI.
// Experimental multiply-layer composition; no TF|2 pixel-parity claim.
#if SECONDARY_LAYERS
Texture2DArray<float4> artwork : register(t0);
#else
Texture2D<float4> artwork : register(t0);
#endif
#if ATLAS_LAYERS
Texture2DArray<float4> noiseAtlas : register(t8);
#else
Texture2D<float4> noiseAtlas : register(t8);
#endif
#if PROXY_DEPTH_EDGE
Texture2D<float4> sceneDepth : register(t73);
#endif
SamplerState materialSampler : register(s2);
#if RESOURCE_LIVE_MATERIAL
// port_vmt_live.py: 2 rows for each layer transform, color and alpha of each layer, alpha of the material.
cbuffer LiveMaterial : register(b0) {
    float4 liveValues[7];
};
float2 liveTransform(float2 uv,uint row) {
    return float2(dot(liveValues[row].xyw,float3(uv,1)),dot(liveValues[row+1].xyw,float3(uv,1)));
}
#endif
cbuffer Camera : register(b2) {
    float gameTime : packoffset(c0.x);
    float2 reciprocalTargetSize : packoffset(c38.z);
#if PROXY_DEPTH_EDGE
    float depthScale : packoffset(c41.z);
    float depthOrigin : packoffset(c42.x);
#endif
#if PROXY_TSAA_RESPONSIVE || PROXY_OPAQUE_ZNEAR
    float2 reciprocalViewportScale : packoffset(c43.z);
#endif
};
#ifdef RESOURCE_INSTANCED
static float4 entityModulation;
void selectModel(uint instanceID) {
    ModelInstance model = instanceModels[instanceID];
    entityModulation = model.diffuseModulation;
}
#else
cbuffer Model : register(b3) {
    float4 entityModulation : packoffset(c6);
};
#endif
#ifdef BOUND_PROXY_WRITES
struct BoundProxySample {
    float2 translation;
    float opacity;
    uint writes;
    uint generation;
#if BOUND_PROXY_WRITES == 5
    float3 tint;
#else
    uint3 padding;
#endif
};
cbuffer BoundProxyCommand : register(b13) {
    uint4 proxyCommand;
    BoundProxySample ordinaryProxySample;
};
#ifdef BOUND_PROXY_INSTANCED
StructuredBuffer<BoundProxySample> boundProxyRows : register(t127);
#endif
#endif
#if PROXY_HEATSINK_PHASE
cbuffer HeatSinkPhase : register(b13) {
    uint heatSinkCookie : packoffset(c0.x);
    uint heatSinkCooling : packoffset(c0.y);
    float heatSinkStartTime : packoffset(c0.z);
};
#endif
#if PROXY_CAMERA_MONITOR
cbuffer CameraMonitorCommand : register(b13) {
    uint4 cameraMonitorCommand;
};
Texture2D<float4> monitorCameraFeed : register(t127);
#endif
struct Input {
#if PROXY_WORLD_GRID
    float2 uv : TEXCOORD0;
    float2 lightmapUV : TEXCOORD5;
    float4 vertexModulation : TEXCOORD3;
    float3 position : TEXCOORD4;
    float3 normal : NORMAL;
    float3 tangent : TANGENT;
    float3 binormal : BINORMAL;
    float4 previous : TEXCOORD6;
    nointerpolation uint cubemap : CUBEMAP_ID;
    float4 screen : SV_Position;
#else
    centroid float2 uv : TEXCOORD0;
#if PROXY_VERTEX_COLOR || PROXY_VERTEX_ALPHA || PROXY_EDGE_COLOR_STREAM
    centroid float4 vertexModulation : TEXCOORD3;
#endif
#if PROXY_GODRAY
    centroid float4 positionAndRay : TEXCOORD4;
#else
    centroid float3 position : TEXCOORD4;
#endif
#if !PROXY_RIGID || PROXY_EDGE_NO_MODULATION || \
    ((PROXY_GODRAY || PROXY_RIGID_FRESNEL || PROXY_DEPTH_EDGE) && (FRESNEL || FRESNEL2))
    centroid float3 normal : NORMAL;
#endif
    centroid float4 previous : TEXCOORD6;
    float4 screen : SV_Position;
#endif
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
#if EXTENDED_LAYERS
float2 transformLayer(float2 uv,float2 scale,float2 center,float rotation,float2 translation) {
    uv=(uv-center)*scale;
    float sn,cs;sincos(rotation,sn,cs);
    return float2(uv.x*cs-uv.y*sn,uv.x*sn+uv.y*cs)+center+translation;
}
float layerFresnel(float facing,float sharpness,float inner,float outer) {
    // The curve of the UnlitTwoTexture pixel shader, the same in both games.
    float edge=1-abs(facing);
    float squared=edge*edge;
    return lerp(inner,outer,squared*lerp(1,squared,saturate(sharpness)));
}
#endif
float temporalNoise(float time,uint salt) {
    uint seed=uint(floor(time*60.0))+salt;
    seed^=seed>>16;seed*=0x7feb352du;seed^=seed>>15;seed*=0x846ca68bu;seed^=seed>>16;
    return float(seed&0x00ffffffu)/16777216.0;
}
float4 sampleArtwork(float2 uv, float time) {
#if SECONDARY_LAYERS
    // 1 layer per frame, with its mips. The sampler repeats; a clamped axis stays half a texel inside.
#if !SECONDARY_WRAP_S
    uv.x=clamp(uv.x,0.5/SECONDARY_TEXELS_U,1-0.5/SECONDARY_TEXELS_U);
#endif
#if !SECONDARY_WRAP_T
    uv.y=clamp(uv.y,0.5/SECONDARY_TEXELS_V,1-0.5/SECONDARY_TEXELS_V);
#endif
#if SECONDARY_ANIMATION
    float layer=fmod(floor(time*SECONDARY_FPS),SECONDARY_FRAMES);
#else
    float layer=0;
#endif
    return artwork.Sample(materialSampler,float3(uv,layer));
#elif SECONDARY_ATLAS
#if SECONDARY_WRAP_S
    uv.x=frac(uv.x);
#else
    uv.x=saturate(uv.x);
#endif
#if SECONDARY_WRAP_T
    uv.y=frac(uv.y);
#else
    uv.y=saturate(uv.y);
#endif
    float2 origin=float2(SECONDARY_ORIGIN_U,SECONDARY_ORIGIN_V);
#if SECONDARY_ANIMATION
    uint frame=uint(fmod(floor(time*SECONDARY_FPS),SECONDARY_FRAMES));
    float2 cell=float2(frame%uint(SECONDARY_COLUMNS),frame/uint(SECONDARY_COLUMNS));
    origin+=cell*float2(SECONDARY_STEP_U,SECONDARY_STEP_V);
#endif
    uv=origin+uv*float2(SECONDARY_FRAME_U,SECONDARY_FRAME_V);
    return artwork.SampleLevel(materialSampler,uv,0);
#else
    return artwork.Sample(materialSampler,uv);
#endif
}
#ifdef RESOURCE_PROXY_PROGRAM
float proxyWrap(float value, float lower, float upper) {
    if (upper <= lower)
        return lower;
    float turns=(value-lower)/(upper-lower);
    float wrapped=turns-trunc(turns)+(turns<0 ? 1 : 0);
    return lower+wrapped*(upper-lower);
}
float proxyRandom(float time, uint stream) {
    uint seed=uint(floor(time*60.0))+0x9e3779b9u*(stream+1u);
    seed^=seed>>16;seed*=0x7feb352du;seed^=seed>>15;seed*=0x846ca68bu;seed^=seed>>16;
    return float(seed&0x00ffffffu)/16777216.0;
}
float proxyGaussian(float time, uint stream, float mean, float width, float lower, float upper) {
    float u=max(proxyRandom(time,stream),1.0/16777216.0);
    float v=proxyRandom(time,stream+1u);
    float normal=sqrt(-2*log(u))*cos(6.283185307179586*v);
    return clamp(mean+width*normal,min(lower,upper),max(lower,upper));
}
#endif
Output main(Input input) {
#ifdef RESOURCE_INSTANCED
    selectModel(input.instanceID);
#endif
    float time=max(0,gameTime);
#ifdef RESOURCE_PROXY_PROGRAM
    RESOURCE_PROXY_PROGRAM
#endif
#ifdef BOUND_PROXY_WRITES
    if (proxyCommand.x != 0x31545052 || proxyCommand.y == 0)
        discard;
#ifdef BOUND_PROXY_INSTANCED
    uint proxyRowCount, proxyStride;
    boundProxyRows.GetDimensions(proxyRowCount,proxyStride);
    if (input.instanceID >= proxyRowCount || proxyStride != 32)
        discard;
    BoundProxySample boundProxySample = boundProxyRows[input.instanceID];
#else
    BoundProxySample boundProxySample = ordinaryProxySample;
#endif
    if (boundProxySample.generation != proxyCommand.y || boundProxySample.writes != BOUND_PROXY_WRITES)
        discard;
    float boundProxyAlpha=boundProxySample.opacity;
#if BOUND_PROXY_WRITES == 5
    float3 boundLayer1Tint=boundProxySample.tint;
    if (!isfinite(boundProxyAlpha) || boundProxyAlpha<0 || boundProxyAlpha>1 ||
        any(!isfinite(boundLayer1Tint)) || any(boundLayer1Tint<0) || any(boundLayer1Tint>1))
        discard;
#endif
#elif PROXY_HEATSINK_PHASE
    if (heatSinkCookie != 0x31505348u || heatSinkCooling > 1 || !isfinite(heatSinkStartTime))
        discard;
    float timeSinceChange = gameTime - heatSinkStartTime;
    float boundProxyAlpha = heatSinkCooling != 0 ? 1 - saturate((timeSinceChange - 3) / 6) :
                                                  saturate((timeSinceChange - 1) / 5);
#else
#define boundProxyAlpha GLOBAL_ALPHA
#endif
    float2 uv=input.uv;
#if SCREEN_SQUARE
    // Equal pixel frequencies on X/Y, normalized to the target height.
    uv=input.screen.xy*reciprocalTargetSize.y;
#endif
#if EXTENDED_LAYERS
    float2 baseTranslation=float2(LAYER1_TRANSLATE_U,LAYER1_TRANSLATE_V);
#if BOUND_PROXY_WRITES & 2
    baseTranslation=boundProxySample.translation;
#endif
#if LIVE_TRANSFORM1
    uv=liveTransform(uv,0);
#else
    uv=transformLayer(uv,float2(LAYER1_SCALE_U,LAYER1_SCALE_V),float2(LAYER1_CENTER_U,LAYER1_CENTER_V),
                      LAYER1_ROTATION,baseTranslation+
                      lerp(float2(LAYER1_NOISE_MIN_U,LAYER1_NOISE_MIN_V),float2(LAYER1_NOISE_MAX_U,LAYER1_NOISE_MAX_V),
                           float2(temporalNoise(time,17),temporalNoise(time,31))));
#endif
#endif
#if PROXY_CAMERA_MONITOR
    uint cameraWidth, cameraHeight;
    monitorCameraFeed.GetDimensions(cameraWidth,cameraHeight);
    if (cameraMonitorCommand.x != 0x31544352u || any(cameraMonitorCommand.yzw != 0)
        || cameraWidth == 0 || cameraHeight == 0)
        discard;
    float2 inset=0.5/float2(cameraWidth,cameraHeight);
    float4 noise=monitorCameraFeed.SampleLevel(materialSampler,clamp(uv,inset,1-inset),0);
#else
    float2 direction=float2(cos(PROXY_ANGLE),sin(PROXY_ANGLE));
    float2 unwrapped=uv*PROXY_SCALE+frac(time*PROXY_RATE*direction);
#if WRAP_S
    uv.x=frac(unwrapped.x);
#else
    uv.x=saturate(unwrapped.x);
#endif
#if WRAP_T
    uv.y=frac(unwrapped.y);
#else
    uv.y=saturate(unwrapped.y);
#endif
#if ATLAS_STILL || ATLAS_LAYERS
    // A frame without gutters keeps its mips and repeats through the sampler; a clamped axis stays half a texel inside.
#if WRAP_S
    uv.x=unwrapped.x;
#else
    uv.x=clamp(unwrapped.x,0.5/FRAME_TEXELS_U,1-0.5/FRAME_TEXELS_U);
#endif
#if WRAP_T
    uv.y=unwrapped.y;
#else
    uv.y=clamp(unwrapped.y,0.5/FRAME_TEXELS_V,1-0.5/FRAME_TEXELS_V);
#endif
#if ATLAS_LAYERS
    float4 noise=noiseAtlas.Sample(materialSampler,float3(uv,fmod(floor(time*PROXY_FPS),ATLAS_FRAMES)));
#else
    float4 noise=noiseAtlas.Sample(materialSampler,uv);
#endif
#else
    uint frame=uint(fmod(floor(time*PROXY_FPS),ATLAS_FRAMES));
    float2 cell=float2(frame%uint(ATLAS_COLUMNS),frame/uint(ATLAS_COLUMNS));
    float2 atlasUV=float2(ORIGIN_U,ORIGIN_V)+cell*float2(STEP_U,STEP_V)+uv*float2(FRAME_U,FRAME_V);
    // The atlas has one mip and wrap gutters. Explicit LOD avoids anisotropic
    // footprints reaching another frame beyond its one-texel gutter.
    float4 noise=noiseAtlas.SampleLevel(materialSampler,atlasUV,0);
#endif
#endif
#if EXTENDED_LAYERS
    float2 uv2=input.uv;
#if SCREEN_SQUARE2
    uv2=input.screen.xy*reciprocalTargetSize.y;
#endif
#if LIVE_TRANSFORM2
    uv2=liveTransform(uv2,2);
#else
    uv2=transformLayer(uv2,float2(LAYER2_SCALE_U,LAYER2_SCALE_V),float2(LAYER2_CENTER_U,LAYER2_CENTER_V),
                       LAYER2_ROTATION,float2(LAYER2_TRANSLATE_U,LAYER2_TRANSLATE_V)+
                       lerp(float2(LAYER2_NOISE_MIN_U,LAYER2_NOISE_MIN_V),float2(LAYER2_NOISE_MAX_U,LAYER2_NOISE_MAX_V),
                            float2(temporalNoise(time,47),temporalNoise(time,61))));
#endif
    uv2=uv2*LAYER2_SCROLL_SCALE+frac(time*LAYER2_RATE*float2(cos(LAYER2_ANGLE),sin(LAYER2_ANGLE)));
    float4 art=sampleArtwork(uv2,time);
#else
    float4 art=sampleArtwork(input.uv,time);
#endif
#if PROXY_SINGLE_LAYER
    art = float4(1,1,1,1);
#endif
    // One value per temporal tick, shared across the entire object. Source
    // UniformNoise is per-bind CPU RNG; this deterministic GPU sequence differs.
    uint seed=uint(floor(time*60.0))+0x9e3779b9u;
    seed^=seed>>16;seed*=0x7feb352du;seed^=seed>>15;seed*=0x846ca68bu;seed^=seed>>16;
    float random=float(seed&0x00ffffffu)/16777216.0;
    float modulation=lerp(PROXY_MIN,PROXY_MAX,random);
    // The native path also modulates by per-instance RGBA. In particular,
    // zero entity opacity must suppress the ordinary material draw for
    // gameplay effects that render the model through a separate highlight.
    float4 instance=saturate(entityModulation);
#if !ALLOW_DIFFUSE_MODULATION
    instance.rgb=1;
#endif
#if PROXY_VERTEX_COLOR
    instance.rgb*=input.vertexModulation.rgb;
#endif
#if PROXY_VERTEX_ALPHA
    instance.a*=input.vertexModulation.a;
#endif
#if EXTENDED_LAYERS
    float fade1=1,fade2=1;
#if FRESNEL || FRESNEL2
#if PROXY_GODRAY
    float facing=dot(input.normal,-normalize(input.positionAndRay.xyz));
#elif PROXY_RIGID_FRESNEL || PROXY_DEPTH_EDGE
    float facing=dot(input.normal,-normalize(input.position));
#else
    float facing=dot(normalize(input.normal),-normalize(input.position));
#endif
#if FRESNEL
    fade1=layerFresnel(facing,LAYER1_FRESNEL_SHARPNESS,LAYER1_FRESNEL_INNER,LAYER1_FRESNEL_OUTER);
#endif
#if FRESNEL2 || (!defined(FRESNEL2) && FRESNEL)
    fade2=layerFresnel(facing,LAYER2_FRESNEL_SHARPNESS,LAYER2_FRESNEL_INNER,LAYER2_FRESNEL_OUTER);
#endif
#endif
#if BOUND_PROXY_WRITES == 5
    float4 layer1=float4(noise.rgb*boundLayer1Tint,noise.a);
#else
    float4 layer1=float4(noise.rgb*float3(LAYER1_TINT_R,LAYER1_TINT_G,LAYER1_TINT_B),noise.a);
#endif
    float4 layer2=float4(art.rgb*float3(LAYER2_TINT_R,LAYER2_TINT_G,LAYER2_TINT_B),art.a);
#if ADD_LAYERS
    // Native add-layer path: the layer alpha is part of the RGB constants, the
    // fade scales the RGB and the alpha of a layer, and each layer is multiplied
    // by its own alpha before the sum. The sum has the constant alpha 2.
    float3 color=(layer1.rgb*(layer1.a*LAYER_ALPHA1*fade1*fade1)+
                  layer2.rgb*(layer2.a*LAYER_ALPHA2*fade2*fade2))*modulation*instance.rgb;
    float alpha=2;
#if !PROXY_PEAK_BOUND_ALPHA
    alpha*=boundProxyAlpha*instance.a;
#endif
#else
    float3 color=layer1.rgb*layer2.rgb*modulation*instance.rgb;
    float alpha=layer1.a*layer2.a*LAYER_ALPHA1*LAYER_ALPHA2*fade1*fade2;
#if !PROXY_PEAK_BOUND_ALPHA
    alpha=saturate(alpha*boundProxyAlpha*instance.a);
#endif
#endif
#else
    float alpha=saturate(noise.a*art.a*LAYER_ALPHA1*LAYER_ALPHA2*instance.a);
    float3 color=noise.rgb*art.rgb*float3(TINT_R,TINT_G,TINT_B)*modulation*instance.rgb;
#endif
#if PROXY_GODRAY
#if !PROXY_PEAK_ADDITIVE
    alpha*=input.positionAndRay.w;
#endif
#endif
#if PROXY_GODRAY || PROXY_DEPTH_EDGE
#if FRESNEL || FRESNEL2
    color*=fade1*fade2;
#endif
#endif
    Output output;
#if PROXY_OPAQUE_ZNEAR
    alpha=1;
    color=clamp(color,0,5);
#endif
#if PROXY_PEAK_ADDITIVE
    // Native selectors 0x228/0x229 derive additive opacity from peak RGB.
#if PROXY_PEAK_SAMPLE_ALPHA
    color*=alpha;
#endif
#if PROXY_PEAK_BOUND_ALPHA
    // TF2's additive pass multiplies both RGB and peak opacity by the
    // global material alpha before clamping and premultiplying final RGB.
    float peak=max(color.r,max(color.g,color.b));
    float4 glow=max(float4(color,peak)*(boundProxyAlpha*instance.a),0);
    alpha=glow.a;
    output.color=min(float4(glow.rgb*alpha,alpha),5);
#else
#if PROXY_GODRAY
    float rayFade=input.positionAndRay.w;
    color=max(color*rayFade,0);
#else
    color=max(color,0);
#endif
    alpha=max(color.r,max(color.g,color.b));
    output.color=min(float4(color*alpha,alpha),5);
#endif
#else
    output.color=float4(color*alpha,alpha);
#endif
#if PROXY_DEPTH_EDGE
    // Season 3 depth-edge draw uses the resolved scene depth and the current
    // fragment's projection depth, matching the TF2 depth-only shader.
    float storedDepth=sceneDepth.Load(int3(int2(input.screen.xy),0)).x;
    float gap=depthScale/(storedDepth-depthOrigin)-input.screen.w;
    float falloff=lerp(PROXY_EDGE_MIN_FALLOFF,PROXY_EDGE_MAX_FALLOFF,temporalNoise(time,73));
    float intensity=pow(1-saturate(gap/(4*PROXY_EDGE_WIDTH)), falloff);
    float3 edgeColor=float3(PROXY_EDGE_COLOR_R,PROXY_EDGE_COLOR_G,PROXY_EDGE_COLOR_B);
    output.color.rgb=min(output.color.rgb+edgeColor*instance.rgb*(instance.a*PROXY_EDGE_OPACITY*intensity),5);
#endif
    output.motion=0;
#if PROXY_TSAA_RESPONSIVE
    float2 previousUV=mad(input.previous.xy / input.previous.w, float2(.5, -.5), .5);
    float2 motion=(input.screen.xy * reciprocalTargetSize * reciprocalViewportScale - previousUV) * 1024;
    float motionAlpha=saturate((alpha - PROXY_TSAA_THRESHOLD) * PROXY_TSAA_RAMP);
    // Velocity Y carries Respawn's normal responsive bit in the low 15 bits.
    float motionY=asfloat((asuint(motion.y) & 0xffff8000u) | 0x2000u);
    output.motion=float4(motionAlpha * float2(motion.x, motionY), 0, motionAlpha);
#elif PROXY_OPAQUE_ZNEAR
    float2 priorUV=mad(input.previous.xy/input.previous.w,float2(.5,-.5),.5);
    output.motion=float4((input.screen.xy*reciprocalTargetSize*reciprocalViewportScale-priorUV)*1024,0,1);
#endif
    output.focus=float4(0,-alpha,0,alpha);
    output.feedback=0;
    output.ambient=float4(0,0,0,alpha);
    return output;
}
