// Authored translation of the admitted TF|2 FIX unlit distortion contracts.
// Source material bytes retain their 224-byte layout. Camera/MRT ABI is S3.
Texture2D<float4> albedoMap : register(t0);
Texture2D<float4> emissiveMap : register(t4);

Texture2D<float4> distortionMap : register(t14);
Texture2D<float4> distortion2Map : register(t19);
SamplerState materialSampler : register(s2);
cbuffer Material : register(b0) { float4 source[14]; };
cbuffer Dynamic : register(b1) {
    float desaturate : packoffset(c0.w);
    float nearDepthEnd : packoffset(c1.x);
    float4 dofWeights : packoffset(c2);
    uint materialId : packoffset(c3.x);
};
cbuffer Camera : register(b2) {
    float gameTime : packoffset(c0.x);
    float height : packoffset(c0.w);
    float4 fogDensity : packoffset(c11);
    float4 fogBase : packoffset(c12);
    float4 fogDirectional : packoffset(c13);
    float4 fogOrientation : packoffset(c14);
    float3 fogBounds : packoffset(c15.x);
    float lightingLimit : packoffset(c37.y);
    float2 inverseTargetSize : packoffset(c38.z);
    float zNear : packoffset(c41.z);
    float viewportDepthMin : packoffset(c42.x);
    float2 inverseViewportScale : packoffset(c43.z);
};
#ifdef RESOURCE_FIX_INSTANCED
struct ModelInstance {
    float4 rows[6]; float4 modulation; int cubemapID; int lightmapID; float2 unused;
    float4 ambientSH[3]; float4 skyDirection; uint4 packedLightData;
};
StructuredBuffer<ModelInstance> instanceModels : register(t61);
#else
cbuffer Model : register(b3) {
    float4 entityModulation : packoffset(c6);
};
#endif
struct Input {
#ifdef RESOURCE_FIX_INSTANCED
    nointerpolation uint instanceID : SV_InstanceID;
#endif
    centroid float2 uv : TEXCOORD0;
    centroid float4 modulation : TEXCOORD3;
    centroid float3 relativeWorld : TEXCOORD4;
#ifdef RESOURCE_FIX_EDGE
    centroid float3 normal : NORMAL;
#endif
    centroid float4 previousClip : TEXCOORD6;
    float4 position : SV_Position;
};
struct Output {
    float4 color : SV_Target0;
#ifndef RESOURCE_FIX_SIMPLE_FADE
    float4 motion : SV_Target1;
    float4 focus : SV_Target2;
    uint feedback : SV_Target3;
    float4 ambient : SV_Target4;
#endif
};
float fogAmount(float3 position) {
    float low=min(position.z+height,height), span=abs(position.z);
    float2 fractions=saturate((fogBounds.xy-low)/max(1e-5,span));
    float distance=max(1e-5,length(position)+fogBase.w);
    float lowDistance=distance*fractions.x;
    float rampDistance=mad(distance,fractions.y,-lowDistance);
    float highDistance=mad(-distance,fractions.y,distance);
    float initial=mad(fogDensity.z,saturate((low-fogBounds.x)*fogBounds.z),fogDensity.x);
    float slope=saturate(span*fogBounds.z)*fogDensity.z/distance;
    float integral=mad(rampDistance,mad(slope*rampDistance,.5,initial),
        mad(fogDensity.x,lowDistance,highDistance*fogDensity.y));
    return (1-exp2(-integral))*fogDensity.w;
}

Output main(Input input) {
#ifdef RESOURCE_FIX_INSTANCED
    float4 entityModulation=instanceModels[input.instanceID].modulation;
#endif
    float2 uv=input.uv;
#ifdef UIFIX_OPAQUE
    uv=float2(dot(uv,source[0].xy),dot(uv,source[0].zw))+gameTime*source[1].xy;
#endif
#ifdef UIFIX_SMOKE
    float2 detailUV=float2(dot(uv,source[1].zw),dot(uv,source[2].xy))+gameTime*source[2].zw;
    float3 detail=saturate(distortionMap.Sample(materialSampler,detailUV).rgb-1.0/510.0);
    uv=float2(dot(uv,source[0].xy),dot(uv,source[0].zw))+gameTime*source[1].xy;
#endif
    float4 art=albedoMap.Sample(materialSampler,uv);
    float3 color=art.rgb*source[6].rgb;
    float alpha=art.a*source[6].a*entityModulation.a;
#if defined(UIFIX_OPAQUE) || defined(UIFIX_SMOKE)
    color*=input.modulation.rgb;
#endif
#if defined(UIFIX_TRANSLUCENT) || defined(UIFIX_SMOKE)
    alpha*=input.modulation.a;
#endif
#ifdef UIFIX_SMOKE
    color*=detail*2;
#endif
    color*=lightingLimit/max(lightingLimit,max(color.r,max(color.g,color.b)));
#ifndef UIFIX_SMOKE
    float fog=fogAmount(input.relativeWorld);
#ifdef UIFIX_HOTSPOT
    color*=1-fog;
#else
    float facing=-dot(fogOrientation.xyz,normalize(input.relativeWorld));
    float direction=saturate((facing-fogDirectional.w)*fogOrientation.w);
    color=lerp(color,(fogBase.rgb+fogDirectional.rgb*direction*direction)*source[5].z,fog);
#endif
#endif
#ifdef UIFIX_OPAQUE
    alpha=1;
#else
    if(source[7].x==0 || source[8].x==0) alpha=max(alpha,1e-5);
#endif
#if !defined(UIFIX_OPAQUE) && !defined(UIFIX_SMOKE)
    color*=alpha;
#endif
    Output result=(Output)0;
    result.color=float4(desaturate?dot(color,float3(.2126,.7152,.0722)).xxx:color,alpha);
    float signal=alpha;
#ifdef UIFIX_HOTSPOT
    signal=max(color.r,max(color.g,color.b));
#endif
    float motionAlpha=saturate((signal-source[11].y)*source[11].z);
    float2 previousUV=input.previousClip.xy/input.previousClip.w*float2(.5,-.5)+.5;
    float2 motion=(input.position.xy*inverseTargetSize*inverseViewportScale-previousUV)*1024;
    float taggedMotionY=asfloat((asuint(motion.y)&0xffff8000u)|asuint(source[11].w));
    result.motion=float4(motionAlpha*float2(motion.x,taggedMotionY),0,motionAlpha);
    float depth=zNear/(input.position.z-viewportDepthMin);
    bool nearField=depth<nearDepthEnd;
    float2 weights=nearField?dofWeights.xy:dofWeights.zw;
    float focus=saturate(depth*weights.x+weights.y);
    float focusAlpha=saturate(dot(color,float3(.2126,.7152,.0722))*source[12].x+alpha);
    result.focus=focusAlpha*float4(nearField?-focus:focus,-1,0,1);
    float2 dx=ddx_coarse(input.uv)*4096,dy=ddy_coarse(input.uv)*4096;
    uint mip=min(65535u,(uint)max(dot(dx,dx),dot(dy,dy)));
    bool feedbackPixel=all((uint2(input.position.xy)&1u)!=0)&&dx.x!=0&&dy.x!=0;
    result.feedback=feedbackPixel?((materialId&65535u)<<16u)|mip:0;
    result.ambient=float4(0,0,0,alpha);
    return result;
}
