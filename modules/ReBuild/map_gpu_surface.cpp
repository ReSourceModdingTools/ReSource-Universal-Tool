// Original D3D11 compute implementation. No CUDA/HIP or vendor-specific code.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "engine/shader_compile_cache.hpp"
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include "modules/ReBuild/map_gpu_surface.hpp"
#include "modules/ReBuild/map_gpu_device.hpp"
#include "foundation/load_trace.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <deque>
#include <functional>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")

namespace rsr::map
{
namespace
{
using gpu::check;
using gpu::need;
using Microsoft::WRL::ComPtr;
// Rows of the shader's buffers.
struct GpuTriangle
{
    double a[3], e1[3], e2[3];
};
struct GpuNode
{
    float low[3];
    std::uint32_t first; // of a leaf: its first item; of a branch: the first of its 2 rows
    float high[3];
    std::uint32_t count;
};
struct GpuInfo
{
    std::uint32_t cover; // chance() < coverage, as a bound on the 24 bits chance() divides
    std::uint32_t flags; // 1 two sided, 2 holds sky light back, 4 lets none through,
                         // 8 an image decides what it stops: a ray that may meet it is left to the CPU
};
struct GpuPlaced
{
    double at[3], rows[3][3], inverse_scale;
    std::uint32_t root, first_triangle, first_info, pad;
};
struct GpuDirection
{
    double d[3];
    float inverse[3];     // Ray::inverse of the CPU
    std::uint32_t number; // with 1 direction to a ray: which of SurfaceLight's directions it stands for
};
struct GpuSample
{
    double origin[3];
    float origin_float[3]; // Ray::origin of the CPU
    std::uint32_t own, flags, pad;
};
struct GpuLimits
{
    std::uint32_t triangles, nodes, items, infos, placed, directions, world_triangles, world_nodes, placed_nodes,
        first_ray, last_ray, step_limit;
    float reach; // the largest coordinate of a tree box
    std::uint32_t pad[3];
    double contact, pad_double;
};
static_assert(sizeof(GpuTriangle) == 72 && sizeof(GpuNode) == 32 && sizeof(GpuInfo) == 8 && sizeof(GpuPlaced) == 120 &&
              sizeof(GpuDirection) == 40 && sizeof(GpuSample) == 48 && sizeof(GpuLimits) == 80 &&
              sizeof(SurfaceLight::Met) == 2 * sizeof(std::uint32_t));
constexpr std::uint32_t skip_sample = 0x80000000u; // the shader leaves every ray of the sample unknown
constexpr std::uint32_t cull_back = 1;             // one sided model triangles met from behind do not count
constexpr std::size_t group_rays = 64;             // rays of 1 thread group
constexpr std::size_t indices = (std::numeric_limits<std::uint32_t>::max)();
constexpr std::uint32_t no_rows = 0xffffffffu;     // root of a model without triangles
const char surface_source[] = R"HLSL(
// Rays of SurfaceLight, on the trees SurfaceLight walks. A ray is answered only when the bounds below prove what
// the CPU finds with its own arithmetic. Every other ray is left unknown and the CPU traces it.
#define EPS 1.1920929e-7f
#define DEPS 2.220446049250313e-16L
#define TINY 1e-30f
#define SMALL 1e-290L
#define BIG 3e38f
#define NONE 0xffffffffu
#define WORLD_START 0xfffffffeu
#define PLACED_START 0xffffffffu
#define F_SURE 1u
#define F_START 2u
#define F_LOOSE 4u
struct Tri {double3 a,e1,e2;};
struct Node {float3 low;uint first;float3 high;uint count;};
struct Info {uint cover,flags;};
struct Placed {double3 at,row0,row1,row2;double invScale;uint root,firstTri,firstInfo,pad;};
struct Dir {double3 d;float3 inv;uint number;};
struct Sample {double3 o;float3 of;uint own,flags,pad;};
StructuredBuffer<Tri> tris : register(t0);
StructuredBuffer<Node> nodes : register(t1);
StructuredBuffer<uint> items : register(t2);
StructuredBuffer<Info> infos : register(t3);
StructuredBuffer<Placed> placed : register(t4);
StructuredBuffer<Dir> dirs : register(t5);
StructuredBuffer<Sample> samples : register(t6);
RWBuffer<uint> results : register(u0);
cbuffer Limits : register(b0) {
 uint triCount,nodeCount,itemCount,infoCount;
 uint placedCount,dirCount,worldTris,worldNodes;
 uint placedNodes,firstRay,lastRay,stepLimit;
 float reach;uint pad0,pad1,pad2;
 double contact,pad3;};
double dabs(double x){return x<0?-x:x;}
double3 dabs3(double3 v){return double3(dabs(v.x),dabs(v.y),dabs(v.z));}
double l1(double3 v){return dabs(v.x)+dabs(v.y)+dabs(v.z);}
double ddot(double3 a,double3 b){return a.x*b.x+a.y*b.y+a.z*b.z;}
double3 dcross(double3 a,double3 b){return double3(a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x);}
float l1f(float3 v){return abs(v.x)+abs(v.y)+abs(v.z);}
// SurfaceLight's chance() before its division by 2^24. The coverage of a triangle is stored times 2^24, rounded up,
// so `hash24 < cover` is the CPU's `chance < coverage` exactly.
uint hash24(uint a,uint b,uint c){
 uint h=((a*0x9e3779b1u)^((b+0x7f4a7c15u)*0x85ebca77u))^((c+0x165667b1u)*0xc2b2ae3du);
 h=(h^(h>>15))*0x2c1b3c6du;
 h=(h^(h>>12))*0x297a2d39u;
 return (h^(h>>15))>>8;
}
struct Ray {
 double3 o,d;       // what the CPU traces, within eo and ed (sums over the axes)
 double eo,ed,ld;   // ld: sum of |d| over the axes
 float3 of,inv;     // the CPU's float origin within oErr, its inverse within a share of slack
 float3 oErr,flat;  // flat: of this axis's inverse only a lower bound is known, steep
 float slack,steep;
 float3 df;         // floats for the first pass over a triangle
 float ldf,eof,edf;
};
Ray worldRay(Sample s,Dir k){
 Ray r;
 r.o=s.o;r.d=k.d;r.eo=0;r.ed=0;r.ld=l1(k.d);
 r.of=s.of;r.inv=k.inv;r.oErr=0;r.flat=0;r.slack=4*EPS;r.steep=0;
 r.df=float3(k.d);r.ldf=l1f(r.df);r.eof=0;r.edf=0;
 return r;
}
// The ray in the space of a placed model: Placed::local and local_direction. Their divisions by the scale are products
// with its reciprocal here, so origin and direction carry bounds. bad: a float box test of this ray could overflow.
Ray modelRay(Ray w,Placed p,out bool bad){
 Ray r;
 double3 from=w.o-p.at;
 r.o=double3(ddot(p.row0,from),ddot(p.row1,from),ddot(p.row2,from))*p.invScale;
 r.d=double3(ddot(p.row0,w.d),ddot(p.row1,w.d),ddot(p.row2,w.d))*p.invScale;
 double3 fa=dabs3(from),da=dabs3(w.d),a0=dabs3(p.row0),a1=dabs3(p.row1),a2=dabs3(p.row2);
 double part=16*DEPS*dabs(p.invScale);
 double3 eo=double3(ddot(a0,fa),ddot(a1,fa),ddot(a2,fa))*part;
 double3 ed=double3(ddot(a0,da),ddot(a1,da),ddot(a2,da))*part;
 r.eo=eo.x+eo.y+eo.z;r.ed=ed.x+ed.y+ed.z;r.ld=l1(r.d);
 r.of=float3(r.o);
 r.oErr=2*EPS*abs(r.of)+2*float3(eo)+TINY;
 r.df=float3(r.d);r.ldf=l1f(r.df);
 float most=max(abs(r.of.x),max(abs(r.of.y),abs(r.of.z)))+reach;
 bad=!(most*1e6f<1e37f*r.ldf);
 float least=max(1e-6f*r.ldf,TINY);
 r.flat=float3(abs(r.df.x)>least?0:1,abs(r.df.y)>least?0:1,abs(r.df.z)>least?0:1);
 r.inv=float3(r.flat.x!=0?0:1/r.df.x,r.flat.y!=0?0:1/r.df.y,r.flat.z!=0?0:1/r.df.z);
 r.slack=12*EPS;
 r.steep=min(.5e6f/max(r.ldf,TINY),.5e30f);
 r.eof=float(r.eo);r.edf=float(r.ed);
 return r;
}
// Tree::enter() of the CPU as bounds. The CPU enters a box when every `from` is at most every `to`, no `to` is
// negative and its first is within the ray's limit. maybe: the CPU may enter. sure: all but the limit is certain.
// lo..hi holds the CPU's entry distance.
struct Enter {bool maybe,sure;float lo,hi;float3 fromLo,fromHi,plane;};
Enter enter(Node n,Ray r){
 Enter e;
 float3 x0=n.low-r.of,x1=n.high-r.of;
 float3 a=x0*r.inv,b=x1*r.inv;
 float3 far=max(abs(x0),abs(x1));
 float3 tau=abs(r.inv)*(2*r.oErr+r.slack*far)+TINY;
 float3 fromG=min(a,b),toG=max(a,b);
 float3 room=min(-x0,x1)-2*r.oErr-4*EPS*far;
 float3 fromLo=fromG-tau,fromHi=fromG+tau,toLo=toG-tau,toHi=toG+tau;
 [unroll]for(uint k=0;k<3;++k)if(r.flat[k]!=0){
  bool within=room[k]>0;
  fromLo[k]=-BIG;toHi[k]=BIG;
  fromHi[k]=within?0:BIG;
  toLo[k]=within?room[k]*r.steep:-BIG;
 }
 e.maybe=toHi.x>=0&&toHi.y>=0&&toHi.z>=0&&fromLo.x<=min(toHi.y,toHi.z)&&fromLo.y<=min(toHi.x,toHi.z)&&
         fromLo.z<=min(toHi.x,toHi.y);
 e.sure=toLo.x>=0&&toLo.y>=0&&toLo.z>=0&&fromHi.x<=min(toLo.y,toLo.z)&&fromHi.y<=min(toLo.x,toLo.z)&&
        fromHi.z<=min(toLo.x,toLo.y);
 e.lo=max(max(fromLo.x,fromLo.y),max(fromLo.z,0));
 e.hi=max(max(fromHi.x,fromHi.y),max(fromHi.z,0));
 e.fromLo=fromLo;e.fromHi=fromHi;
 e.plane=float3(r.inv.x>0?n.low.x:n.high.x,r.inv.y>0?n.low.y:n.high.y,r.inv.z>0?n.low.z:n.high.z);
 return e;
}
// The CPU's entry distances of 2 boxes are equal: on every axis both take them from the same plane, or the axis is
// behind an axis that does.
bool tied(Enter a,Enter b,Ray r){
 bool3 same=bool3(r.flat.x==0&&a.plane.x==b.plane.x,r.flat.y==0&&a.plane.y==b.plane.y,
                  r.flat.z==0&&a.plane.z==b.plane.z);
 float least=0;
 if(same.x)least=max(least,a.fromLo.x);
 if(same.y)least=max(least,a.fromLo.y);
 if(same.z)least=max(least,a.fromLo.z);
 return (same.x||(a.fromHi.x<=least&&b.fromHi.x<=least))&&(same.y||(a.fromHi.y<=least&&b.fromHi.y<=least))&&
        (same.z||(a.fromHi.z<=least&&b.fromHi.z<=least));
}
)HLSL"
                              R"HLSL(// SurfaceLight's meets() and its `t > contact`, with bounds on everything the CPU rounds otherwise.
// status 0: the CPU's test fails. 1: it passes, at a distance within lo..hi. 2: it may pass, the distance as for 1.
// 3: nothing is known. back is known for 1 and 2.
struct Met {uint status;bool back;float lo,hi;};
Met meets(Tri t,Ray r){
 Met m;m.status=0;m.back=false;m.lo=0;m.hi=BIG;
 double3 s=r.o-t.a;
 bool live=true;
 {
  // Floats first: most triangles of a leaf are missed by far.
  float3 sf=float3(s),e1f=float3(t.e1),e2f=float3(t.e2);
  float lsf=l1f(sf),le1f=l1f(e1f),le2f=l1f(e2f);
  float3 hf=cross(r.df,e2f);
  float lhf=l1f(hf),detf=dot(e1f,hf),sizef=abs(detf);
  float ehf=(5*EPS*r.ldf+r.edf)*le2f;
  float edetf=2*(le1f*ehf+4*EPS*le1f*lhf)+TINY;
  if(sizef>2*edetf){
   float sidef=detf<0?-1:1,topf=sizef+edetf;
   float esf=EPS*lsf+r.eof+TINY;
   float uf=dot(sf,hf)*sidef;
   float euf=2*(esf*lhf+lsf*ehf+3*EPS*lsf*lhf)+TINY;
   float3 qf=cross(sf,e1f);
   float lqf=l1f(qf);
   float eqf=(esf+4*EPS*lsf)*le1f;
   float vf=dot(r.df,qf)*sidef;
   float evf=2*((4*EPS*r.ldf+r.edf)*lqf+r.ldf*eqf)+TINY;
   if(uf<-euf||uf-euf>topf||vf<-evf||uf+vf-euf-evf-4*EPS*(abs(uf)+abs(vf))>topf)live=false;
  }
 }
 double le1=l1(t.e1),le2=l1(t.e2);
 if(live&&le1!=0&&le2!=0){ // with an edge of no length the CPU's determinant is 0
  double3 h=dcross(r.d,t.e2);
  double lh=l1(h),det=ddot(t.e1,h),size=dabs(det);
  double dh=(r.ed+4*DEPS*r.ld)*le2;
  double ddet=16*(le1*dh+4*DEPS*le1*lh)+SMALL;
  if(!(size>2*ddet))m.status=3;
  else{
   m.back=det<0;
   double ls=l1(s),ds=r.eo+2*DEPS*ls;
   double u=ddot(s,h);if(m.back)u=-u;
   double du=16*(ds*lh+ls*dh+4*DEPS*ls*lh)+SMALL;
   double low=size-ddet,high=size+ddet;
   if(!(u<-du||u-du>high)){
    double3 q=dcross(s,t.e1);
    double lq=l1(q),dq=(ds+4*DEPS*ls)*le1;
    double v=ddot(r.d,q);if(m.back)v=-v;
    double dv=16*(r.ed*lq+r.ld*dq+4*DEPS*r.ld*lq)+SMALL;
    double duv=du+dv+4*DEPS*(dabs(u)+dabs(v));
    if(!(v<-dv||u+v-duv>high)){
     bool within=u>=du&&v>=dv&&u+du<=low&&u+v+duv<=low;
     double n=ddot(t.e2,q);if(m.back)n=-n;
     double dn=16*(le2*dq+4*DEPS*le2*lq)+SMALL;
     // distance = n / size against contact, as products
     if(!(n+dn<contact*low*(1-4*DEPS))){
      bool past=n-dn>contact*high*(1+4*DEPS);
      float sizeF=float(size),nF=float(n),dnF=float(3*dn),ddetF=float(3*ddet);
      float tf=nF/max(sizeF,TINY);
      m.status=3;
      if(sizeF>TINY&&sizeF<1e30f&&abs(nF)<1e30f&&dnF<1e30f&&ddetF<1e30f&&abs(tf)<1e30f){
       float err=min((max(dnF,TINY)+abs(tf)*max(ddetF,TINY))/sizeF+8*EPS*abs(tf)+TINY,BIG);
       m.lo=tf-err;m.hi=tf+err;
       m.status=within&&past?1:2;
      }
     }
    }
   }
  }
 }
 return m;
}
[numthreads(64,1,1)]
void main(uint3 id:SV_DispatchThreadID){
 uint ray=firstRay+id.x;
 if(ray>=lastRay)return;
#if EACH
 // 1 origin and 1 direction to a ray; the direction says which of SurfaceLight's directions it stands for.
 uint sampleIndex=ray;
 Dir way=dirs[ray];
 uint number=way.number;
#else
 // Every direction from every sample.
 uint sampleIndex=ray/dirCount,number=ray-sampleIndex*dirCount;
 Dir way=dirs[number];
#endif
 Sample sm=samples[sampleIndex];
 Ray world=worldRay(sm,way),cur=world;
 Placed model=placed[0];
 uint4 stack[STACK_DEPTH];
 uint size=0,inner=0,inst=NONE,kind=0,at=NONE,steps=0,taint=0;
 bool fail=(sm.flags&0x80000000u)!=0,sure=false;
 float pathHi=0,cullAt=BIG;
#if MODE==2
 // What placed models hold back of 1 sky direction (SurfaceLight::open, sky_shade), then the solids of the world.
 bool shaded=false,full=false,blocked=false,unsure=false,none=false;
 if(worldNodes!=0)stack[size++]=uint4(WORLD_START,0,0,F_SURE|F_START);
 if(placedNodes!=0)stack[size++]=uint4(PLACED_START,0,0,F_SURE|F_START);
#else
 // The nearest surface (State::closest, inside). best is the nearest certain hit the CPU is sure to reach, limit
 // what the CPU's own limit is at most once it is past the hits found so far, otherLo the nearest any other
 // triangle can be met.
 bool found=false,bestBack=false;
 float bestLo=0,bestHi=BIG,bestEnter=0,otherLo=BIG,limit=BIG;
 uint bestWhat=0,bestTri=0;
#if MODE==0
 if(placedNodes!=0)stack[size++]=uint4(PLACED_START,0,0,F_SURE|F_START);
#endif
 if(worldNodes!=0)stack[size++]=uint4(WORLD_START,0,0,F_SURE|F_START);
#endif
 [loop]while(!fail){
  if(++steps>stepLimit){fail=true;break;}
  if(at==NONE){
   if(size==0)break;
   --size;
   uint4 e=stack[size];
   bool tainted=taint>size;
   taint=min(taint,size);
   if(size<inner){cur=world;inner=0;inst=NONE;}
   bool sureIn=(e.w&F_SURE)!=0;
   float pathIn=asfloat(e.z);
   if((e.w&F_START)!=0){
    uint root=0;
    if(e.x==WORLD_START){
     kind=0;
#if MODE==2
     if(!shaded&&!full){none=true;break;}
#endif
    }
    else if(e.x==PLACED_START){root=worldNodes;kind=1;}
    else{
     if(e.x>=placedCount){fail=true;break;}
     Placed p=placed[e.x];
     if(p.root==NONE)continue; // a model without triangles
     bool bad=false;
     inst=e.x;model=p;cur=modelRay(world,model,bad);inner=size;root=model.root;kind=2;
     if(bad){fail=true;break;}
    }
    if(root>=nodeCount){fail=true;break;}
    Enter en=enter(nodes[root],cur);
    if(!en.maybe||en.lo>cullAt)continue;
    at=root;sure=sureIn&&en.sure;pathHi=max(pathIn,en.hi);
   }
   else{
    // The CPU may have walked this box before the hits found since it was pushed.
    if((e.w&F_LOOSE)!=0&&tainted){fail=true;break;}
    if(asfloat(e.y)>cullAt)continue;
    at=e.x;sure=sureIn;pathHi=pathIn;
    kind=at<worldNodes?0:at-worldNodes<placedNodes?1:2;
   }
  }
  if(at>=nodeCount){fail=true;break;}
  Node n=nodes[at];
  if(n.count!=0){
   at=NONE;
   if(n.first>itemCount||n.count>itemCount-n.first){fail=true;break;}
   if(kind==1){
    // 1 walk per placed model, pushed last first so that they run in the CPU's order.
    [loop]for(uint j=n.count;j!=0;--j){
     uint k=items[n.first+j-1];
     if(k==sm.own)continue;
     if(size>=STACK_DEPTH||k>=placedCount){fail=true;break;}
     stack[size++]=uint4(k,0,asuint(pathHi),(sure?F_SURE:0)|F_START);
    }
    continue;
   }
   [loop]for(uint j=0;j<n.count;++j){
    uint i=items[n.first+j];
    uint tri=kind==0?i:model.firstTri+i,info=kind==0?i:model.firstInfo+i;
    if(tri>=triCount||info>=infoCount||(kind==0&&i>=worldTris)){fail=true;break;}
    Info f=infos[info];
#if MODE==2
    if(kind==2&&(f.flags&2)==0)continue; // lets all light through: the CPU's product does not change
    Met m=meets(tris[tri],cur);
    if(m.status==0)continue;
    if((f.flags&8)!=0){fail=true;break;}
    if(kind==0){
     if(m.status==1&&sure){blocked=true;break;}
     unsure=true;
     continue;
    }
    if(m.status!=3&&(sm.flags&1)!=0&&m.back&&(f.flags&1)==0)continue;
    if(m.status==1&&sure&&(f.flags&4)!=0){full=true;break;}
    shaded=true;
#else
#if MODE==0
    if(hash24(number,kind==0?NONE:inst,i)>=f.cover)continue;
#endif
    Met m=meets(tris[tri],cur);
    if(m.status==0)continue;
    if((f.flags&8)!=0){fail=true;break;}
    if(m.status==3){fail=true;break;}
#if MODE==0
    if(kind==2&&(sm.flags&1)!=0&&m.back&&(f.flags&1)==0)continue;
#endif
    if(m.status==1&&sure){
     float bound=max(m.hi,pathHi);
     if(bound<limit){limit=bound;cullAt=min(limit*(1+8*EPS),BIG);taint=size;}
     if(m.hi<bestHi){
      if(found)otherLo=min(otherLo,bestLo);
      found=true;bestLo=m.lo;bestHi=m.hi;bestEnter=pathHi;bestTri=i;
      bestWhat=kind==0?2:3|inst<<2;
      bestBack=m.back&&(f.flags&1)==0;
     }
     else otherLo=min(otherLo,m.lo);
    }
    else otherLo=min(otherLo,m.lo);
#endif
   }
#if MODE==2
   if(blocked)break;
   // A model holds everything back: only the world is left, whose start waits at the bottom. Not from its own walk,
   // which has taken that row over.
   if(full&&kind==2){size=worldNodes!=0?1:0;cur=world;inner=0;inst=NONE;}
#endif
   continue;
  }
  uint c0=n.first;
  if(c0>=nodeCount||c0+1>=nodeCount){fail=true;break;}
  Enter a=enter(nodes[c0],cur),b=enter(nodes[c0+1],cur);
  bool goA=a.maybe&&!(a.lo>cullAt),goB=b.maybe&&!(b.lo>cullAt);
  if(goA&&goB){
#if MODE==2
   bool first0=true,loose=false;
#else
   // The CPU walks the second box first only when its entry is nearer.
   bool sure0=a.hi<=b.lo||tied(a,b,cur),sure1=!sure0&&b.hi<a.lo;
   bool loose=!sure0&&!sure1,first0=sure0||(loose&&a.lo<=b.lo);
#endif
   if(size>=STACK_DEPTH){fail=true;break;}
   if(first0){
    stack[size++]=uint4(c0+1,asuint(b.lo),asuint(max(pathHi,b.hi)),(sure&&b.sure?F_SURE:0)|(loose?F_LOOSE:0));
    at=c0;sure=sure&&a.sure;pathHi=max(pathHi,a.hi);
   }
   else{
    stack[size++]=uint4(c0,asuint(a.lo),asuint(max(pathHi,a.hi)),(sure&&a.sure?F_SURE:0)|(loose?F_LOOSE:0));
    at=c0+1;sure=sure&&b.sure;pathHi=max(pathHi,b.hi);
   }
  }
  else if(goA){at=c0;sure=sure&&a.sure;pathHi=max(pathHi,a.hi);}
  else if(goB){at=c0+1;sure=sure&&b.sure;pathHi=max(pathHi,b.hi);}
  else at=NONE;
 }
#if MODE==0
 // kind | placed model << 2: 0 unknown, 1 nothing, 2 a world triangle, 3 a triangle of a placed model.
 uint what=0,which=0;
 if(!fail){
  if(!found){if(otherLo>=BIG)what=1;}
  else if(otherLo>bestHi&&bestEnter<=otherLo){what=bestWhat;which=bestTri;}
 }
 results[2*ray]=what;results[2*ray+1]=which;
#elif MODE==1
 // 0 unknown, 1 the nearest surface is met from the front or there is none, 2 it is met from behind.
 uint side=0;
 if(!fail){
  if(!found){if(otherLo>=BIG)side=1;}
  else if(otherLo>bestHi&&bestEnter<=otherLo)side=bestBack?2:1;
 }
 results[ray]=side;
#else
 // 0 unknown, 1 nothing to take from the sky, 2 no solid of the world that way, 3 the same and a model holds all back.
 uint shade=0;
 if(!fail){
  if(none||blocked||(!shaded&&!full))shade=1;
  else if(!unsure)shade=full?3:2;
 }
 results[ray]=shade;
#endif
}
)HLSL";

