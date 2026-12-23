// Editor preview look for imported Apex water / foam / fog-card materials.
#include "foundation/rb_profile.hpp"
#include "modules/ReBuild/map_water_preview.hpp"
#include "engine/model_material.hpp"
#include "engine/shader_compile_cache.hpp"
#include <d3dcompiler.h>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstring>
#include <atomic>
#include <mutex>
#include <set>
#include <string>

namespace rsr::map
{
namespace
{
constexpr char water_hlsl[] = R"(
cbuffer Camera:register(b0){float4 eye;float4 right;float4 up;float4 forward;float4 projection;float4 preview;};
cbuffer Material:register(b4){float4 baseTint;float4 emissiveTint;float4 materialOptions;};
cbuffer WaterPreview:register(b12){float4 waterParams;float4 fogK[5];float4 oceanParams;};
// Game exponential height fog (asm6/486764948595626125:1078-1120): rgb colour, a opacity.
float4 gamefog(float3 world){
 float3 rel=world-eye.xyz;float dist=length(rel);float3 ray=rel/max(dist,1e-5);float d=max(dist+fogK[1].w,1e-5);
 float hi=max(world.z,eye.z),lo=min(world.z,eye.z),dz=hi-lo;float2 f=saturate((fogK[4].xy-lo)/max(dz,1e-5));
 float below=d*f.x,band=d*f.y-below,above=d-d*f.y;float dlo=fogK[0].x+fogK[0].z*saturate((lo-fogK[4].x)*fogK[4].z);
 float grad=saturate(dz*fogK[4].z)*fogK[0].z/d;float od=(band*grad*.5+dlo)*band+fogK[0].y*above+fogK[0].x*below;
 float t=saturate((dot(fogK[3].xyz,ray)-fogK[2].w)*fogK[3].w);
     return float4(fogK[1].rgb+fogK[2].rgb*t*t,(1-exp2(-od))*fogK[0].w);
}
cbuffer Effects:register(b3){float4 reflectionOptions;float4 postOptions;float4 gridOptions;float4 sunDirection;
    float4 sunColor;float4 ambientSky;float4 ambientGround;};
Texture2D albedoMap:register(t0);Texture2D normalMap:register(t1);SamplerState materialSampler:register(s0);
struct Out{float4 position:SV_POSITION;float3 color:COLOR;float3 normal:NORMAL;float3 world:TEXCOORD0;
    float selected:TEXCOORD1;float2 uv:TEXCOORD2;float4 weights:TEXCOORD3;};
float4 pswater(Out v):SV_Target{
 uint flags=(uint)materialOptions.x;float t=waterParams.x;uint kind=(uint)waterParams.y;
 float3 N=dot(v.normal,v.normal)>1e-12?normalize(v.normal):float3(0,0,1);float3 V=normalize(eye.xyz-v.world);
     float dist=length(eye.xyz-v.world);
 float3 selectTint=pow(float3(.95,.58,.21),2.2);
 if(kind==2||kind==4){
  float4 c=(flags&1)?albedoMap.Sample(materialSampler,v.uv)*baseTint:float4(1,1,1,1);
      if(kind==4)c.a=max(c.r,max(c.g,c.b));if(flags&256)c.a*=v.weights.x;
  float edge=saturate(abs(dot(N,V))*1.6);float nearFade=saturate((dist-96)/768);
  float a=saturate(c.a*edge*nearFade*.22);c.rgb=lerp(c.rgb*float3(.85,.9,1),selectTint,saturate(v.selected)*.5);
  return float4(c.rgb,max(a,saturate(v.selected)*.25));
 }
 if(kind==3){
  float2 uv=v.uv;
  float4 c=(flags&1)?albedoMap.Sample(materialSampler,uv)*baseTint:float4(.8,.9,.95,.6);if(flags&256)c.a*=v.weights.x;
  float light=lerp(.55,1.05,saturate(N.z*.5+.5));c.rgb=lerp(c.rgb*light,selectTint,saturate(v.selected)*.35);
  float4 fg=gamefog(v.world);c.rgb=lerp(c.rgb,fg.rgb,fg.a);return float4(c.rgb,saturate(c.a));
 }
 float2 uv=v.world.xy/420.0;float3 n=N;
 if(flags&2){
  float2 a=normalMap.Sample(materialSampler,uv+float2(t*.021,t*.013)).rg*2-1;
  float2 b=normalMap.Sample(materialSampler,uv*1.83+float2(-t*.017,t*.009)).rg*2-1;
  n=normalize(N+float3((a+b)*.28,0));
 }else{
  float2 p=v.world.xy;
      float2 g=float2(cos(p.x*.011+t*1.3)+cos((p.x+p.y)*.007+t*.9),cos(p.y*.013-t*1.1)+cos((p.x-p.y)*.009-t*.7))*.05;
  n=normalize(N+float3(g,0));
 }
 float ndv=saturate(dot(V,n));float fres=min(.02+.98*pow(1-ndv,5),.35);
 // Depth to the ground below (imported, packed negative in weights.y); colour and opacity follow it.
 // Palette (linear, before tone mapping) matched to Habitat references: cyan shallows, milky lagoon, teal-blue
 // offshore.
 bool ocean=kind==5;float depth=v.weights.y<-.5?(-1-v.weights.y)*1024:-1;float d=depth>=0?depth:(ocean?3000:200);
 float3 shallow=ocean?float3(.012,.52,.64):float3(.16,.62,.62),
        mid=ocean?float3(.012,.34,.48):float3(.07,.46,.52),deep=float3(.006,.16,.36);
 float k=saturate(d/(ocean?2400:600));float3 body=k<.25?lerp(shallow,mid,k/.25):lerp(mid,deep,(k-.25)/.75);
 float3 L=sunDirection.w>.5?normalize(sunDirection.xyz):normalize(float3(-.45,-.65,1));
     float3 sunTint=sunDirection.w>.5?sunColor.rgb:float3(1,.95,.85);
 float3 r=reflect(-V,n);float3 sky=lerp(float3(.30,.52,.80),float3(.55,.72,.95),saturate(r.z));
 // Normalized Blinn-Phong lobe ((n+8)/8pi ~ 9 for n=220) scaled by the unclamped Schlick Fresnel of water (~2%
 // head-on).
 float spec=pow(saturate(dot(r,L)),220)*9*(.02+.98*pow(1-ndv,5));
 float foam=0;
 float3 col=lerp(body,sky,fres)+spec*sunTint;col=lerp(col,float3(.85,.92,.92),saturate(foam));
     col=lerp(col,selectTint,saturate(v.selected)*.35);
 float alpha=lerp(ocean?.72:.55,.97,saturate(d/(ocean?500:260)));
 float4 fg=gamefog(v.world);col=lerp(col,fg.rgb,fg.a);
 float fade=ocean&&waterParams.z>0?1-smoothstep(waterParams.z,waterParams.w,dist):1;
 return float4(col,saturate(max(alpha+fres*.2+spec*.2,foam*.9))*fade);
}
// Open ocean (Apex water_body, kind 5): editor stand-in for the retail S13 engine ocean, which has no asset in this
// build (scratchpad research: CBufWaterStatic edge blend 16 units, sky blend 55000..62464, detail fade 2000..24000).
// Dual-source output: o0 = light added by the surface (premultiplied), o1 = per-channel transmittance of what lies
// below, so shallows over sand turn turquoise (red absorbed first) and deep water converges to the scattered blue.
Texture2D<float> oceanDepth:register(t25);Texture2D oceanNormal:register(t26);
    TextureCube<float4> oceanCube:register(t28);SamplerState oceanClamp:register(s7);
struct OceanOut{float4 color:SV_Target0;float4 transmit:SV_Target1;};
float2 oceanSlope(float2 p,float t,float detail){
 // The map's own water normal map (oceanParams.x) in three world-space layers; procedural ripples otherwise.
 if(oceanParams.x>.5){
  float2 uv=p/1024.0;
  float2 a=oceanNormal.Sample(materialSampler,uv+t*float2(.011,.006)).rg*2-1;
  float2 b=oceanNormal.Sample(materialSampler,float2(-uv.y,uv.x)*.37+t*float2(-.004,.008)).rg*2-1;
  float2 c=oceanNormal.Sample(materialSampler,uv*2.7+t*float2(.021,-.015)).rg*2-1;
  return a*.45+b*.6+c*.35*detail;
 }
 return float2(cos(p.x*.011+t*1.3)+cos((p.x+p.y)*.007+t*.9),cos(p.y*.013-t*1.1)+cos((p.x-p.y)*.009-t*.7))*.25;
}
OceanOut psocean(Out v){
 float t=waterParams.x;float3 N=dot(v.normal,v.normal)>1e-12?normalize(v.normal):float3(0,0,1);
 float3 toEye=eye.xyz-v.world;float dist=length(toEye);float3 V=toEye/max(dist,1e-4);float2 p=v.world.xy;
 float detail=1-smoothstep(2000,24000,dist);
 float2 g=oceanSlope(p,t,detail)+float2(cos(p.x*.0017+t*.55),cos(p.y*.0021-t*.45))*.06;
 float3 n=normalize(N+float3(g*lerp(.12,.38,detail),0));
 // Water column below the surface: the opaque-scene depth copy (retail t73 math, thickness along the normal) when
 // bound, else the imported per-vertex depth (cubemap captures).
 float column,path;
 if(oceanParams.y>.5){
  float viewZ=dot(-toEye,forward.xyz);
      float sceneZ=projection.w/max(oceanDepth.Load(int3(v.position.xy,0))-projection.z,1e-9);
  float ratio=max(sceneZ/max(viewZ,1e-3)-1,0);column=ratio*abs(dot(toEye,N));path=ratio*dist;
 }else{column=v.weights.y<-.5?(-1-v.weights.y)*1024:3000;path=column/max(abs(dot(V,N)),.15);}
 float3 L=sunDirection.w>.5?normalize(sunDirection.xyz):normalize(float3(-.45,-.65,1));
     float3 sunTint=sunDirection.w>.5?sunColor.rgb:float3(1,.95,.85);
 float3 sky=sunDirection.w>.5?ambientSky.rgb:float3(.35,.45,.6);float3 E=sunTint*saturate(L.z)+sky;
 // Absorption per unit, stronger than clear seawater so the shallow S3 seabed (~1-3 m) already reads turquoise:
 // red dies within a metre or two, blue carries; deep water scatters blue, the first metres a brighter turquoise.
 float3 T=exp(-float3(.05,.0085,.005)*path);
 float3 albedo=lerp(float3(.05,.48,.44),float3(.004,.035,.085),saturate(column/700));
 float ndv=saturate(dot(V,n));float F=.02+.98*pow(1-ndv,5);
 float3 r=reflect(-V,n);r.z=abs(r.z);r=normalize(r);
 float3 refl=oceanParams.z>=0?oceanCube.SampleLevel(oceanClamp,r,min(oceanParams.z,1.5)).rgb
                            :lerp(sky*.9,sky*1.6,saturate(r.z));
 float spec=pow(saturate(dot(r,L)),300)*12*F;
 float3 surface=(1-F)*albedo*E*(1-T)+F*refl*oceanParams.w+spec*sunTint;float3 trans=(1-F)*T;
 // Shore foam in the last ~14 units of water (the S3 seabed is shallow far out, so a deeper band foams whole bays),
 // broken up by the normal map and pulsing in shoreward bands.
 float breakup=saturate(.5+(g.x-g.y)*.9);float bands=.55+.45*sin(column*.32-t*1.6+breakup*5);
 float foam=(1-smoothstep(1,14,column))*smoothstep(.4,.8,breakup*bands+.25*(1-smoothstep(0,5,column)))*.7*detail;
 surface=lerp(surface,.75*E,foam);trans*=1-foam;
 // Contact fade over 16 units of water (retail c_edgeBlendDepth) and the far hand-over to the skybox ocean.
 float k=smoothstep(0,16,column)*(waterParams.z>0?1-smoothstep(waterParams.z,waterParams.w,dist):1);
 surface*=k;trans=lerp(1,trans,k);
 float3 selectTint=pow(float3(.95,.58,.21),2.2);float sel=saturate(v.selected)*.35;surface=lerp(surface,selectTint,sel);
     trans*=1-sel;
 // Game height fog over the surface; the floor seen through it is fogged by its own pass.
 float4 fg=gamefog(v.world);surface=surface*(1-fg.a)+fg.rgb*fg.a*(1-trans);
 OceanOut o;o.color=float4(surface,saturate(1-dot(trans,float3(1,1,1)/3)));o.transmit=float4(trans,1);return o;
}
)";
std::string lower(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return s;
}
bool has(const std::string &s, const char *part)
{
    return s.find(part) != std::string::npos;
}
unsigned albedo_width(const ModelMaterialBinding &b)
{
    auto *view = b.texture_view(0);
    if (!view)
        return 0;
    Microsoft::WRL::ComPtr<ID3D11Resource> resource;
    view->GetResource(&resource);
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
    if (FAILED(resource.As(&texture)))
        return 0;
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    return (std::max)(desc.Width, desc.Height);
}
// Map-data water sets (map_water_set_detected), keyed by material_key so BSP names ("world/water/x") match
// rpak binding names ("material/world/water/x_wldc.rpak").
// foundation/profiles/rebuild/material-names.json (resource-material-names-v1).
struct MaterialNames
{
    std::vector<std::string> prefixes, suffixes, families, after_family, water_markers;
    std::string packed;
};
const MaterialNames &material_names()
{
    static const MaterialNames names = [] {
        MaterialNames n;
        const auto *root = rb_profile_json("rebuild/material-names.json");
        if (!root || rb_profile::text(*root, "schema") != "resource-material-names-v1")
            return n;
        n.prefixes = rb_profile::strings(rb_profile::member(root, "strip_prefixes"));
        n.suffixes = rb_profile::strings(rb_profile::member(root, "strip_suffixes"));
        n.families = rb_profile::strings(rb_profile::member(root, "shader_families"));
        n.after_family = rb_profile::strings(rb_profile::member(root, "strip_after_family"));
        n.water_markers = rb_profile::strings(rb_profile::member(root, "water_markers"));
        n.packed = std::string(rb_profile::text(*root, "packed_suffix"));
        return n;
    }();
    return names;
}
std::string material_key(std::string_view text)
{
    std::string s(text);
    for (auto &c : s)
        c = c == '\\' ? '/' : char(std::tolower(static_cast<unsigned char>(c)));
    const auto &n = material_names();
    for (const auto &p : n.prefixes)
        if (s.starts_with(p))
        {
            s.erase(0, p.size());
            break;
        }
    for (const auto &x : n.suffixes)
        if (s.ends_with(x))
        {
            s.resize(s.size() - x.size());
            break;
        }
    if (const auto u = s.find_last_of('_'); u != std::string::npos && s.find('/', u) == std::string::npos)
        for (const auto &f : n.families)
            if (s.compare(u + 1, std::string::npos, f) == 0)
            {
                s.resize(u);
                break;
            }
    for (const auto &x : n.after_family)
        if (s.ends_with(x))
        {
            s.resize(s.size() - x.size());
            break;
        }
    return s;
}
std::atomic<unsigned> detection_serial{1};
std::mutex detected_mutex;
bool detected_bsp_only = false;
std::set<std::string> detected_water, detected_sheets, detected_oceans;
int detected(const std::string &key)
{
    std::lock_guard lock(detected_mutex);
    return detected_oceans.count(key) ? 5 : detected_sheets.count(key) ? 2 : detected_water.count(key) ? 1 : 0;
}
bool detected_any_sheet()
{
    std::lock_guard lock(detected_mutex);
    return !detected_sheets.empty();
}
bool water_path(const std::string &name)
{
    const auto &m = material_names().water_markers;
    return std::any_of(m.begin(), m.end(), [&](const auto &x) { return has(name, x.c_str()); });
}
int classify(const ModelMaterialBinding &b)
{
    // Imported Apex (rpak) materials only: TF2/VMT and authored materials keep their path.
    const auto name = lower(b.name);
    const auto &packed = material_names().packed;
    if (packed.empty() || !name.ends_with(packed))
        return 0;
    /* A material with its original game PS (blend state, depth fade, scrolling layers) runs natively;
       the approximate atmosphere/cloud sheet below is only the fallback. */
    if (b.native)
        return 0;
    if (has(name, "/atmosphere/") || has(name, "cloud") || has(name, "godray") || has(name, "light_shaft") ||
        has(name, "lightshaft") || has(name, "/fog") || has(name, "_fog"))
        return b.additive ? 4 : 2;
    // Water: the map's own data first (importer water flags / water_body oceans), the material path as fallback for
    // materials outside the map data; an opaque material (blend state off) is never preview water.
    const int data = detected(material_key(b.name));
    if (!data && (!water_path(name) || has(name, "puddle") || !(b.transparent || b.additive)))
        return 0;
    // Water with an original game PS runs natively (scene depth t73, fog, cube reflection); the
    // editor approximation below is only the fallback for bindings without one.
    if (b.native)
        return 0;
    if (data == 5)
        return 5;
    // Fallback: native water shades from depth; its albedo is a tiny placeholder.
    if (albedo_width(b) <= 32)
        return 1;
    return b.additive ? 0 : 3;
}
std::mutex cache_mutex;
std::unordered_map<std::uint64_t, int> cache;
std::atomic<unsigned> cache_epoch{1}; /* bumped (under cache_mutex) when cache is cleared */
}

