// docs/apex-s3-color-correction-native.md, engine_post_ps50.vcs HDR33.
// Sample at texel centres and blend in PQ space before decoding once.
R"HLSL(
Texture3D<float4> hdrA:register(t2);
Texture3D<float4> hdrB:register(t3);
Texture3D<float4> hdrC:register(t4);
float3 environmentGrade(float3 x){
 float3 w=correctionWeights.xyz;
 float total=w.x+w.y+w.z;
 if(total<=0)return x;
 const float m1=2610.0/16384.0,m2=2523.0/32.0;
 const float c1=3424.0/4096.0,c2=2413.0/128.0,c3=2392.0/128.0;
 float3 p=pow(max(x,0)/max(100.0,max(x.r,max(x.g,x.b))),m1);
 float3 uv=(32.0*pow((c1+c2*p)/(1+c3*p),m2)+0.5)/33.0;
 float3 pq=hdrA.SampleLevel(linearClamp,uv,0).rgb*w.x;
 if(w.y>0)pq+=hdrB.SampleLevel(linearClamp,uv,0).rgb*w.y;
 if(w.z>0)pq+=hdrC.SampleLevel(linearClamp,uv,0).rgb*w.z;
 float3 v=pow(saturate(pq),1.0/m2);
 return 100*pow(max(v-c1,0)/(c2-c3*v),1.0/m1)+x*saturate(1-total);
}
)HLSL"
