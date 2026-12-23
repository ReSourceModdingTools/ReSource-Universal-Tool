#include "engine/studio_render.hpp"
#include "engine/model_material.hpp"
#include "engine/shader_compile_cache.hpp"
#include "foundation/core.hpp"
#include "foundation/thumbnail_view.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <d3dcompiler.h>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <rapidjson/document.h>
#include <rapidjson/error/en.h>
#include <windows.h>

namespace rsr::studio_render
{
namespace
{
using Microsoft::WRL::ComPtr;
void hr_check(HRESULT hr, const char *what)
{
    if (FAILED(hr))
        throw Error(std::string("Studio renderer: ") + what + " failed (" + std::to_string(unsigned(hr)) + ")");
}

// ---- rig file ------------------------------------------------------------------------------------
std::filesystem::path rig_file()
{
    static const std::filesystem::path file = [] {
        wchar_t buffer[32768];
        const auto n = GetModuleFileNameW(nullptr, buffer, DWORD(std::size(buffer)));
        if (!n || n >= std::size(buffer))
            return std::filesystem::path{};
        std::error_code ec;
        for (auto p = std::filesystem::path(buffer).parent_path(); !p.empty(); p = p.parent_path())
        {
            if (auto f = p / "engine/res/studio_rig.json"; std::filesystem::is_regular_file(f, ec))
                return f;
            if (p == p.parent_path())
                break;
        }
        return std::filesystem::path{};
    }();
    return file;
}
const rapidjson::Value &member(const rapidjson::Value &v, const char *name)
{
    if (!v.IsObject())
        throw Error(std::string("Studio rig: the parent of ") + name + " is not an object");
    const auto it = v.FindMember(name);
    if (it == v.MemberEnd())
        throw Error(std::string("Studio rig: ") + name + " is missing");
    return it->value;
}
double number(const rapidjson::Value &v, const char *name)
{
    const auto &m = member(v, name);
    if (!m.IsNumber() || !std::isfinite(m.GetDouble()))
        throw Error(std::string("Studio rig: ") + name + " is not a number");
    return m.GetDouble();
}
template <std::size_t N> std::array<float, N> numbers(const rapidjson::Value &v, const char *name)
{
    const auto &m = member(v, name);
    if (!m.IsArray() || m.Size() != N)
        throw Error(std::string("Studio rig: ") + name + " needs " + std::to_string(N) + " numbers");
    std::array<float, N> out{};
    for (rapidjson::SizeType i = 0; i < N; ++i)
    {
        if (!m[i].IsNumber())
            throw Error(std::string("Studio rig: ") + name + " needs " + std::to_string(N) + " numbers");
        out[i] = m[i].GetFloat();
    }
    return out;
}
Rig parse_rig(const std::string &text)
{
    rapidjson::Document d;
    d.Parse<rapidjson::kParseStopWhenDoneFlag>(text.data(), text.size());
    if (d.HasParseError())
        throw Error(std::string("Studio rig: ") + rapidjson::GetParseError_En(d.GetParseError()) + " at byte " +
                    std::to_string(d.GetErrorOffset()));
    Rig r;
    const auto &view = member(d, "view");
    r.yaw = number(view, "yaw");
    r.pitch = number(view, "pitch");
    r.fill = number(view, "fill");
    if (!(r.fill > 0))
        throw Error("Studio rig: fill must be above 0");
    const auto &raster = member(d, "raster");
    r.supersample = unsigned(std::max(1.0, number(raster, "supersample")));
    r.samples = unsigned(std::max(1.0, number(raster, "samples")));
    const auto &lights = member(d, "lights");
    if (!lights.IsArray())
        throw Error("Studio rig: lights is not a list");
    for (const auto &l : lights.GetArray())
    {
        Light o;
        o.direction = numbers<3>(l, "direction");
        o.from = float(number(l, "from"));
        o.to = float(number(l, "to"));
        o.radiance = numbers<3>(l, "color");
        for (auto &c : o.radiance)
            c *= float(number(l, "intensity"));
        r.lights.push_back(o);
    }
    const auto &ambient = member(d, "ambient");
    r.ambient = numbers<3>(ambient, "color");
    r.ambient_base = float(number(ambient, "base"));
    r.ambient_vertical = float(number(ambient, "vertical"));
    const auto &s = member(d, "surface");
    for (auto [name, value] : {std::pair{"edge_sharp", &r.edge_sharp},
                               {"edge_rough", &r.edge_rough},
                               {"gloss_to_roughness", &r.gloss_to_roughness},
                               {"diffuse_environment", &r.diffuse_environment},
                               {"diffuse_base", &r.diffuse_base},
                               {"gain", &r.gain},
                               {"emissive", &r.emissive},
                               {"default_gloss", &r.default_gloss},
                               {"default_specular", &r.default_specular}})
        *value = float(number(s, name));
    const auto &ao = member(s, "occlusion_textures");
    if (!ao.IsArray())
        throw Error("Studio rig: occlusion_textures is not a list");
    for (const auto &n : ao.GetArray())
        if (n.IsString())
            r.occlusion_textures.emplace_back(n.GetString(), n.GetStringLength());
    r.wire_width = float(number(member(d, "wire"), "width"));
    const auto &c = member(d, "clay");
    r.clay_color = numbers<3>(c, "color");
    r.clay_line_color = numbers<3>(c, "line_color");
    r.clay_key_direction = numbers<3>(c, "key_direction");
    r.clay_line_mix = float(number(c, "line_mix"));
    r.clay_line_width = float(number(c, "line_width"));
    r.clay_ambient = float(number(c, "ambient"));
    r.clay_key = float(number(c, "key"));
    r.clay_gamma = float(number(c, "gamma"));
    const auto &sh = member(d, "shadow");
    r.shadow_offset = numbers<2>(sh, "offset");
    r.shadow_blur = float(std::max(0.0, number(sh, "blur")));
    r.shadow_opacity = float(number(sh, "opacity"));
    r.shadow_color = numbers<3>(sh, "color");
    const auto &b = member(d, "bones");
    r.bone_color = numbers<3>(b, "line_color");
    r.joint_color = numbers<3>(b, "joint_color");
    r.bone_width = float(number(b, "line_width"));
    r.joint_radius = float(number(b, "joint_radius"));
    return r;
}

// ---- shaders ---------------------------------------------------------------------------------------
struct FrameConstants
{
    float right[4], up[4], toward[4]; // w: the model centre
    float place[4];                   // clip scale x, y; view-space middle x, y
    float depth[4];                   // 1/(2 radius), output width, height, supersample
};
struct RigConstants
{
    float ambient[4]; // rgb, base
    float edges[4];   // vertical ambient, edge sharp, edge rough, gloss to roughness
    float surface[4]; // diffuse environment, diffuse base, gain, emissive
    float defaults[4]; // gloss, specular, light count, line width in raster pixels
    float clay[4];    // rgb, gamma
    float line[4];    // rgb, mix
    float key[4];     // direction, amount
    float clay_light[4]; // ambient, cosine and sine of the light turn
    float shadow[4];  // rgb, opacity
    float blur[4];    // offset x, y in output pixels, sigma in output pixels
};
struct DrawConstants
{
    float flags[4];  // occlusion bound, albedo decoded by its view, specular decoded, emissive decoded
    float options[4]; // blended, additive, material bound
    float loose[4] = {1, 1, 0, 0}; // gloss scale, albedo bound, shown as authored
};
constexpr char kShader[] = R"HLSL(
cbuffer Frame:register(b0){float4 viewRight;float4 viewUp;float4 viewToward;float4 place;float4 depthSize;};
cbuffer Material:register(b1){float4 baseTint;float4 emissiveTint;float4 materialOptions;float4 bmLayer0;
 float4 bmLayer1;float4 uvRow0;float4 uvRow1;float4 bumpRow0;float4 bumpRow1;};
cbuffer Rig:register(b2){float4 ambient;float4 edges;float4 surface;float4 defaults;float4 clayColor;float4 lineColor;
 float4 clayKey;float4 clayLight;float4 shadowColor;float4 shadowBlur;};
cbuffer Draw:register(b3){float4 drawFlags;float4 drawOptions;float4 drawLoose;};
struct Light{float3 direction;float from;float3 radiance;float to;};
Texture2D albedoMap:register(t0);Texture2D normalMap:register(t1);Texture2D emissionMap:register(t2);
Texture2D glossMap:register(t3);Texture2D occlusionMap:register(t5);StructuredBuffer<Light> lights:register(t6);
Texture2D specMap:register(t27);Texture2D opacityMap:register(t29);SamplerState materialSampler:register(s0);
struct Input{float3 position:POSITION;float3 normal:NORMAL;float2 uv:TEXCOORD;};
struct Pixel{float4 position:SV_POSITION;float3 view:TEXCOORD0;float3 normal:TEXCOORD1;float2 uv:TEXCOORD2;
 float3 corner:TEXCOORD3;};
Pixel vs(Input i,uint id:SV_VertexID){Pixel o;
 const float3 p=i.position-float3(viewRight.w,viewUp.w,viewToward.w);
 o.view=float3(dot(viewRight.xyz,p),dot(viewUp.xyz,p),dot(viewToward.xyz,p));
 o.normal=float3(dot(viewRight.xyz,i.normal),dot(viewUp.xyz,i.normal),dot(viewToward.xyz,i.normal));o.uv=i.uv;
 const uint c=id%3;o.corner=float3(c==0,c==1,c==2);
 o.position=float4((o.view.xy-place.zw)*place.xy,.5+o.view.z*depthSize.x,1);return o;}
float3 unit(float3 n){return n*rsqrt(max(dot(n,n),1e-12));}
// The side of the surface the viewer sees, whichever way its triangles are wound.
float3 facing(float3 n,float3 view){float3 g=cross(ddx(view),ddy(view));if(g.z<0)g=-g;return dot(n,g)<0?-n:n;}
// Softboxes: hard edged for a mirror, widened by roughness.
float3 environment(float3 d,float roughness){
 d.xz=float2(d.x*clayLight.y-d.z*clayLight.z,d.x*clayLight.z+d.z*clayLight.y);const float b=lerp(edges.y,edges.z,roughness);
 float3 c=ambient.rgb*(ambient.w+edges.x*d.y);
 [loop]for(uint i=0;i<(uint)defaults.z;++i){const Light l=lights[i];
  c+=l.radiance*smoothstep(l.from-b,l.to+b,dot(d,l.direction));}
 return c;}
float lineCoverage(float3 corner){const float3 e=smoothstep(0,fwidth(corner)*defaults.w,corner);
 return 1-min(e.x,min(e.y,e.z));}
float4 wireps(Pixel i):SV_Target{const float l=lineCoverage(i.corner);return l.xxxx;}
float3 clay(float3 n,float cover){
 const float s=clayLight.x+clayKey.w*max(0,dot(n,unit(clayKey.xyz)));
 return pow(max(lerp(clayColor.rgb*s,lineColor.rgb,cover*lineColor.w),0),clayColor.w);}
float4 clayps(Pixel i):SV_Target{const float3 n=facing(unit(i.normal),i.view);
 return float4(clay(n,lineCoverage(i.corner)),1);}
float3 decoded(float3 c,float already){return already>.5?c:pow(max(c,0),2.2);}
float4 texturedps(Pixel i):SV_Target{
 float3 n=facing(unit(i.normal),i.view);
 if(drawOptions.z<.5)return float4(clay(n,0),1);
 const uint flags=(uint)materialOptions.x;
 const float2 bumpUv=(flags&2048)?float2(dot(float3(i.uv,1),bumpRow0.xyz),dot(float3(i.uv,1),bumpRow1.xyz)):i.uv;
 float2 uv=i.uv;
 if(flags&1024){const float3 st=float3(uv,(flags&16384)?0:1);uv=float2(dot(st,uvRow0.xyz),dot(st,uvRow1.xyz));}
 float4 base=albedoMap.Sample(materialSampler,uv);base.rgb=decoded(base.rgb,drawFlags.y);
 if(drawLoose.y<.5)base=float4(clayColor.rgb,1);
 base*=baseTint;
 if(drawLoose.z>.5)return float4(pow(saturate(base.rgb),1/2.2),1);
 if(flags&8192)base.a*=opacityMap.Sample(materialSampler,uv).r;
 if(materialOptions.y>=0)clip(base.a-materialOptions.y);
 if(flags&2){
  const float3 s=normalMap.Sample(materialSampler,bumpUv).rgb;float2 xy=s.rg;
  if(materialOptions.z<.5)xy=xy*2-1;xy*=materialOptions.w;
  const float3 local=materialOptions.z>1.5?s*2-1:float3(xy,sqrt(saturate(1-dot(xy,xy))));
  // Tangent frame from screen derivatives, image y up.
  const float3 dp1=ddx(i.view),dp2=-ddy(i.view);const float2 d1=ddx(bumpUv),d2=-ddy(bumpUv);
  const float3 a=cross(dp2,n),b=cross(n,dp1);const float3 t=a*d1.x+b*d2.x,bt=a*d1.y+b*d2.y;
  const float k=rsqrt(max(max(dot(t,t),dot(bt,bt)),1e-20));
  n=unit(t*k*local.x+bt*k*local.y+n*local.z);
 }
 float3 c;
 if(flags&16)c=base.rgb;
 else{
  const float gloss=(flags&8)?saturate(glossMap.Sample(materialSampler,uv).r*drawLoose.x):defaults.x;
  const float3 spec=(flags&4096)?decoded(specMap.Sample(materialSampler,uv).rgb,drawFlags.z):defaults.y;
  const float ao=drawFlags.x>.5?occlusionMap.Sample(materialSampler,uv).r:1;
  const float roughness=1-gloss*edges.w;const float3 eye=float3(0,0,1);
  const float3 fresnel=spec+(max(gloss.xxx,spec)-spec)*pow(1-saturate(dot(n,eye)),5);
  const float3 diffuse=base.rgb*(environment(n,1)*surface.x+surface.y);
  c=(diffuse+environment(reflect(-eye,n),roughness)*fresnel)*ao*surface.z;
 }
 if(flags&32){const float mask=(flags&64)?emissionMap.Sample(materialSampler,uv).r:base.a;
  c=lerp(c,base.rgb*emissiveTint.rgb,saturate(mask));}
 if(flags&4)c+=decoded(emissionMap.Sample(materialSampler,uv).rgb,drawFlags.w)*emissiveTint.rgb*surface.w;
 c=max(c,0);c=saturate((c*(2.51*c+.03))/(c*(2.43*c+.59)+.14));c=pow(c,1/2.2);
 if(drawOptions.x<.5)return float4(c,1);
 const float a=saturate(base.a);
 return drawOptions.y>.5?float4(c*a,0):float4(c*a,a);}
float4 fullvs(uint id:SV_VertexID):SV_POSITION{return float4(id==1?3:-1,id==2?3:-1,0,1);}
Texture2D<float4> raster:register(t0);Texture2D<float> coverage:register(t1);
float4 average(int2 pixel){const int s=(int)depthSize.w;float4 c=0;
 [loop]for(int y=0;y<s;++y)[loop]for(int x=0;x<s;++x)c+=raster.Load(int3(pixel*s+int2(x,y),0));return c/(s*s);}
float coverageps(float4 p:SV_POSITION):SV_Target{return average((int2)p.xy).a;}
float blur(int2 pixel,int2 step){const float sigma=shadowBlur.z;const int reach=(int)ceil(sigma*3);
 float sum=0,weight=0;const int2 size=(int2)depthSize.yz;
 [loop]for(int k=-reach;k<=reach;++k){const float w=exp(-.5*k*k/max(sigma*sigma,1e-6));weight+=w;
  const int2 q=pixel+step*k;if(all(q>=0)&&all(q<size))sum+=coverage.Load(int3(q,0))*w;}
 return sum/max(weight,1e-6);}
float blurxps(float4 p:SV_POSITION):SV_Target{return blur((int2)p.xy-(int2)round(shadowBlur.xy),int2(1,0));}
float bluryps(float4 p:SV_POSITION):SV_Target{return blur((int2)p.xy,int2(0,1));}
// The cutout over its shadow, as straight alpha.
float4 compositeps(float4 p:SV_POSITION):SV_Target{const float4 c=average((int2)p.xy);
 const float s=coverage.Load(int3((int2)p.xy,0))*shadowColor.w*(1-c.a);const float a=c.a+s;
 return a>1e-5?float4((c.rgb+shadowColor.rgb*s)/a,a):0;}
)HLSL";
bool view_decodes(ID3D11ShaderResourceView *view)
{
    if (!view)
        return false;
    D3D11_SHADER_RESOURCE_VIEW_DESC d{};
    view->GetDesc(&d);
    switch (d.Format)
    {
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
    case DXGI_FORMAT_BC1_UNORM_SRGB:
    case DXGI_FORMAT_BC2_UNORM_SRGB:
    case DXGI_FORMAT_BC3_UNORM_SRGB:
    case DXGI_FORMAT_BC7_UNORM_SRGB:
    // Float formats store linear light.
    case DXGI_FORMAT_BC6H_UF16:
    case DXGI_FORMAT_BC6H_SF16:
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
    case DXGI_FORMAT_R11G11B10_FLOAT:
        return true;
    default:
        return false;
    }
}
}