std::uint32_t cover_of(float coverage)
{
    constexpr std::uint32_t all = 1u << 24;
    if (coverage >= 1)
        return all;
    if (!(coverage > 0))
        return 0;
    return std::uint32_t(std::ceil(double(coverage) * double(all)));
}
struct Walk
{
    std::size_t depth{};  // branches above its deepest leaf
    std::size_t widest{}; // items of its largest leaf
};
// Checks 1 tree and adds its rows and items after those there. values: how many things its items can name.
Walk add_tree(const SurfaceShape::Tree &tree, std::size_t values, std::vector<GpuNode> &nodes,
              std::vector<std::uint32_t> &items, float &reach)
{
    Walk walk;
    const std::size_t node_base = nodes.size(), item_base = items.size();
    need(tree.nodes.size() <= indices - node_base && tree.items.size() <= indices - item_base,
         "Surface tree exceeds 32-bit shader indices");
    if (tree.nodes.empty())
    {
        need(tree.items.empty(), "Surface tree has items and no rows");
        return walk;
    }
    for (const auto item : tree.items)
        need(item < values, "Surface tree names a missing item");
    std::vector<std::uint8_t> seen(tree.nodes.size());
    std::vector<std::pair<std::uint32_t, std::size_t>> stack{{0u, std::size_t{}}};
    while (!stack.empty())
    {
        const auto [index, depth] = stack.back();
        stack.pop_back();
        need(index < seen.size() && !seen[index], "Surface tree has a cycle, a repeated row or a missing row");
        seen[index] = 1;
        const auto &node = tree.nodes[index];
        need(gpu::finite({node.low[0], node.low[1], node.low[2]}) &&
                 gpu::finite({node.high[0], node.high[1], node.high[2]}) && node.low[0] <= node.high[0] &&
                 node.low[1] <= node.high[1] && node.low[2] <= node.high[2],
             "Surface tree has a box outside the range of the float bounds");
        for (int k = 0; k < 3; ++k)
            reach = (std::max)({reach, std::abs(node.low[k]), std::abs(node.high[k])});
        if (node.count)
        {
            need(node.first <= tree.items.size() && node.count <= tree.items.size() - node.first,
                 "Surface tree leaf names missing items");
            walk.depth = (std::max)(walk.depth, depth);
            walk.widest = (std::max<std::size_t>)(walk.widest, node.count);
        }
        else
        {
            need(node.first < tree.nodes.size() && node.first + 1 < tree.nodes.size(),
                 "Surface tree branch names missing rows");
            stack.push_back({node.first, depth + 1});
            stack.push_back({node.first + 1, depth + 1});
        }
    }
    need(std::all_of(seen.begin(), seen.end(), [](std::uint8_t value) { return value != 0; }),
         "Surface tree has rows no walk reaches");
    for (const auto &node : tree.nodes)
        nodes.push_back({{node.low[0], node.low[1], node.low[2]},
                         node.first + std::uint32_t(node.count ? item_base : node_base),
                         {node.high[0], node.high[1], node.high[2]},
                         node.count});
    items.insert(items.end(), tree.items.begin(), tree.items.end());
    return walk;
}
// Immutable DXBC is safe across devices and threads; one compile per kind of ray and stack size.
// each: 1 origin and 1 direction to a ray, not every direction from every sample.
ComPtr<ID3DBlob> surface_bytecode(unsigned mode, bool each, std::size_t stack_depth)
{
    static std::mutex lock;
    static std::map<std::array<std::size_t, 3>, ComPtr<ID3DBlob>> cache;
    std::lock_guard guard(lock);
    auto &cached = cache[{mode, each, stack_depth}];
    if (!cached)
    {
        ComPtr<ID3DBlob> diagnostics;
        const std::string mode_text = std::to_string(mode), depth_text = std::to_string(stack_depth);
        const D3D_SHADER_MACRO defines[] = {{"MODE", mode_text.c_str()},
                                            {"EACH", each ? "1" : "0"},
                                            {"STACK_DEPTH", depth_text.c_str()},
                                            {nullptr, nullptr}};
        if (FAILED(rsr::compile_shader_cached(surface_source, sizeof(surface_source) - 1, "resource-map-surface-rays",
                                              defines, nullptr, "main", "cs_5_0",
                                              D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3, 0,
                                              &cached, &diagnostics)))
        {
            cached.Reset();
            throw std::runtime_error(
                "GPU surface ray shader compilation failed: " +
                (diagnostics ? std::string(static_cast<const char *>(diagnostics->GetBufferPointer()),
                                           diagnostics->GetBufferSize())
                             : std::string("Unknown HLSL compiler failure")));
        }
    }
    return cached;
}
// Does [0, count) in parts, on the workers when there are any: part(first, last).
template <class Part> void in_parts(std::size_t count, const ParallelOptions *workers, const Part &part)
{
    if (!workers)
    {
        part(std::size_t{}, count);
        return;
    }
    // 1 worker's share of 1 worker's share, so the last part to end is a small piece of what each worker did.
    const std::size_t threads = workers->workers ? (std::min)(workers->workers, map_available_cpus())
                                                 : map_available_cpus(),
                      size = (std::max<std::size_t>)(1, count / (threads * threads));
    const auto stats = map_parallel_for((count + size - 1) / size, *workers, [&](std::size_t index) {
        part(index * size, (std::min)(count, (index + 1) * size));
    });
    need(!stats.cancelled, "GPU surface rays cancelled");
}
// A buffer the CPU reads or writes, for as long as this lives.
class Mapped
{
  public:
    Mapped(ID3D11DeviceContext *of, ID3D11Buffer *what, D3D11_MAP how, UINT flags, const char *why)
        : context(of), buffer(what)
    {
        check(context->Map(buffer, 0, how, flags, &mapped), why);
    }
    ~Mapped()
    {
        context->Unmap(buffer, 0);
    }
    Mapped(const Mapped &) = delete;
    Mapped &operator=(const Mapped &) = delete;
    void *data() const
    {
        return mapped.pData;
    }

