// Authored translation of the admitted TF|2 FIX unlit distortion contracts.
// Source material bytes retain their 224-byte layout. Camera/MRT ABI is S3.
Texture2D<float4> albedoMap : register(t0);
Texture2D<float4> emissiveMap : register(t4);
#ifdef RESOURCE_FIX_SCROLLING_MASK
Texture2D<float4> opacityMap : register(t13);
#endif
#if defined(RESOURCE_FIX_DUAL_DISTORTION) || defined(RESOURCE_FIX_SCROLLING_ALBEDO)
Texture2D<float4> distortionMap : register(t18);
#else
Texture2D<float4> emissiveMultiplyMap : register(t17);
#endif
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
float2 transform1(float2 uv) {
#ifdef RESOURCE_FIX_IDENTITY_UV
    return uv;
#else
    return float2(dot(uv,source[0].xy),dot(uv,source[0].zw))+gameTime*source[1].xy;
#endif
}
float2 transform2(float2 uv) {
    return float2(dot(uv,source[1].zw),dot(uv,source[2].xy))+gameTime*source[2].zw;
}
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
#ifdef RESOURCE_FIX_SIMPLE_FADE
    float4 art = albedoMap.Sample(materialSampler, transform1(input.uv));
    float3 diffuse = art.rgb * source[6].xyz * input.modulation.rgb;
    float alpha = art.a * input.modulation.a * source[6].w * entityModulation.a;
    alpha *= saturate(length(input.relativeWorld) * source[9].x + source[9].y);
    diffuse *= lightingLimit / max(lightingLimit, max(diffuse.r, max(diffuse.g, diffuse.b)));
    float3 color = diffuse * (1 - fogAmount(input.relativeWorld));
    float edge = max(0, 1 - abs(dot(normalize(input.normal), -normalize(input.relativeWorld))));
    alpha *= max(0, mad(pow(edge, source[7].y), source[7].w - source[7].z, source[7].z));
    if (source[7].x == 0 || source[8].x == 0) alpha = max(alpha, 1e-5);
    Output result;
    result.color = float4(color * alpha, alpha);
    return result;
#else
    // These source variants normalize screen-square UVs to target WIDTH.
    float2 square=input.position.xy*inverseTargetSize.x;
    float2 screenUV=input.position.xy*inverseTargetSize;
#ifdef RESOURCE_FIX_SCROLLING_ALBEDO
    float2 distortion=(distortionMap.Sample(materialSampler,transform2(input.uv)).rg*2-1)*source[4].zw;
    float2 auv=transform1(input.uv)+distortion*source[0].xw;
    float4 art=albedoMap.Sample(materialSampler,auv);
    float3 diffuse=art.rgb*source[6].xyz*entityModulation.rgb;
    float alpha=art.a*input.modulation.a*source[6].w*entityModulation.a;
    alpha*=saturate(mad(length(input.relativeWorld),source[9].x,source[9].y));
    if (source[7].x==0 || source[8].x==0) alpha=max(alpha,1e-5);
    diffuse=diffuse*lightingLimit/max(lightingLimit,max(diffuse.r,max(diffuse.g,diffuse.b)));
    float amount=fogAmount(input.relativeWorld);
    float3 color=mad(amount,-diffuse,diffuse);
    float signal=max(alpha,max(color.r,color.g));
    color*=alpha;
#else
#ifdef RESOURCE_FIX_SCROLL_ONLY
    float4 art=albedoMap.Sample(materialSampler,transform1(input.uv));
    float3 diffuse=art.rgb*source[6].xyz;
    float3 glow=0;
#elif defined(RESOURCE_FIX_SCROLLING_MASK)
    // All 3 maps share the time-dependent UV1 transform. Only vertex and
    // entity alpha modulate this additive program.
    float2 auv=transform1(input.uv);
    float4 art=albedoMap.Sample(materialSampler,auv);
    art.a*=opacityMap.Sample(materialSampler,auv).r;
    float3 glow=emissiveMap.Sample(materialSampler,auv).rgb*source[10].xyz;
    float3 diffuse=art.rgb*source[6].xyz;
#else
#ifdef RESOURCE_FIX_DUAL_DISTORTION
    // Native second transform here uses static translation, not game-time scroll.
    float2 duv=float2(dot(input.uv,source[1].zw),dot(input.uv,source[2].xy))+source[2].zw;
    float2 distortion=(distortion2Map.Sample(materialSampler,duv).rg*2-1)*source[5].xy;
    distortion+=(distortionMap.Sample(materialSampler,input.uv).rg*2-1)*source[4].zw;
    float2 euv=transform1(square)+distortion*source[0].xw;
    float4 art=albedoMap.Sample(materialSampler,input.uv);
    float3 glow=emissiveMap.Sample(materialSampler,euv).rgb*source[10].xyz;