std::shared_ptr<const Rig> rig()
{
    // The file is checked once a second at most: views ask every frame.
    static std::mutex mu;
    static std::shared_ptr<const Rig> current;
    static std::filesystem::file_time_type stamp{};
    static std::chrono::steady_clock::time_point checked{};
    static std::string failure;
    std::lock_guard lock(mu);
    const auto now = std::chrono::steady_clock::now();
    if ((current || !failure.empty()) && now - checked < std::chrono::seconds(1))
    {
        if (!failure.empty())
            throw Error(failure);
        return current;
    }
    checked = now;
    const auto file = rig_file();
    std::error_code ec;
    const auto t = std::filesystem::last_write_time(file, ec);
    if (!ec && current && failure.empty() && t == stamp)
        return current;
    try
    {
        if (file.empty() || ec)
            throw Error("engine/res/studio_rig.json was not found next to RUT");
        std::ifstream in(file, std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), {});
        if (!in)
            throw Error("engine/res/studio_rig.json could not be read");
        auto next = std::make_shared<Rig>(parse_rig(text));
        next->revision = std::hash<std::string>{}(text);
        current = std::move(next);
        stamp = t;
        failure.clear();
    }
    catch (const std::exception &e)
    {
        failure = e.what();
        throw;
    }
    return current;
}