  private:
    ID3D11DeviceContext *context;
    ID3D11Buffer *buffer;
    D3D11_MAPPED_SUBRESOURCE mapped{};
};
}

struct MapGpuSurfaceScene::Impl
{
    // The device takes 1 thread at a time. Held by whoever makes, uses or releases something of it.
    std::mutex lock;
    gpu::Device device;
    ComPtr<ID3D11ShaderResourceView> triangles, nodes, items, infos, placed;
    std::unique_ptr<MapGpuCompletion> completion;
    std::vector<Vec3> sphere;
    std::size_t resident{}, stack_depth{};
    GpuLimits limits{}; // all but the directions and the rays of 1 dispatch
};
MapGpuSurfaceScene::MapGpuSurfaceScene(std::unique_ptr<Impl> state) : impl(std::move(state))
{
}
MapGpuSurfaceScene::~MapGpuSurfaceScene() = default;
bool MapGpuSurfaceScene::has_models() const
{
    return impl->limits.placed != 0;
}
std::size_t MapGpuSurfaceScene::resident_bytes() const
{
    return impl->resident;
}
std::shared_ptr<MapGpuSurfaceScene> MapGpuSurfaceScene::create(const SurfaceLight &surface,
                                                               const MapGpuComputeOptions &options, std::string &error)
{
    error.clear();
    try
    {
        if (options.cancel && options.cancel->load(std::memory_order_relaxed))
            throw std::runtime_error("GPU surface rays cancelled");
        const auto shape = surface.shape();
        need(shape.world_coverage.size() == shape.world.size() && shape.world_two_sided.size() == shape.world.size(),
             "Surface shape lacks the coverage of its world triangles");
        need(shape.world_see_through.size() == shape.world.size() &&
                 shape.colors_see_through.size() == shape.colors.size(),
             "Surface shape does not say which triangles let light through");
        need(std::isfinite(shape.contact) && shape.contact > 0, "Surface shape has no contact distance");
        std::vector<GpuTriangle> triangles;
        std::vector<GpuNode> nodes;
        std::vector<std::uint32_t> items;
        std::vector<GpuInfo> infos;
        std::vector<GpuPlaced> placed;
        float reach = 0;
        // Room for all rows at once: made model by model, every row there would move again for each model.
        std::size_t triangle_count = shape.world.size(),
                    node_count = shape.world_tree.nodes.size() + shape.placed_tree.nodes.size(),
                    item_count = shape.world_tree.items.size() + shape.placed_tree.items.size();
        for (const auto &model : shape.models)
        {
            triangle_count += model.triangles.size();
            node_count += model.tree.nodes.size();
            item_count += model.tree.items.size();
        }
        triangles.reserve(triangle_count);
        nodes.reserve(node_count);
        items.reserve(item_count);
        const auto add_triangles = [&](const std::vector<SurfaceShape::Triangle> &from) {
            need(from.size() <= indices - triangles.size(), "Surface triangles exceed 32-bit shader indices");
            for (const auto &t : from)
            {
                need(gpu::finite(t.a) && gpu::finite(t.e1) && gpu::finite(t.e2),
                     "Surface triangle outside the range of the float bounds");
                triangles.push_back({{t.a.x, t.a.y, t.a.z}, {t.e1.x, t.e1.y, t.e1.z}, {t.e2.x, t.e2.y, t.e2.z}});
            }
        };
        add_triangles(shape.world);
        const auto world = add_tree(shape.world_tree, shape.world.size(), nodes, items, reach);
        const std::size_t world_nodes = nodes.size();
        const auto props = add_tree(shape.placed_tree, shape.placed.size(), nodes, items, reach);
        const std::size_t placed_nodes = nodes.size() - world_nodes;
        need(world_nodes || placed_nodes, "Surface shape has nothing to trace against");
        need(shape.colors.size() <= indices - shape.world.size(), "Surface colours exceed 32-bit shader indices");
        infos.reserve(shape.world.size() + shape.colors.size());
        for (std::size_t i = 0; i < shape.world.size(); ++i)
            infos.push_back(shape.world_see_through[i]
                                ? GpuInfo{cover_of(1), (shape.world_two_sided[i] ? 1u : 0u) | 2u | 8u}
                                : GpuInfo{cover_of(shape.world_coverage[i]), shape.world_two_sided[i] ? 1u : 0u});
        for (std::size_t i = 0; i < shape.colors.size(); ++i)
        {
            const auto &color = shape.colors[i];
            if (shape.colors_see_through[i])
            {
                infos.push_back({cover_of(1), (color.two_sided ? 1u : 0u) | 2u | 8u});
                continue;
            }
            const float through = (std::max)(0.f, 1 - color.coverage); // the factor of SurfaceLight::open
            infos.push_back({cover_of(color.coverage),
                             (color.two_sided ? 1u : 0u) | (through != 1.f ? 2u : 0u) | (through == 0.f ? 4u : 0u)});
        }
        // The models some placed model shows; the others are never walked.
        struct Rows
        {
            std::uint32_t root{}, first_triangle{};
            std::size_t nodes{}, triangles{};
        };
        std::vector<Rows> rows(shape.models.size());
        std::vector<std::uint8_t> shown(shape.models.size());
        for (const auto &prop : shape.placed)
        {
            need(prop.model < shown.size(), "Placed model names a missing model");
            shown[prop.model] = 1;
        }
        std::size_t model_depth = 0;
        for (std::size_t m = 0; m < shape.models.size(); ++m)
        {
            if (!shown[m])
                continue;
            const auto &model = shape.models[m];
            // A model without triangles has no rows; the shader passes it by, as the walk of the CPU does.
            rows[m] = {model.tree.nodes.empty() ? no_rows : std::uint32_t(nodes.size()),
                       std::uint32_t(triangles.size()), model.tree.nodes.size(), model.triangles.size()};
            add_triangles(model.triangles);
            model_depth =
                (std::max)(model_depth, add_tree(model.tree, model.triangles.size(), nodes, items, reach).depth);
        }
        // SurfaceLight::Met names a placed model above its 2 kind bits.
        need(shape.placed.size() <= (std::size_t(1) << 30), "More placed models than a ray result can name");
        // The longest walk takes every row of the world and of every placed model once, and stacks each at most once.
        std::uint64_t steps = 2 * std::uint64_t(world_nodes + placed_nodes) + shape.placed.size() + 8;
        placed.reserve(shape.placed.size());
        for (const auto &prop : shape.placed)
        {
            const auto &model = rows[prop.model];
            need(prop.first_color <= shape.colors.size() && model.triangles <= shape.colors.size() - prop.first_color,
                 "Placed model lacks the colours of its triangles");
            const double inverse = 1 / prop.scale;
            need(gpu::finite(prop.at) && gpu::finite(prop.axes[0]) && gpu::finite(prop.axes[1]) &&
                     gpu::finite(prop.axes[2]) && std::isfinite(inverse) && inverse > 0,
                 "Placed model has a place outside the range of the float bounds");
            GpuPlaced row{};
            const double at[3]{prop.at.x, prop.at.y, prop.at.z};
            for (int k = 0; k < 3; ++k)
            {
                row.at[k] = at[k];
                row.rows[k][0] = prop.axes[k].x;
                row.rows[k][1] = prop.axes[k].y;
                row.rows[k][2] = prop.axes[k].z;
            }
            row.inverse_scale = inverse;
            row.root = model.root;
            row.first_triangle = model.first_triangle;
            row.first_info = std::uint32_t(shape.world.size() + prop.first_color);
            placed.push_back(row);
            steps += 2 * std::uint64_t(model.nodes) + 2;
        }
        // Rows the shader stacks at most: its 2 starts; a walk of the world above the start of the placed models; or
        // a walk of the placed models with those of its widest leaf and the deepest of their walks, above the start
        // of the world. Shapes of nearly the same depth share 1 compiled shader; rows to spare change nothing.
        std::size_t depth =
            (std::max)({std::size_t(2), 1 + world.depth, 1 + props.depth + props.widest + model_depth}) + 1;
        depth = (depth + 7) / 8 * 8;
        need(depth <= D3D11_COMMONSHADER_TEMP_REGISTER_COUNT,
             "Surface trees are deeper than the D3D11 shader temp register limit");
        auto state = std::make_unique<Impl>();
        state->device = gpu::make_device();
        auto &device = state->device;
        D3D11_FEATURE_DATA_DOUBLES doubles{};
        need(SUCCEEDED(device.device->CheckFeatureSupport(D3D11_FEATURE_DOUBLES, &doubles, sizeof(doubles))) &&
                 doubles.DoublePrecisionFloatShaderOps,
             "This adapter has no double precision shader operations");
        state->triangles = gpu::input_buffer(device, triangles, state->resident);
        state->nodes = gpu::input_buffer(device, nodes, state->resident);
        state->items = gpu::input_buffer(device, items, state->resident);
        state->infos = gpu::input_buffer(device, infos, state->resident);
        state->placed = gpu::input_buffer(device, placed, state->resident);
        need(state->resident < gpu::adapter_memory(device), "Surface shape exceeds this adapter's memory");
        state->completion = std::make_unique<MapGpuCompletion>(device.device.Get(), device.context.Get());
        state->sphere = shape.sphere;
        state->stack_depth = depth;
        auto &limits = state->limits;
        limits.triangles = std::uint32_t(triangles.size());
        limits.nodes = std::uint32_t(nodes.size());
        limits.items = std::uint32_t(items.size());
        limits.infos = std::uint32_t(infos.size());
        limits.placed = std::uint32_t(placed.size());
        limits.world_triangles = std::uint32_t(shape.world.size());
        limits.world_nodes = std::uint32_t(world_nodes);
        limits.placed_nodes = std::uint32_t(placed_nodes);
        limits.step_limit = std::uint32_t((std::min<std::uint64_t>)(steps, indices));
        limits.reach = reach;
        limits.contact = shape.contact;
        return std::make_shared<MapGpuSurfaceScene>(std::move(state));
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return nullptr;
    }
}