int map_water_preview_kind(const ModelMaterialBinding *binding)
{
    if (!binding || !*binding)
        return 0;
    const auto key = binding->guid ? binding->guid : std::hash<std::string>{}(binding->name);
    /* per-thread lock-free fast path: called per chunk and inside the vis-sort comparator
       (O(n log n) mutex locks per re-sort) */
    thread_local unsigned tl_epoch = 0;
    thread_local std::unordered_map<std::uint64_t, int> tl_cache;
    if (const unsigned e = cache_epoch.load(std::memory_order_acquire); e != tl_epoch)
    {
        tl_cache.clear();
        tl_epoch = e;
    }
    if (auto found = tl_cache.find(key); found != tl_cache.end())
        return found->second;
    int kind = 0;
    unsigned epoch = 0;
    bool hit = false;
    {
        std::lock_guard lock(cache_mutex);
        if (auto found = cache.find(key); found != cache.end())
        {
            kind = found->second;
            hit = true;
        }
        epoch = cache_epoch.load(std::memory_order_relaxed);
    }
    if (!hit)
    {
        kind = classify(*binding);
        std::lock_guard lock(cache_mutex);
        cache[key] = kind;
        epoch = cache_epoch.load(std::memory_order_relaxed);
    }
    if (epoch == tl_epoch)
        tl_cache.emplace(key, kind);
    return kind;
}