std::array<float, 2> Projection::pixel(const std::array<float, 3> &p) const
{
    const double v[3] = {p[0] - centre[0], p[1] - centre[1], p[2] - centre[2]};
    const double x = right[0] * v[0] + right[1] * v[1] + right[2] * v[2],
                 y = up[0] * v[0] + up[1] * v[1] + up[2] * v[2];
    return {float(anchor_x + (x - middle_x) * scale), float(anchor_y - (y - middle_y) * scale)};
}
Projection fit(std::span<const float> points, const Rig &rig, const View &view, unsigned width, unsigned height)
{
    Projection out;
    out.width = std::max(1u, width);
    out.height = std::max(1u, height);
    double lo[3] = {INFINITY, INFINITY, INFINITY}, hi[3] = {-INFINITY, -INFINITY, -INFINITY};
    thumbnail_view::Footprint footprint;
    for (std::size_t i = 0; i + 2 < points.size(); i += 3)
    {
        for (int k = 0; k < 3; ++k)
        {
            lo[k] = std::min(lo[k], double(points[i + k]));
            hi[k] = std::max(hi[k], double(points[i + k]));
        }
        footprint.add(points[i], points[i + 1]);
    }
    if (!(lo[0] <= hi[0]))
        throw Error("Studio renderer: the model has no points");
    for (int k = 0; k < 3; ++k)
        out.centre[k] = (lo[k] + hi[k]) * .5;
    // The long side of the footprint faces the viewer with the model's forward end on the right. A round or square
    // footprint has no long side and keeps the format's own forward (+X).
    double side = 0;
    {
        const double n = footprint.n, mx = footprint.sx / n, my = footprint.sy / n, cxx = footprint.sxx / n - mx * mx,
                     cyy = footprint.syy / n - my * my, cxy = footprint.sxy / n - mx * my, mean = (cxx + cyy) * .5,
                     spread = std::sqrt((cxx - cyy) * (cxx - cyy) * .25 + cxy * cxy);
        if (std::isfinite(mean) && std::isfinite(spread) && mean > 0)
            side = .5 * std::atan2(2 * cxy, cxx - cyy) * std::clamp(spread / mean, 0.0, 1.0);
    }
    out.light = view.light;
    const double yaw = side + rig.yaw + view.yaw, pitch = rig.pitch + view.pitch;
    const double cy = std::cos(yaw), sy = std::sin(yaw), cp = std::cos(pitch), sp = std::sin(pitch);
    const std::array<double, 3> r{cy, sy, 0}, f{sy * cp, -cy * cp, sp};
    out.right = r;
    out.toward = f;
    out.up = {f[1] * r[2] - f[2] * r[1], f[2] * r[0] - f[0] * r[2], f[0] * r[1] - f[1] * r[0]};
    double x0 = INFINITY, x1 = -INFINITY, y0 = INFINITY, y1 = -INFINITY, radius = 0;
    for (std::size_t i = 0; i + 2 < points.size(); i += 3)
    {
        const double v[3] = {points[i] - out.centre[0], points[i + 1] - out.centre[1], points[i + 2] - out.centre[2]};
        const double x = out.right[0] * v[0] + out.right[1] * v[1], y = out.up[0] * v[0] + out.up[1] * v[1] +
                                                                        out.up[2] * v[2];
        x0 = std::min(x0, x);
        x1 = std::max(x1, x);
        y0 = std::min(y0, y);
        y1 = std::max(y1, y);
        radius = std::max(radius, std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]));
    }
    out.radius = std::max(radius, 1e-3);
    // Room for the drop shadow (2 sigma) on every side.
    const double h = out.height, spread = 2.0 * rig.shadow_blur * h, dx = rig.shadow_offset[0] * h,
                 dy = rig.shadow_offset[1] * h;
    const double left = std::max(0.0, spread - dx), right = std::max(0.0, spread + dx), top = std::max(0.0, spread - dy),
                 bottom = std::max(0.0, spread + dy);
    const double w_room = std::max(1.0, out.width - left - right), h_room = std::max(1.0, h - top - bottom);
    out.scale = rig.fill * std::min(w_room / std::max(x1 - x0, 1e-6), h_room / std::max(y1 - y0, 1e-6)) *
                std::max(view.zoom, 1e-3);
    out.middle_x = (x0 + x1) * .5;
    out.middle_y = (y0 + y1) * .5;
    out.anchor_x = left + w_room * .5;
    out.anchor_y = top + h_room * .5;
    return out;
}