#else
    float2 distortion=(distortion2Map.Sample(materialSampler,input.uv).rg*2-1)*source[5].xy;
    float2 euv=transform2(square)+distortion*float2(source[1].z,source[2].y);
    float2 auv=transform1(square)+distortion*source[0].xw;
    float4 art=albedoMap.Sample(materialSampler,auv);
    float3 glow=emissiveMap.Sample(materialSampler,euv).rgb*source[10].xyz;
    glow*=emissiveMultiplyMap.Sample(materialSampler,auv).rgb;
#endif
    glow*=entityModulation.rgb;
#ifdef RESOURCE_FIX_EDGE
    float edge=max(0,1-abs(dot(normalize(input.normal),-normalize(input.relativeWorld))));
    glow*=max(0,mad(pow(edge,source[8].y),source[8].w-source[8].z,source[8].z));
#endif
    float3 diffuse=art.rgb*source[6].xyz*input.modulation.rgb*entityModulation.rgb;
#endif
    float alpha=art.a*input.modulation.a*source[6].w*entityModulation.a;
#ifdef RESOURCE_FIX_EDGE
    alpha*=saturate(mad(length(input.relativeWorld),source[9].x,source[9].y));
#endif
    if (source[7].x==0 || source[8].x==0) alpha=max(alpha,1e-5);
    if (source[8].x<=0) glow/=alpha;
    diffuse=diffuse*lightingLimit/ max(lightingLimit,max(diffuse.r,max(diffuse.g,diffuse.b)));
    float3 color=diffuse+glow;
    float amount=fogAmount(input.relativeWorld);
#ifdef RESOURCE_FIX_ADDITIVE
    color=mad(amount,-color,color);
#else
    float3 view=normalize(-input.relativeWorld);
    float direction=saturate((dot(fogOrientation.xyz,view)-fogDirectional.w)*fogOrientation.w);
    float3 fogColor=mad(fogDirectional.xyz,direction*direction,fogBase.xyz)*source[5].z;
    color=mad(amount,fogColor-color,color);
#endif
    color*=alpha;
    Output result;
#if defined(RESOURCE_FIX_SCROLLING_MASK) || defined(RESOURCE_FIX_SCROLL_ONLY)
#ifdef RESOURCE_FIX_MASK_REC709
    float intensity=dot(color,float3(.2126,.7152,.0722));
#else
    float intensity=dot(color,float3(.299,.587,.114));
#endif
    result.color=float4(color,alpha);
#else
    float intensity=dot(color,float3(.2126,.7152,.0722));
    result.color=float4(desaturate?intensity.xxx:color,alpha);
#endif
    float signal=alpha;
#ifdef RESOURCE_FIX_ADDITIVE
    signal=max(color.r,max(color.g,color.b));
#endif
#endif
#ifdef RESOURCE_FIX_SCROLLING_ALBEDO
    float intensity=dot(color,float3(.2126,.7152,.0722));
    Output result;
    result.color=float4(color,alpha);
#endif
    float motionAlpha=saturate((signal-source[11].y)*source[11].z);
    float2 previousUV=mad(input.previousClip.xy/input.previousClip.w,float2(.5,-.5),.5);
    float2 motion=(screenUV*inverseViewportScale-previousUV)*1024;
    float motionY=asfloat((asuint(motion.y)&0xffff8000u)|asuint(source[11].w));
    result.motion=float4(motionAlpha*float2(motion.x,motionY),0,motionAlpha);
    float focusAlpha=saturate(mad(intensity,source[12].x,alpha));
    float depth=zNear/(input.position.z-viewportDepthMin);
    bool nearField=depth<nearDepthEnd;
    float2 weights=nearField?dofWeights.xy:dofWeights.zw;
    float focus=saturate(depth*weights.x+weights.y);
    result.focus=focusAlpha*float4(nearField?-focus:focus,-1,0,1);
    float2 dx=ddx_coarse(input.uv)*4096,dy=ddy_coarse(input.uv)*4096;
    uint mip=min(65535u,(uint)max(dot(dx,dx),dot(dy,dy)));
    bool feedback=all((uint2(input.position.xy)&1u)!=0)&&dx.x!=0&&dy.x!=0;
    result.feedback=feedback?((materialId&65535u)<<16u)|mip:0;
    result.ambient=float4(0,0,0,alpha);
    return result;
#endif
}