int map_water_preview_kind_for_name(std::string_view material_name)
{
    {
        std::lock_guard lock(detected_mutex);
        if (detected_bsp_only)
            return 0;
        if (detected_oceans.count(material_key(material_name)))
            return 5;
    }
    std::string name(material_name);
    for (auto &c : name)
        c = char(std::tolower(static_cast<unsigned char>(c)));
    return name.find("oceanwater") != std::string::npos || name.find("ocean_water") != std::string::npos ? 5 : 0;
}

unsigned map_water_detection_serial()
{
    return detection_serial.load();
}

bool map_water_texture_source(const ModelMaterialBinding *binding)
{
    // Surface water whose normal map can drive the ocean preview: the map's detected water sheets when it has any
    // (not falls, splashes or spray cards), else by material path (not falls, splashes, puddles or vista cards).
    if (!binding || !*binding || !binding->normal_mapped)
        return false;
    if (detected_any_sheet())
        return detected(material_key(binding->name)) == 2;
    const auto name = lower(binding->name);
    return has(name, "/water/") && !has(name, "waterfall") && !has(name, "splash") && !has(name, "puddle") &&
           !has(name, "skybox") && !has(name, "vista");
}

void map_water_set_detected(std::string_view water, std::string_view sheets, std::string_view oceans, bool bsp_only)
{
    auto split = [](std::string_view text) {
        std::set<std::string> out;
        while (!text.empty())
        {
            const auto e = text.find(';');
            const auto part = text.substr(0, e);
            if (!part.empty())
                out.insert(material_key(part));
            if (e == std::string_view::npos)
                break;
            text.remove_prefix(e + 1);
        }
        return out;
    };
    auto w = split(water), s = split(sheets), o = split(oceans);
    {
        std::lock_guard lock(detected_mutex);
        if (bsp_only == detected_bsp_only && w == detected_water && s == detected_sheets && o == detected_oceans)
            return;
        detected_bsp_only = bsp_only;
        detected_water = std::move(w);
        detected_sheets = std::move(s);
        detected_oceans = std::move(o);
    }
    ++detection_serial;
    std::lock_guard lock(cache_mutex);
    cache.clear();
    cache_epoch.fetch_add(1, std::memory_order_release);
}