struct Renderer::Impl
{
    ComPtr<ID3D11Device> device;
    ComPtr<ID3DBlob> vs_code;
    ComPtr<ID3D11VertexShader> vs, full_vs;
    ComPtr<ID3D11PixelShader> textured_ps, clay_ps, wire_ps, coverage_ps, blur_x_ps, blur_y_ps, composite_ps;
    ComPtr<ID3D11InputLayout> layout;
    unsigned layout_position = 0, layout_normal = 0, layout_uv = 0;
    ComPtr<ID3D11RasterizerState> raster;
    ComPtr<ID3D11DepthStencilState> depth_write, depth_read, depth_off;
    ComPtr<ID3D11BlendState> over, additive;
    ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11Buffer> frame, rig, draw, lights, surface;
    ComPtr<ID3D11ShaderResourceView> lights_view;
    std::uint64_t lights_revision = 0;
    // Raster targets shared by every view: grown when a larger image is asked for, drawn through a viewport.
    unsigned width = 0, height = 0, samples = 0, out_width = 0, out_height = 0;
    ComPtr<ID3D11Texture2D> color, resolved, depth;
    ComPtr<ID3D11RenderTargetView> color_rtv;
    ComPtr<ID3D11DepthStencilView> dsv;
    ComPtr<ID3D11ShaderResourceView> resolved_view;
    ComPtr<ID3D11Texture2D> shadow[2];
    ComPtr<ID3D11RenderTargetView> shadow_rtv[2];
    ComPtr<ID3D11ShaderResourceView> shadow_view[2];