std::shared_ptr<MapGpuSurfaceScene> MapGpuSurfaceScene::shared(const SurfaceLight &surface,
                                                               const MapGpuComputeOptions &options, std::string &error)
{
    error.clear();
    auto &slot = surface.tracer_scene();
    std::lock_guard guard(slot.lock);
    if (slot.scene)
    {
        // A device that is gone answers nothing any more; a new one may.
        std::lock_guard use(slot.scene->impl->lock);
        if (SUCCEEDED(slot.scene->impl->device.device->GetDeviceRemovedReason()))
            return slot.scene;
    }
    slot.scene.reset();
    slot.scene = create(surface, options, error);
    return slot.scene;
}

// How long the adapter itself worked on 1 dispatch, from its own timestamps. The time a thread sees go by says nothing
// about that: with every core busy it can find several dispatches finished at once.
struct DispatchTimer
{
    ComPtr<ID3D11Query> clock, begin, end;
    void start(gpu::Device &device)
    {
        if (!clock)
        {
            const auto query = [&](D3D11_QUERY kind, ComPtr<ID3D11Query> &out) {
                const D3D11_QUERY_DESC desc{kind, 0};
                check(device.device->CreateQuery(&desc, &out), "Create GPU surface ray timer");
            };
            query(D3D11_QUERY_TIMESTAMP, begin);
            query(D3D11_QUERY_TIMESTAMP, end);
            query(D3D11_QUERY_TIMESTAMP_DISJOINT, clock);
        }
        device.context->Begin(clock.Get());
        device.context->End(begin.Get());
    }
    void stop(gpu::Device &device)
    {
        device.context->End(end.Get());
        device.context->End(clock.Get());
    }
    // Of a dispatch the completion marker says is done. Nothing when the adapter's clock was not steady meanwhile.
    std::optional<double> milliseconds(gpu::Device &device, const std::function<void()> &poll) const
    {
        const auto read = [&](ID3D11Query *query, auto &value) {
            for (HRESULT result{}; (result = device.context->GetData(query, &value, sizeof(value), 0)) != S_OK;)
            {
                check(result, "Read GPU surface ray timer");
                poll();
                std::this_thread::yield();
            }
        };
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT steady{};
        UINT64 from{}, until{};
        read(clock.Get(), steady);
        read(begin.Get(), from);
        read(end.Get(), until);
        if (steady.Disjoint || !steady.Frequency || until < from)
            return std::nullopt;
        return double(until - from) * 1000. / double(steady.Frequency);
    }
};