// Creates both water pixel shaders, blend states, sampler and constants. Canvas calls it while the map loads so the
// first visible water never compiles or creates state objects on the render thread.
void MapWaterPreview::prepare(ID3D11Device *device)
{
    if (shader || failed || !device)
        return;
    auto compile = [&](const char *entry, Microsoft::WRL::ComPtr<ID3D11PixelShader> &out) {
        Microsoft::WRL::ComPtr<ID3DBlob> code, errors;
        if (SUCCEEDED(rsr::compile_shader_cached(water_hlsl, sizeof(water_hlsl) - 1, "map_water_preview", nullptr,
                                                 nullptr, entry, "ps_5_0", D3DCOMPILE_ENABLE_STRICTNESS, 0, &code,
                                                 &errors)) &&
            SUCCEEDED(device->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &out)))
            return true;
        OutputDebugStringA(errors ? static_cast<const char *>(errors->GetBufferPointer())
                                  : "Water preview shader failed\n");
        return false;
    };
    if (!compile("pswater", shader))
    {
        failed = true;
        return;
    }
    D3D11_BLEND_DESC bd{};
    auto &rt = bd.RenderTarget[0];
    rt.BlendEnable = TRUE;
    rt.SrcBlend = D3D11_BLEND_SRC_ALPHA;
    rt.DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    rt.BlendOp = D3D11_BLEND_OP_ADD;
    rt.SrcBlendAlpha = D3D11_BLEND_ONE;
    rt.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
    rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    D3D11_BUFFER_DESC cd{};
    cd.ByteWidth = sizeof(environment);
    cd.Usage = D3D11_USAGE_DYNAMIC;
    cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(device->CreateBlendState(&bd, &blend)) || FAILED(device->CreateBuffer(&cd, nullptr, &constants)))
    {
        failed = true;
        shader.Reset();
        return;
    }
    // Ocean: dst*o1 + o0 (dual-source); any failure keeps the single-output approximation in pswater.
    D3D11_BLEND_DESC od = bd;
    auto &ot = od.RenderTarget[0];
    ot.SrcBlend = D3D11_BLEND_ONE;
    ot.DestBlend = D3D11_BLEND_SRC1_COLOR;
    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    if (!compile("psocean", ocean_shader) || FAILED(device->CreateBlendState(&od, &ocean_blend)) ||
        FAILED(device->CreateSamplerState(&sd, &ocean_sampler)))
    {
        ocean_shader.Reset();
        ocean_blend.Reset();
    }
}