    // Loose maps go to the slots a game material uses, so both are shaded the same way.
    void bind_surface(ID3D11DeviceContext &ctx, const Surface &f, DrawConstants &dc)
    {
        constexpr float kNormal = 2, kEmissive = 4, kGloss = 8, kSpecular = 4096;
        struct Constants
        {
            float tint[4], emissive[4], options[4], unused[6][4];
        } c{};
        for (int k = 0; k < 3; ++k)
            c.tint[k] = f.tint[size_t(k)], c.emissive[k] = 1;
        c.tint[3] = c.emissive[3] = 1;
        c.options[0] = (f.normal ? kNormal : 0) + (f.emissive ? kEmissive : 0) + (f.gloss ? kGloss : 0) +
                       (f.specular ? kSpecular : 0);
        c.options[1] = -1; // no alpha test
        c.options[3] = 1;  // normal strength
        if (!surface)
            surface = constants(sizeof c);
        ctx.UpdateSubresource(surface.Get(), 0, nullptr, &c, 0, 0);
        ID3D11Buffer *buffer = surface.Get();
        ctx.PSSetConstantBuffers(1, 1, &buffer);
        ID3D11ShaderResourceView *maps[] = {f.albedo, f.normal, f.emissive, f.gloss, nullptr, f.occlusion};
        ctx.PSSetShaderResources(0, UINT(std::size(maps)), maps);
        ctx.PSSetShaderResources(27, 1, &f.specular);
        ctx.PSSetSamplers(0, 1, sampler.GetAddressOf());
        dc.flags[0] = f.occlusion ? 1.f : 0.f;
        dc.flags[1] = view_decodes(f.albedo) ? 1.f : 0.f;
        dc.flags[2] = view_decodes(f.specular) ? 1.f : 0.f;
        dc.flags[3] = view_decodes(f.emissive) ? 1.f : 0.f;
        dc.options[2] = 1;
        dc.loose[0] = f.gloss_scale;
        dc.loose[1] = f.albedo ? 1.f : 0.f;
        dc.loose[2] = f.flat ? 1.f : 0.f;
    }
    ComPtr<ID3DBlob> compile(const char *entry, const char *profile)
    {
        ComPtr<ID3DBlob> code, errors;
        const auto hr = compile_shader_cached(kShader, sizeof kShader - 1, "ReSource studio renderer", nullptr, nullptr,
                                              entry, profile, D3DCOMPILE_ENABLE_STRICTNESS, 0, &code, &errors);
        if (FAILED(hr))
            throw Error(std::string("Studio renderer shader ") + entry + ": " +
                        (errors ? std::string(static_cast<const char *>(errors->GetBufferPointer()),
                                              errors->GetBufferSize())
                                : "compile failed"));
        return code;
    }
    ComPtr<ID3D11PixelShader> pixel_shader(const char *entry)
    {
        const auto code = compile(entry, "ps_5_0");
        ComPtr<ID3D11PixelShader> out;
        hr_check(device->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &out), entry);
        return out;
    }
    ComPtr<ID3D11Buffer> constants(unsigned bytes)
    {
        D3D11_BUFFER_DESC d{};
        d.ByteWidth = bytes;
        d.Usage = D3D11_USAGE_DEFAULT;
        d.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        ComPtr<ID3D11Buffer> out;
        hr_check(device->CreateBuffer(&d, nullptr, &out), "constant buffer");
        return out;
    }
    unsigned supported_samples(unsigned wanted) const
    {
        for (unsigned n = std::min(wanted, unsigned(D3D11_MAX_MULTISAMPLE_SAMPLE_COUNT)); n > 1; --n)
        {
            UINT a = 0, b = 0;
            if (SUCCEEDED(device->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM, n, &a)) && a &&
                SUCCEEDED(device->CheckMultisampleQualityLevels(DXGI_FORMAT_D32_FLOAT, n, &b)) && b)
                return n;
        }
        return 1;
    }
    void ensure(unsigned out_w, unsigned out_h, unsigned supersample, unsigned wanted_samples)
    {
        const unsigned count = supported_samples(wanted_samples), w = out_w * supersample, h = out_h * supersample;
        if (!color || w > width || h > height || count != samples)
        {
            const unsigned nw = std::max(w, count == samples ? width : 0u), nh = std::max(h, count == samples ? height : 0u);
            color.Reset();
            resolved.Reset();
            depth.Reset();
            D3D11_TEXTURE2D_DESC d{};
            d.Width = nw;
            d.Height = nh;
            d.MipLevels = d.ArraySize = 1;
            d.SampleDesc.Count = count;
            d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            d.BindFlags = D3D11_BIND_RENDER_TARGET;
            hr_check(device->CreateTexture2D(&d, nullptr, &color), "raster target");
            hr_check(device->CreateRenderTargetView(color.Get(), nullptr, color_rtv.ReleaseAndGetAddressOf()),
                     "raster view");
            d.Format = DXGI_FORMAT_D32_FLOAT;
            d.BindFlags = D3D11_BIND_DEPTH_STENCIL;
            hr_check(device->CreateTexture2D(&d, nullptr, &depth), "depth target");
            hr_check(device->CreateDepthStencilView(depth.Get(), nullptr, dsv.ReleaseAndGetAddressOf()), "depth view");
            d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            d.SampleDesc.Count = 1;
            d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            hr_check(device->CreateTexture2D(&d, nullptr, &resolved), "resolve target");
            hr_check(device->CreateShaderResourceView(resolved.Get(), nullptr, resolved_view.ReleaseAndGetAddressOf()),
                     "resolve view");
            width = nw;
            height = nh;
            samples = count;
        }
        if (!shadow[0] || out_w > out_width || out_h > out_height)
        {
            out_width = std::max(out_w, out_width);
            out_height = std::max(out_h, out_height);
            D3D11_TEXTURE2D_DESC d{};
            d.Width = out_width;
            d.Height = out_height;
            d.MipLevels = d.ArraySize = d.SampleDesc.Count = 1;
            d.Format = DXGI_FORMAT_R16_FLOAT;
            d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
            for (int i = 0; i < 2; ++i)
            {
                hr_check(device->CreateTexture2D(&d, nullptr, shadow[i].ReleaseAndGetAddressOf()), "shadow target");
                hr_check(device->CreateRenderTargetView(shadow[i].Get(), nullptr,
                                                        shadow_rtv[i].ReleaseAndGetAddressOf()),
                         "shadow target view");
                hr_check(device->CreateShaderResourceView(shadow[i].Get(), nullptr,
                                                          shadow_view[i].ReleaseAndGetAddressOf()),
                         "shadow view");
            }
        }
    }
};