struct MapGpuSurfaceRays::Impl
{
    std::shared_ptr<MapGpuSurfaceScene> scene;
    MapGpuComputeOptions options;
    Kind kind{};
    ComPtr<ID3D11ComputeShader> shader;
    ComPtr<ID3D11ShaderResourceView> directions, sample_view; // directions: of every sample, or 1 to a ray
    ComPtr<ID3D11Buffer> constants, sample_buffer, sample_staging, direction_buffer, direction_staging, output, staging;
    ComPtr<ID3D11UnorderedAccessView> output_view;
    std::size_t direction_count{}, ray_bytes{}, batch{}, resident{}, sample_capacity{}, direction_capacity{},
        ray_capacity{};
    std::size_t slice{group_rays}; // rays of 1 dispatch; follows the time the dispatches take
    static constexpr std::size_t flight_limit = 4; // dispatches queued at a time
    std::array<DispatchTimer, flight_limit> timers;
    std::uint64_t traced{}, answered{}, dispatches{};
    double longest{};      // milliseconds of the slowest dispatch
    std::size_t largest{}; // rays of the largest one
    ~Impl()
    {
        if (dispatches)
            rsr::load_trace("GPU surface rays: " + std::to_string(traced) + " rays in " + std::to_string(dispatches) +
                            " dispatches of at most " + std::to_string(largest) + " rays, the slowest took " +
                            std::to_string(longest) + " ms");
    }
    template <class T, class Row>
    void upload(gpu::Device &device, std::size_t count, const Row &row, const ParallelOptions *workers,
                ComPtr<ID3D11Buffer> &buffer, ComPtr<ID3D11Buffer> &source, ComPtr<ID3D11ShaderResourceView> &view,
                std::size_t &capacity);
    void run(MapGpuSurfaceScene::Impl &shared, std::size_t rays, std::size_t records, std::uint8_t *out,
             std::size_t stride, const ParallelOptions *workers);
};
// The rows of 1 call, row(i) for each i below count, in a buffer that grows to the largest call so far. They are
// written right where the adapter copies them from (source). batch keeps them inside the adapter's limits.
template <class T, class Row>
void MapGpuSurfaceRays::Impl::upload(gpu::Device &device, std::size_t count, const Row &row,
                                     const ParallelOptions *workers, ComPtr<ID3D11Buffer> &buffer,
                                     ComPtr<ID3D11Buffer> &source, ComPtr<ID3D11ShaderResourceView> &view,
                                     std::size_t &capacity)
{
    if (count > capacity)
    {
        view.Reset();
        buffer.Reset();
        source.Reset();
        capacity = 0;
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth = UINT(count * sizeof(T));
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        desc.StructureByteStride = sizeof(T);
        check(device.device->CreateBuffer(&desc, nullptr, &buffer), "Create GPU surface ray rows");
        D3D11_SHADER_RESOURCE_VIEW_DESC shown{};
        shown.Format = DXGI_FORMAT_UNKNOWN;
        shown.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
        shown.Buffer.NumElements = UINT(count);
        check(device.device->CreateShaderResourceView(buffer.Get(), &shown, &view), "Create GPU surface ray row view");
        desc.Usage = D3D11_USAGE_STAGING;
        desc.BindFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        desc.MiscFlags = 0;
        desc.StructureByteStride = 0;
        check(device.device->CreateBuffer(&desc, nullptr, &source), "Create GPU surface ray row upload");
        capacity = count;
    }
    {
        // A call ends after its results came back, so the adapter is done with the rows of the last one.
        const Mapped mapped(device.context.Get(), source.Get(), D3D11_MAP_WRITE, 0, "Map GPU surface ray rows");
        auto *to = static_cast<T *>(mapped.data());
        in_parts(count, workers, [&](std::size_t first, std::size_t last) {
            for (auto i = first; i < last; ++i)
                to[i] = row(i);
        });
    }
    const D3D11_BOX box{0, 0, 0, UINT(count * sizeof(T)), 1, 1};
    device.context->CopySubresourceRegion(buffer.Get(), 0, 0, 0, 0, source.Get(), 0, &box);
}
// Traces the first `rays` rays of the uploaded rows. Each of the `records` takes its equal share of the results to
// out + i * stride. Throws, with nothing written, when the adapter fails or a result is not valid.
void MapGpuSurfaceRays::Impl::run(MapGpuSurfaceScene::Impl &shared, std::size_t rays, std::size_t records,
                                  std::uint8_t *out, std::size_t stride, const ParallelOptions *workers)
{
    using Clock = std::chrono::steady_clock;
    auto &device = shared.device;
    auto &context = device.context;
    const std::size_t bytes = rays * ray_bytes, record_bytes = bytes / records;
    const auto started = Clock::now();
    auto interrupted = [&]() {
        if (options.cancel && options.cancel->load(std::memory_order_relaxed))
            throw std::runtime_error("GPU surface rays cancelled");
        need(!options.timeout_ms || Clock::now() - started < std::chrono::milliseconds(options.timeout_ms),
             "GPU surface rays exceeded their completion deadline; CPU fallback is required");
    };
    if (rays > ray_capacity)
    {
        output_view.Reset();
        output.Reset();
        staging.Reset();
        ray_capacity = 0;
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth = UINT(bytes);
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        check(device.device->CreateBuffer(&desc, nullptr, &output), "Create GPU surface ray results");
        D3D11_UNORDERED_ACCESS_VIEW_DESC shown{};
        shown.Format = ray_bytes == sizeof(SurfaceLight::Met) ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_R8_UINT;
        shown.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        shown.Buffer.NumElements = UINT(ray_bytes == sizeof(SurfaceLight::Met) ? bytes / sizeof(std::uint32_t) : bytes);
        check(device.device->CreateUnorderedAccessView(output.Get(), &shown, &output_view),
              "Create GPU surface ray result view");
        desc.Usage = D3D11_USAGE_STAGING;
        desc.BindFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        check(device.device->CreateBuffer(&desc, nullptr, &staging), "Create GPU surface ray readback");
        ray_capacity = rays;
    }
    // The shader writes every ray below `rays`, so reused buffers never leak an earlier call.
    ID3D11ShaderResourceView *views[] = {shared.triangles.Get(), shared.nodes.Get(),  shared.items.Get(),
                                         shared.infos.Get(),     shared.placed.Get(), directions.Get(),
                                         sample_view.Get()};
    auto *target = output_view.Get();
    auto *constant = constants.Get();
    context->CSSetShader(shader.Get(), nullptr, 0);
    context->CSSetShaderResources(0, UINT(std::size(views)), views);
    context->CSSetUnorderedAccessViews(0, 1, &target, nullptr);
    context->CSSetConstantBuffers(0, 1, &constant);
    // 1 dispatch traces `slice` rays, whole thread groups. As in the preview lighting job, a few dispatches are in
    // flight and the time the adapter took for the oldest moves the slice: no dispatch holds the adapter for long,
    // whatever the shape costs on it. The split changes nothing in what comes back.
    constexpr double quick = 8, slow = 32; // milliseconds
    const std::size_t most = std::size_t(D3D11_CS_DISPATCH_MAX_THREAD_GROUPS_PER_DIMENSION) * group_rays;
    struct InFlight
    {
        unsigned long long marker;
        std::size_t timer, rays;
    };
    std::deque<InFlight> in_flight;
    auto retire_oldest = [&]() {
        shared.completion->wait(in_flight.front().marker, interrupted);
        const auto &done = in_flight.front();
        if (const auto busy = timers[done.timer].milliseconds(device, interrupted))
        {
            longest = (std::max)(longest, *busy);
            // Only a dispatch as large as the slice says that a larger one is quick too.
            if (*busy < quick && done.rays >= slice)
                slice = (std::min)(most, slice * 2);
            else if (*busy > slow)
            {
                const auto fits = std::size_t(double(done.rays) * slow / *busy);
                slice = (std::max)(group_rays, (std::min)(slice, fits / group_rays * group_rays));
            }
        }
        in_flight.pop_front();
    };
    GpuLimits limits = shared.limits;
    limits.directions = UINT(direction_count);
    for (std::size_t first = 0, count = 0; first < rays; first += count)
    {
        interrupted();
        while (in_flight.size() == flight_limit)
            retire_oldest();
        count = (std::min)(slice / group_rays * group_rays, rays - first);
        limits.first_ray = UINT(first);
        limits.last_ray = UINT(first + count);
        context->UpdateSubresource(constants.Get(), 0, nullptr, &limits, 0, 0);
        const std::size_t timer = std::size_t(dispatches++ % flight_limit);
        largest = (std::max)(largest, count);
        timers[timer].start(device);
        context->Dispatch(UINT((count + group_rays - 1) / group_rays), 1, 1);
        timers[timer].stop(device);
        in_flight.push_back({shared.completion->mark(), timer, count});
    }
    ID3D11UnorderedAccessView *null_uav = nullptr;
    ID3D11ShaderResourceView *null_views[std::size(views)]{};
    context->CSSetUnorderedAccessViews(0, 1, &null_uav, nullptr);
    context->CSSetShaderResources(0, UINT(std::size(views)), null_views);
    // The readback is queued behind the last dispatches.
    const D3D11_BOX result_box{0, 0, 0, UINT(bytes), 1, 1};
    context->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, output.Get(), 0, &result_box);
    const auto copied = shared.completion->mark();
    while (!in_flight.empty())
        retire_oldest();
    shared.completion->wait(copied, interrupted);
    const Mapped mapped(context.Get(), staging.Get(), D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT,
                        "Map completed GPU surface ray results");
    const auto *from = static_cast<const std::uint8_t *>(mapped.data());
    std::atomic<std::uint64_t> known{};
    std::atomic_bool valid{true};
    in_parts(rays, workers, [&](std::size_t first, std::size_t end) {
        std::uint64_t answers = 0;
        bool good = true;
        if (ray_bytes == sizeof(SurfaceLight::Met))
            for (std::size_t ray = first; ray < end; ++ray)
            {
                SurfaceLight::Met met;
                std::memcpy(&met, from + ray * sizeof(met), sizeof(met));
                const std::uint32_t what = met.what & 3;
                good &= what == SurfaceLight::Met::world    ? met.what == what && met.triangle < limits.world_triangles
                        : what == SurfaceLight::Met::placed ? (met.what >> 2) < limits.placed
                                                            : met.what == what;
                answers += what != SurfaceLight::Met::unknown;
            }
        else
        {
            const std::uint8_t last = kind == Kind::inside ? std::uint8_t(SurfaceLight::side_behind)
                                                           : std::uint8_t(SurfaceLight::shade_full);
            for (std::size_t ray = first; ray < end; ++ray)
            {
                good &= from[ray] <= last;
                answers += from[ray] != 0;
            }
        }
        known += answers;
        if (!good)
            valid = false;
    });
    need(valid, "GPU surface rays returned an invalid result");
    // Only copying is left, which nothing stops: out gets all of the results or none.
    ParallelOptions copying;
    if (workers)
        copying = *workers;
    copying.cancel = nullptr;
    in_parts(records, workers ? &copying : nullptr, [&](std::size_t first, std::size_t last) {
        for (std::size_t i = first; i < last; ++i)
            std::memcpy(out + i * stride, from + i * record_bytes, record_bytes);
    });
    traced += rays;
    answered += known;
}
MapGpuSurfaceRays::MapGpuSurfaceRays(std::unique_ptr<Impl> state) : impl(std::move(state))
{
}
MapGpuSurfaceRays::~MapGpuSurfaceRays()
{
    const auto scene = impl->scene; // outlives what the tracer has on its device
    std::lock_guard use(scene->impl->lock);
    impl.reset();
}
std::size_t MapGpuSurfaceRays::max_batch_samples() const
{
    return impl->batch;
}
std::size_t MapGpuSurfaceRays::directions() const
{
    return impl->direction_count;
}
std::size_t MapGpuSurfaceRays::ray_bytes() const
{
    return impl->ray_bytes;
}
std::size_t MapGpuSurfaceRays::listed_bytes()
{
    return sizeof(GpuSample) + sizeof(GpuDirection);
}
std::uint64_t MapGpuSurfaceRays::rays() const
{
    return impl->traced;
}
std::uint64_t MapGpuSurfaceRays::known() const
{
    return impl->answered;
}
std::unique_ptr<MapGpuSurfaceRays> MapGpuSurfaceRays::create(std::shared_ptr<MapGpuSurfaceScene> scene, Kind kind,
                                                             std::span<const Vec3> sky,
                                                             const MapGpuComputeOptions &options, std::string &error)
{
    error.clear();
    try
    {
        need(bool(scene), "GPU surface rays need a scene");
        const auto held_scene = scene; // the lock below is in it
        std::lock_guard use(held_scene->impl->lock);
        auto state = std::make_unique<Impl>();
        state->options = options;
        auto &shared = *scene->impl;
        auto &device = shared.device;
        const bool each = kind == Kind::rays;
        const std::span<const Vec3> ways = kind == Kind::shade ? sky : std::span<const Vec3>(shared.sphere);
        const std::size_t way_count = each ? 1 : ways.size();
        need(way_count && way_count <= indices, "GPU surface rays need a direction");
        const unsigned mode = kind == Kind::inside ? 1 : kind == Kind::shade ? 2 : 0;
        const auto bytecode = surface_bytecode(mode, each, shared.stack_depth);
        check(device.device->CreateComputeShader(bytecode->GetBufferPointer(), bytecode->GetBufferSize(), nullptr,
                                                 &state->shader),
              "Create GPU surface ray shader");
        if (!each)
        {
            std::vector<GpuDirection> rows;
            rows.reserve(ways.size());
            for (const auto &way : ways)
            {
                need(gpu::finite(way), "GPU surface ray direction is not finite");
                const auto floats = SurfaceLight::ray_floats({}, way);
                rows.push_back(
                    {{way.x, way.y, way.z}, {floats.inverse[0], floats.inverse[1], floats.inverse[2]}, 0});
            }
            state->directions = gpu::input_buffer(device, rows, state->resident);
        }
        D3D11_BUFFER_DESC constant_desc{};
        constant_desc.ByteWidth = sizeof(GpuLimits);
        constant_desc.Usage = D3D11_USAGE_DEFAULT;
        constant_desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        check(device.device->CreateBuffer(&constant_desc, nullptr, &state->constants),
              "Create GPU surface ray constants");
        state->resident += sizeof(GpuLimits);
        state->kind = kind;
        state->direction_count = way_count;
        state->ray_bytes = mode == 0 ? sizeof(SurfaceLight::Met) : 1;
        // The rows of a call, its results and their readback share what the scene leaves of the adapter; each fits
        // 1 D3D11 resource, a typed view and the 32-bit ray index of the shader.
        const std::size_t limit = gpu::resource_limit(device), memory = gpu::adapter_memory(device),
                          held = shared.resident + state->resident,
                          cells = state->ray_bytes == 1 ? 1 : state->ray_bytes / sizeof(std::uint32_t),
                          rows_bytes = sizeof(GpuSample) + (each ? sizeof(GpuDirection) : 0);
        need(held < memory, "GPU surface rays exceed this adapter's memory");
        const std::size_t most_rays =
            (std::min)({indices - group_rays, gpu::typed_elements / cells, limit / state->ray_bytes});
        state->batch = (std::min)({most_rays / way_count, limit / sizeof(GpuSample),
                                   (memory - held) / (2 * rows_bytes + 2 * way_count * state->ray_bytes)});
        need(state->batch > 0, "GPU surface ray batch does not fit this adapter");
        state->scene = std::move(scene);
        return std::unique_ptr<MapGpuSurfaceRays>(new MapGpuSurfaceRays(std::move(state)));
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return nullptr;
    }
}
bool MapGpuSurfaceRays::trace(std::span<const MapVisibilitySample> samples, std::uint8_t *out, std::size_t stride,
                              std::string &error)
{
    error.clear();
    try
    {
        auto &state = *impl;
        auto &shared = *state.scene->impl;
        need(state.kind != Kind::rays, "These GPU surface rays take 1 direction to a ray");
        if (samples.empty())
            return true; // nothing was asked
        need(out && stride >= state.direction_count * state.ray_bytes, "GPU surface rays need room for their results");
        need(samples.size() <= state.batch, "GPU surface ray batch outside the adapter limit");
        std::lock_guard use(shared.lock);
        const auto sample_row = [&](std::size_t i) {
            const auto &sample = samples[i];
            GpuSample row{};
            row.own = sample.own;
            row.flags = skip_sample; // the CPU decides
            if (gpu::finite(sample.origin))
            {
                const auto floats = SurfaceLight::ray_floats(sample.origin, {});
                row = {{sample.origin.x, sample.origin.y, sample.origin.z},
                       {floats.origin[0], floats.origin[1], floats.origin[2]},
                       sample.own,
                       cull_back,
                       0};
            }
            return row;
        };
        state.upload<GpuSample>(shared.device, samples.size(), sample_row, nullptr, state.sample_buffer,
                                state.sample_staging, state.sample_view, state.sample_capacity);
        state.run(shared, samples.size() * state.direction_count, samples.size(), out, stride, nullptr);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool MapGpuSurfaceRays::closest(std::span<const MapSurfaceRay> rays, std::span<SurfaceLight::Met> out,
                                std::string &error, const ParallelOptions &workers)
{
    error.clear();
    try
    {
        auto &state = *impl;
        auto &shared = *state.scene->impl;
        need(state.kind == Kind::rays, "These GPU surface rays take every direction from a sample");
        if (rays.empty())
            return true; // nothing was asked
        need(out.size() >= rays.size(), "GPU surface rays need room for their results");
        need(rays.size() <= state.batch, "GPU surface ray batch outside the adapter limit");
        std::lock_guard use(shared.lock);
        const auto traceable = [](const MapSurfaceRay &ray) { return gpu::finite(ray.from) && gpu::finite(ray.direction); };
        const auto sample_row = [&](std::size_t i) {
            const auto &ray = rays[i];
            GpuSample row{};
            row.own = ray.own;
            row.flags = skip_sample; // the CPU decides
            if (traceable(ray))
            {
                const auto floats = SurfaceLight::ray_floats(ray.from, ray.direction);
                row = {{ray.from.x, ray.from.y, ray.from.z},
                       {floats.origin[0], floats.origin[1], floats.origin[2]},
                       ray.own,
                       ray.cull ? cull_back : 0u,
                       0};
            }
            return row;
        };
        const auto direction_row = [&](std::size_t i) {
            const auto &ray = rays[i];
            GpuDirection way{};
            way.number = ray.number;
            if (traceable(ray))
            {
                const auto floats = SurfaceLight::ray_floats(ray.from, ray.direction);
                way = {{ray.direction.x, ray.direction.y, ray.direction.z},
                       {floats.inverse[0], floats.inverse[1], floats.inverse[2]},
                       ray.number};
            }
            return way;
        };
        state.upload<GpuSample>(shared.device, rays.size(), sample_row, &workers, state.sample_buffer,
                                state.sample_staging, state.sample_view, state.sample_capacity);
        state.upload<GpuDirection>(shared.device, rays.size(), direction_row, &workers, state.direction_buffer,
                                   state.direction_staging, state.directions, state.direction_capacity);
        state.run(shared, rays.size(), rays.size(), reinterpret_cast<std::uint8_t *>(out.data()),
                  sizeof(SurfaceLight::Met), &workers);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