void MapWaterPreview::apply(ID3D11DeviceContext *context, const ModelMaterialBinding *binding,
                            ID3D11PixelShader *main_ps, int unresolved_kind)
{
    const int kind = failed ? 0 : (binding && *binding ? map_water_preview_kind(binding) : unresolved_kind);
    if (!kind)
    {
        if (active)
        {
            context->PSSetShader(main_ps, nullptr, 0);
            ID3D11ShaderResourceView *none[4]{};
            context->PSSetShaderResources(25, 4, none);
            active = false;
        }
        return;
    }
    if (!shader)
    {
        Microsoft::WRL::ComPtr<ID3D11Device> device;
        context->GetDevice(&device);
        prepare(device.Get());
        if (!shader)
        {
            failed = true;
            return;
        }
    }
    const bool ocean = kind == 5 && ocean_shader;
    static const auto start = std::chrono::steady_clock::now();
    float params[7][4]{};
    std::memcpy(params, environment, sizeof(params));
    params[0][0] = std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count();
    params[0][1] = float(kind);
    params[6][0] = ocean_normal ? 1.f : 0.f;
    params[6][1] = scene_depth ? 1.f : 0.f;
    params[6][2] = ocean_cube ? ocean_cube_mips : -1.f;
    params[6][3] = 1.f;
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (SUCCEEDED(context->Map(constants.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
    {
        std::memcpy(mapped.pData, params, sizeof(params));
        context->Unmap(constants.Get(), 0);
    }
    auto *buffer = constants.Get();
    context->PSSetConstantBuffers(12, 1, &buffer);
    if (ocean)
    {
        ID3D11ShaderResourceView *views[4]{scene_depth, ocean_normal, nullptr, ocean_cube};
        context->PSSetShaderResources(25, 4, views);
        auto *sampler = ocean_sampler.Get();
        context->PSSetSamplers(7, 1, &sampler);
    }
    context->PSSetShader(ocean ? ocean_shader.Get() : shader.Get(), nullptr, 0);
    context->OMSetBlendState(ocean ? ocean_blend.Get() : blend.Get(), nullptr, 0xffffffff);
    active = true;
}
void MapWaterPreview::set_ocean(ID3D11ShaderResourceView *normal, ID3D11ShaderResourceView *cube, float cube_mips)
{
    ocean_normal = normal;
    ocean_cube = cube;
    ocean_cube_mips = cube_mips;
}
void MapWaterPreview::set_environment(const float (*fog)[4], float fade_start, float fade_end)
{
    std::memset(environment, 0, sizeof(environment));
    if (fog)
        std::memcpy(environment[1], fog, sizeof(float) * 20);
    environment[0][2] = fade_start > 0 && fade_end > fade_start ? fade_start : 0.f;
    environment[0][3] = fade_end;
}
}