Renderer::Renderer(ID3D11Device *device) : impl_(std::make_unique<Impl>())
{
    auto &s = *impl_;
    s.device = device;
    s.vs_code = s.compile("vs", "vs_5_0");
    hr_check(device->CreateVertexShader(s.vs_code->GetBufferPointer(), s.vs_code->GetBufferSize(), nullptr, &s.vs),
             "vertex shader");
    const auto full = s.compile("fullvs", "vs_5_0");
    hr_check(device->CreateVertexShader(full->GetBufferPointer(), full->GetBufferSize(), nullptr, &s.full_vs),
             "full screen shader");
    s.textured_ps = s.pixel_shader("texturedps");
    s.clay_ps = s.pixel_shader("clayps");
    s.wire_ps = s.pixel_shader("wireps");
    s.coverage_ps = s.pixel_shader("coverageps");
    s.blur_x_ps = s.pixel_shader("blurxps");
    s.blur_y_ps = s.pixel_shader("bluryps");
    s.composite_ps = s.pixel_shader("compositeps");
    D3D11_RASTERIZER_DESC rs{};
    rs.FillMode = D3D11_FILL_SOLID;
    rs.CullMode = D3D11_CULL_NONE;
    rs.FrontCounterClockwise = TRUE;
    rs.DepthClipEnable = TRUE;
    rs.MultisampleEnable = TRUE;
    hr_check(device->CreateRasterizerState(&rs, &s.raster), "rasterizer");
    D3D11_DEPTH_STENCIL_DESC ds{};
    ds.DepthEnable = TRUE;
    ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    ds.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
    hr_check(device->CreateDepthStencilState(&ds, &s.depth_write), "depth state");
    ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    hr_check(device->CreateDepthStencilState(&ds, &s.depth_read), "depth state");
    ds.DepthEnable = FALSE;
    ds.DepthFunc = D3D11_COMPARISON_ALWAYS;
    hr_check(device->CreateDepthStencilState(&ds, &s.depth_off), "depth state");
    D3D11_BLEND_DESC bd{};
    auto &rt = bd.RenderTarget[0];
    rt.BlendEnable = TRUE;
    rt.SrcBlend = rt.SrcBlendAlpha = D3D11_BLEND_ONE;
    rt.DestBlend = rt.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    rt.BlendOp = rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
    rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    hr_check(device->CreateBlendState(&bd, &s.over), "blend state");
    rt.DestBlend = rt.DestBlendAlpha = D3D11_BLEND_ONE;
    hr_check(device->CreateBlendState(&bd, &s.additive), "blend state");
    s.frame = s.constants(sizeof(FrameConstants));
    s.rig = s.constants(sizeof(RigConstants));
    s.draw = s.constants(sizeof(DrawConstants));
    D3D11_SAMPLER_DESC wrap{};
    wrap.Filter = D3D11_FILTER_ANISOTROPIC;
    wrap.MaxAnisotropy = D3D11_REQ_MAXANISOTROPY;
    wrap.AddressU = wrap.AddressV = wrap.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    wrap.MaxLOD = D3D11_FLOAT32_MAX;
    hr_check(device->CreateSamplerState(&wrap, &s.sampler), "surface sampler");
}
Renderer::~Renderer() = default;
std::uint64_t Renderer::bytes() const
{
    const auto &s = *impl_;
    return std::uint64_t(s.width) * s.height * (8ull * std::max(1u, s.samples) + 4) +
           std::uint64_t(s.out_width) * s.out_height * 4;
}

void Renderer::draw(ID3D11DeviceContext *context, const Rig &rig, const Projection &p, const Geometry &geometry,
                    std::span<const Range> ranges, Style style, Image &image)
{
    auto &s = *impl_;
    if (!context || !geometry.vertices)
        throw Error("Studio renderer: no context or geometry");
    const unsigned most = D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION;
    if (p.width > most || p.height > most)
        throw Error("Studio renderer: the image is larger than a D3D11 texture");
    const unsigned supersample =
        std::clamp(rig.supersample, 1u, std::max(1u, std::min(most / p.width, most / p.height)));
    if (!image.texture || image.width != p.width || image.height != p.height)
    {
        image = Image{};
        D3D11_TEXTURE2D_DESC d{};
        d.Width = p.width;
        d.Height = p.height;
        d.MipLevels = d.ArraySize = d.SampleDesc.Count = 1;
        d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        hr_check(s.device->CreateTexture2D(&d, nullptr, &image.texture), "output image");
        hr_check(s.device->CreateRenderTargetView(image.texture.Get(), nullptr, &image.target), "output target");
        hr_check(s.device->CreateShaderResourceView(image.texture.Get(), nullptr, &image.view), "output view");
        image.width = p.width;
        image.height = p.height;
    }
    s.ensure(p.width, p.height, supersample, rig.samples);
    if (!s.layout || s.layout_position != geometry.position || s.layout_normal != geometry.normal ||
        s.layout_uv != geometry.uv)
    {
        const D3D11_INPUT_ELEMENT_DESC e[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, geometry.position, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, geometry.normal, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, geometry.uv, D3D11_INPUT_PER_VERTEX_DATA, 0}};
        hr_check(s.device->CreateInputLayout(e, UINT(std::size(e)), s.vs_code->GetBufferPointer(),
                                             s.vs_code->GetBufferSize(), s.layout.ReleaseAndGetAddressOf()),
                 "input layout");
        s.layout_position = geometry.position;
        s.layout_normal = geometry.normal;
        s.layout_uv = geometry.uv;
    }
    if (!rig.lights.empty() && (!s.lights_view || s.lights_revision != rig.revision))
    {
        struct Record
        {
            float direction[3], from, radiance[3], to;
        };
        std::vector<Record> records;
        for (const auto &l : rig.lights)
            records.push_back({{l.direction[0], l.direction[1], l.direction[2]},
                               l.from,
                               {l.radiance[0], l.radiance[1], l.radiance[2]},
                               l.to});
        D3D11_BUFFER_DESC d{};
        d.ByteWidth = UINT(records.size() * sizeof(Record));
        d.Usage = D3D11_USAGE_IMMUTABLE;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        d.StructureByteStride = sizeof(Record);
        D3D11_SUBRESOURCE_DATA init{records.data(), 0, 0};
        hr_check(s.device->CreateBuffer(&d, &init, s.lights.ReleaseAndGetAddressOf()), "light list");
        hr_check(s.device->CreateShaderResourceView(s.lights.Get(), nullptr, s.lights_view.ReleaseAndGetAddressOf()),
                 "light list view");
        s.lights_revision = rig.revision;
    }
    auto &ctx = *context;
    const float raster_w = float(p.width * supersample), raster_h = float(p.height * supersample);
    FrameConstants fc{};
    for (int k = 0; k < 3; ++k)
    {
        fc.right[k] = float(p.right[k]);
        fc.up[k] = float(p.up[k]);
        fc.toward[k] = float(p.toward[k]);
    }
    fc.right[3] = float(p.centre[0]);
    fc.up[3] = float(p.centre[1]);
    fc.toward[3] = float(p.centre[2]);
    fc.place[0] = float(2 * p.scale / p.width);
    fc.place[1] = float(2 * p.scale / p.height);
    // The anchor pixel maps to clip space through the middle point.
    fc.place[2] = float(p.middle_x - (p.anchor_x - p.width * .5) / p.scale);
    fc.place[3] = float(p.middle_y + (p.anchor_y - p.height * .5) / p.scale);
    fc.depth[0] = float(.5 / (p.radius * 1.001));
    fc.depth[1] = float(p.width);
    fc.depth[2] = float(p.height);
    fc.depth[3] = float(supersample);
    ctx.UpdateSubresource(s.frame.Get(), 0, nullptr, &fc, 0, 0);
    const float line = (style == Wire ? rig.wire_width : rig.clay_line_width) * float(supersample);
    RigConstants rc{
        {rig.ambient[0], rig.ambient[1], rig.ambient[2], rig.ambient_base},
        {rig.ambient_vertical, rig.edge_sharp, rig.edge_rough, rig.gloss_to_roughness},
        {rig.diffuse_environment, rig.diffuse_base, rig.gain, rig.emissive},
        {rig.default_gloss, rig.default_specular, float(rig.lights.size()), line},
        {rig.clay_color[0], rig.clay_color[1], rig.clay_color[2], rig.clay_gamma},
        {rig.clay_line_color[0], rig.clay_line_color[1], rig.clay_line_color[2], rig.clay_line_mix},
        {rig.clay_key_direction[0], rig.clay_key_direction[1], rig.clay_key_direction[2], rig.clay_key},
        {rig.clay_ambient, float(std::cos(p.light)), float(std::sin(p.light)), 0},
        {rig.shadow_color[0], rig.shadow_color[1], rig.shadow_color[2], style == Wire ? 0.f : rig.shadow_opacity},
        {rig.shadow_offset[0] * p.height, rig.shadow_offset[1] * p.height, rig.shadow_blur * p.height, 0}};
    ctx.UpdateSubresource(s.rig.Get(), 0, nullptr, &rc, 0, 0);

    ID3D11RenderTargetView *rtv = s.color_rtv.Get();
    const float clear[4] = {};
    ctx.OMSetRenderTargets(1, &rtv, s.dsv.Get());
    ctx.ClearRenderTargetView(rtv, clear);
    ctx.ClearDepthStencilView(s.dsv.Get(), D3D11_CLEAR_DEPTH, 0, 0);
    D3D11_VIEWPORT vp{0, 0, raster_w, raster_h, 0, 1};
    ctx.RSSetViewports(1, &vp);
    ctx.RSSetState(s.raster.Get());
    ctx.IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx.IASetInputLayout(s.layout.Get());
    const UINT stride = geometry.stride, offset = 0;
    ctx.IASetVertexBuffers(0, 1, &geometry.vertices, &stride, &offset);
    ctx.VSSetShader(s.vs.Get(), nullptr, 0);
    ctx.HSSetShader(nullptr, nullptr, 0);
    ctx.DSSetShader(nullptr, nullptr, 0);
    ctx.GSSetShader(nullptr, nullptr, 0);
    ID3D11Buffer *frame = s.frame.Get(), *rig_buffer = s.rig.Get(), *draw_buffer = s.draw.Get();
    ctx.VSSetConstantBuffers(0, 1, &frame);
    ctx.PSSetConstantBuffers(0, 1, &frame);
    ctx.PSSetConstantBuffers(2, 1, &rig_buffer);
    ctx.PSSetConstantBuffers(3, 1, &draw_buffer);
    if (style == Textured)
    {
        ID3D11ShaderResourceView *lights = s.lights_view.Get();
        ctx.PSSetShader(s.textured_ps.Get(), nullptr, 0);
        for (const bool blended : {false, true})
            for (const auto &r : ranges)
            {
                const auto *m = !r.surface && r.material && *r.material ? r.material : nullptr;
                if ((m && (m->transparent || m->additive)) != blended)
                    continue;
                DrawConstants dc{};
                if (m)
                {
                    m->bind_map(&ctx, 1); // also sets the game's blend state: replaced below
                    ComPtr<ID3D11ShaderResourceView> occlusion;
                    for (const auto &name : rig.occlusion_textures)
                        if (!occlusion)
                            occlusion = m->texture_named(name);
                    ID3D11ShaderResourceView *o = occlusion.Get();
                    ctx.PSSetShaderResources(5, 1, &o);
                    dc.flags[0] = o ? 1.f : 0.f;
                    ID3D11ShaderResourceView *bound[3] = {};
                    ctx.PSGetShaderResources(0, 1, &bound[0]);
                    ctx.PSGetShaderResources(27, 1, &bound[1]);
                    ctx.PSGetShaderResources(2, 1, &bound[2]);
                    for (int k = 0; k < 3; ++k)
                    {
                        dc.flags[1 + k] = view_decodes(bound[k]) ? 1.f : 0.f;
                        if (bound[k])
                            bound[k]->Release();
                    }
                    dc.options[0] = blended ? 1.f : 0.f;
                    dc.options[1] = m->additive ? 1.f : 0.f;
                    dc.options[2] = 1;
                }
                else if (r.surface)
                    s.bind_surface(ctx, *r.surface, dc);
                ctx.PSSetShaderResources(6, 1, &lights);
                ctx.UpdateSubresource(s.draw.Get(), 0, nullptr, &dc, 0, 0);
                ctx.OMSetBlendState(blended ? (m->additive ? s.additive.Get() : s.over.Get()) : nullptr, nullptr,
                                    0xffffffff);
                ctx.OMSetDepthStencilState(blended ? s.depth_read.Get() : s.depth_write.Get(), 0);
                ctx.Draw(r.count, r.first);
            }
    }
    else
    {
        ctx.PSSetShader(style == Wire ? s.wire_ps.Get() : s.clay_ps.Get(), nullptr, 0);
        ctx.OMSetBlendState(style == Wire ? s.over.Get() : nullptr, nullptr, 0xffffffff);
        ctx.OMSetDepthStencilState(style == Wire ? s.depth_off.Get() : s.depth_write.Get(), 0);
        for (const auto &r : ranges)
            ctx.Draw(r.count, r.first);
    }
    if (s.samples > 1)
        ctx.ResolveSubresource(s.resolved.Get(), 0, s.color.Get(), 0, DXGI_FORMAT_R8G8B8A8_UNORM);
    else
        ctx.CopyResource(s.resolved.Get(), s.color.Get());

    // Drop shadow from the coverage, then the cutout over it.
    ctx.OMSetBlendState(nullptr, nullptr, 0xffffffff);
    ctx.OMSetDepthStencilState(s.depth_off.Get(), 0);
    ctx.IASetInputLayout(nullptr);
    ctx.VSSetShader(s.full_vs.Get(), nullptr, 0);
    vp.Width = float(p.width);
    vp.Height = float(p.height);
    ctx.RSSetViewports(1, &vp);
    auto pass = [&](ID3D11RenderTargetView *target, ID3D11PixelShader *ps, ID3D11ShaderResourceView *color,
                    ID3D11ShaderResourceView *coverage) {
        ID3D11ShaderResourceView *none[2] = {}, *views[2] = {color, coverage};
        ctx.PSSetShaderResources(0, 2, none);
        ctx.OMSetRenderTargets(1, &target, nullptr);
        ctx.PSSetShader(ps, nullptr, 0);
        ctx.PSSetShaderResources(0, 2, views);
        ctx.Draw(3, 0);
        ctx.PSSetShaderResources(0, 2, none);
    };
    ID3D11ShaderResourceView *resolved = s.resolved_view.Get();
    if (rc.shadow[3] > 0)
    {
        pass(s.shadow_rtv[0].Get(), s.coverage_ps.Get(), resolved, nullptr);
        pass(s.shadow_rtv[1].Get(), s.blur_x_ps.Get(), nullptr, s.shadow_view[0].Get());
        pass(s.shadow_rtv[0].Get(), s.blur_y_ps.Get(), nullptr, s.shadow_view[1].Get());
    }
    pass(image.target.Get(), s.composite_ps.Get(), resolved, s.shadow_view[0].Get());
}
}
