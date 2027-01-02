// S4 thumbnail cache. See engine/ui_thumbnails.hpp.
#include "engine/ui_thumbnails.hpp"
#include "foundation/core.hpp"
#include "engine/texture_gpu.hpp"
#include "formats/texture_export_options.hpp"
#include "formats/vtf_preview.hpp"
#include "engine/shader_compile_cache.hpp"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "foundation/map_parallel.hpp"
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <type_traits>
#include <limits>
#include <string>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cmath>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <unordered_map>
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")

namespace rsr::ui
{
using Microsoft::WRL::ComPtr;
namespace
{
std::atomic<bool> joining{false}; // trivially destructible: read while static pools are torn down

constexpr unsigned kSide[2] = {thumb_side(ThumbSize::Small), thumb_side(ThumbSize::Large)};
constexpr unsigned kPageSlices = 64;
constexpr std::uint64_t kStaleFrames = 90; // a queued thumbnail not requested for this many frames is dropped

void hr_check(HRESULT h, const char *what)
{
    if (FAILED(h))
        throw Error(std::string(what) + " failed (HRESULT " + std::to_string(unsigned(h)) + ")");
}

std::string lower_ext(const std::filesystem::path &p)
{
    auto e = p.extension().string();
    for (auto &c : e)
        c = char(std::tolower(static_cast<unsigned char>(c)));
    return e;
}

/* ---------- image helpers (all pixel work runs on the GPU, see GpuResolve) ---------- */

// Area-average resample of src into a w x h image (GPU).
RgbaImage resample(const RgbaImage &src, unsigned w, unsigned h);
void fit_size(unsigned w, unsigned h, unsigned side, unsigned &fw, unsigned &fh)
{
    if (!w || !h)
    {
        fw = fh = 0;
        return;
    }
    const double s = double(side) / std::max(w, h);
    fw = std::max(1u, unsigned(std::lround(w * s)));
    fh = std::max(1u, unsigned(std::lround(h * s)));
    if (w <= side && h <= side)
    {
        fw = w;
        fh = h;
    }
}
// Centres an image of at most side x side on a transparent square (GPU resample and placement).
RgbaImage into_square(const RgbaImage &img, unsigned side);

/* ---------- WIC ---------- */

/* Preview inputs are bounded only by the memory that is free right now, never by a fixed size. */
std::uint64_t available_ram()
{
    MEMORYSTATUSEX m{};
    m.dwLength = sizeof m;
    return GlobalMemoryStatusEx(&m) ? m.ullAvailPhys : 0;
}
void require_memory(std::uint64_t bytes, const char *what)
{
    const auto free = available_ram();
    if (free && bytes > free)
        throw Error(std::string(what) + " needs more memory than is free");
}

struct ComApartment
{
    bool own = false;
    ComApartment() { own = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)); }
    ~ComApartment()
    {
        if (own)
            CoUninitialize();
    }
};

RgbaImage wic_load(const std::filesystem::path &path, unsigned max_side, unsigned *full_w = nullptr,
                   unsigned *full_h = nullptr)
{
    ComApartment com;
    ComPtr<IWICImagingFactory> factory;
    hr_check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)),
             "WIC factory");
    ComPtr<IWICBitmapDecoder> decoder;
    hr_check(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand,
                                                &decoder),
             "WIC open image");
    ComPtr<IWICBitmapFrameDecode> frame;
    hr_check(decoder->GetFrame(0, &frame), "WIC frame");
    UINT w = 0, h = 0;
    hr_check(frame->GetSize(&w, &h), "WIC size");
    if (!w || !h)
        throw Error("Image has no pixels");
    if (full_w)
        *full_w = w;
    if (full_h)
        *full_h = h;
    ComPtr<IWICBitmapSource> source = frame;
    unsigned ow = w, oh = h;
    /* Display downscale runs on the GPU (into_square -> resample). WIC scales only an image whose full size
       exceeds one WIC copy (UINT stride/size). */
    if (max_side && (w > max_side || h > max_side) && std::uint64_t(w) * h * 4 > (std::numeric_limits<UINT>::max)())
    {
        fit_size(w, h, max_side, ow, oh);
        ComPtr<IWICBitmapScaler> scaler;
        hr_check(factory->CreateBitmapScaler(&scaler), "WIC scaler");
        hr_check(scaler->Initialize(frame.Get(), ow, oh, WICBitmapInterpolationModeFant), "WIC scale");
        source = scaler;
    }
    ComPtr<IWICFormatConverter> conv;
    hr_check(factory->CreateFormatConverter(&conv), "WIC converter");
    hr_check(conv->Initialize(source.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0,
                              WICBitmapPaletteTypeCustom),
             "WIC convert");
    /* WIC CopyPixels takes a UINT stride and buffer size: that API width is the only hard bound. */
    const std::uint64_t bytes = std::uint64_t(ow) * oh * 4;
    if (bytes > (std::numeric_limits<UINT>::max)())
        throw Error("Image is larger than WIC can copy in one buffer");
    require_memory(bytes, "Image");
    RgbaImage out;
    out.width = ow;
    out.height = oh;
    out.rgba.resize(std::size_t(bytes));
    hr_check(conv->CopyPixels(nullptr, ow * 4, UINT(out.rgba.size()), out.rgba.data()), "WIC pixels");
    return out;
}
// Pixel size of a WIC image without decoding it.
void wic_size(const std::filesystem::path &path, unsigned &w, unsigned &h)
{
    ComApartment com;
    ComPtr<IWICImagingFactory> factory;
    hr_check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)),
             "WIC factory");
    ComPtr<IWICBitmapDecoder> decoder;
    hr_check(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand,
                                                &decoder),
             "WIC open image");
    ComPtr<IWICBitmapFrameDecode> frame;
    hr_check(decoder->GetFrame(0, &frame), "WIC frame");
    UINT fw = 0, fh = 0;
    hr_check(frame->GetSize(&fw, &fh), "WIC size");
    w = fw;
    h = fh;
}
// File extensions of every WIC decoder installed on this machine (IWICBitmapCodecInfo::GetFileExtensions).
const std::vector<std::string> &wic_extensions()
{
    static const std::vector<std::string> list = [] {
        std::vector<std::string> out;
        try
        {
            ComApartment com;
            ComPtr<IWICImagingFactory> factory;
            if (FAILED(
                    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))))
                return out;
            ComPtr<IEnumUnknown> codecs;
            if (FAILED(factory->CreateComponentEnumerator(WICDecoder, WICComponentEnumerateDefault, &codecs)))
                return out;
            ComPtr<IUnknown> unknown;
            ULONG fetched = 0;
            while (codecs->Next(1, &unknown, &fetched) == S_OK && fetched)
            {
                ComPtr<IWICBitmapCodecInfo> info;
                if (SUCCEEDED(unknown.As(&info)))
                {
                    UINT chars = 0;
                    if (SUCCEEDED(info->GetFileExtensions(0, nullptr, &chars)) && chars)
                    {
                        std::wstring text(chars, L'\0');
                        if (SUCCEEDED(info->GetFileExtensions(chars, text.data(), &chars)))
                        {
                            text.resize(wcsnlen(text.c_str(), text.size()));
                            for (size_t at = 0; at <= text.size();)
                            {
                                const auto comma = text.find(L',', at);
                                const auto item =
                                    text.substr(at, comma == std::wstring::npos ? std::wstring::npos : comma - at);
                                auto ext = lower_ext(std::filesystem::path(L"x" + item));
                                if (ext.size() > 1 && std::find(out.begin(), out.end(), ext) == out.end())
                                    out.push_back(ext);
                                if (comma == std::wstring::npos)
                                    break;
                                at = comma + 1;
                            }
                        }
                    }
                }
                unknown.Reset();
            }
        }
        catch (const std::exception &)
        {
        }
        return out;
    }();
    return list;
}
// Containers decoded by RUT's own texture decoders (DDS through the preview path, VTF through vtf_preview_dds);
// they never go through WIC even when a WIC codec for them is installed.
constexpr const char *kNativeTextureExtensions[] = {".dds", ".vtf"};
bool is_native_texture_ext(const std::string &e)
{
    for (auto x : kNativeTextureExtensions)
        if (e == x)
            return true;
    return false;
}
bool is_wic_ext(const std::string &e)
{
    if (is_native_texture_ext(e))
        return false;
    const auto &list = wic_extensions();
    return std::find(list.begin(), list.end(), e) != list.end();
}

/* ---------- GPU resolve (per worker thread device, like the PNG exporter) ---------- */

constexpr char kShader[] = R"HLSL(
Texture2DArray img:register(t0);SamplerState smp:register(s0);
cbuffer C:register(b0){float4 rect;float4 opts;};
float4 vs(uint id:SV_VertexID):SV_POSITION{float2 uv=float2(id==2?2:0,id==1?2:0);
 return float4(uv*float2(2,-2)+float2(-1,1),0,1);}
float4 ps(float4 pos:SV_POSITION):SV_Target{
 if(pos.x<rect.x||pos.y<rect.y||pos.x>=rect.z||pos.y>=rect.w)return float4(0,0,0,0);
 float4 c;
 if(opts.y>0.5)c=img.Load(int4(int2(pos.xy-rect.xy),0,0));
 else{float2 uv=(pos.xy-rect.xy)/(rect.zw-rect.xy);c=img.SampleLevel(smp,float3(uv,0),0);}
 if(opts.x>2.5){float2 n=opts.w>0.5?c.rg:c.rg*2-1;float b=sqrt(saturate(1-dot(n,n)));c=float4(n*0.5+0.5,b*0.5+0.5,1);}
 else if(opts.x>1.5)c=float4(1,1,1,c.a);
 else if(opts.x>0.5)c=float4(c.rrr,1);
 return c;}
)HLSL";

// 0 colour, 1 single channel (grey), 2 alpha only, 3 two-channel normal (BC5/RG); opts.w: signed
float channel_mode(unsigned f)
{
    switch (f)
    {
    case 41:
    case 54:
    case 56:
    case 58:
    case 61:
    case 63:
    case 80:
    case 81:
        return 1;
    case 65:
        return 2;
    case 83:
    case 84:
        return 3;
    default:
        return 0;
    }
}
bool is_signed(unsigned f)
{
    return f == 13 || f == 31 || f == 37 || f == 51 || f == 58 || f == 63 || f == 81 || f == 84;
}

// Area-average downscale with exact integer box bounds, accumulated per source tile so any image size runs on the GPU.
constexpr char kAreaShader[] = R"HLSL(
Texture2D<float4> img:register(t0);Texture2D<float4> sum:register(t1);
// dim: srcW,srcH,outW,outH; tile: source tile x,y,w,h; org: output tile origin
cbuffer C:register(b0){uint4 dim;uint4 tile;uint4 org;};
float4 vs(uint id:SV_VertexID):SV_POSITION{float2 uv=float2(id==2?2:0,id==1?2:0);
 return float4(uv*float2(2,-2)+float2(-1,1),0,1);}
uint lo(uint i,uint n,uint o){uint q=n/o,r=n%o;return i*q+(i*r)/o;}
uint hi(uint i,uint n,uint o){uint q=n/o,r=n%o;return min(n,max(lo(i,n,o)+1,(i+1)*q+((i+1)*r+o-1)/o));}
float4 ps(float4 pos:SV_POSITION):SV_Target{
 uint x=org.x+(uint)pos.x,y=org.y+(uint)pos.y;
 uint x0=lo(x,dim.x,dim.z),x1=hi(x,dim.x,dim.z),y0=lo(y,dim.y,dim.w),y1=hi(y,dim.y,dim.w);
 uint cx0=max(x0,tile.x),cx1=min(x1,tile.x+tile.z),cy0=max(y0,tile.y),cy1=min(y1,tile.y+tile.w);
 float4 acc=0;
 for(uint yy=cy0;yy<cy1;++yy)for(uint xx=cx0;xx<cx1;++xx)acc+=img.Load(int3(xx-tile.x,yy-tile.y,0));
 return acc/(float(x1-x0)*float(y1-y0));}
float4 resolve(float4 pos:SV_POSITION):SV_Target{return sum.Load(int3(int2(pos.xy),0));}
)HLSL";
// Min/max waveform envelope: pass 1 reduces sample chunks into per-column lo/hi (MIN/MAX blend),
// pass 2 draws the column spans.
constexpr char kWaveShader[] = R"HLSL(
Buffer<float> samples:register(t0);Texture2D<float> lo_tex:register(t1);Texture2D<float> hi_tex:register(t2);
// dim: count,outW,outH; span: chunk first,chunk count,column origin,row origin
cbuffer C:register(b0){uint4 dim;uint4 span;float4 color;};
float4 vs(uint id:SV_VertexID):SV_POSITION{float2 uv=float2(id==2?2:0,id==1?2:0);
 return float4(uv*float2(2,-2)+float2(-1,1),0,1);}
uint first(uint i,uint n,uint o){uint q=n/o,r=n%o;return i*q+(i*r)/o;}
struct Env{float lo:SV_Target0;float hi:SV_Target1;};
Env reduce(float4 pos:SV_POSITION){
 uint x=span.z+(uint)pos.x;uint a=first(x,dim.x,dim.y),b=max(a+1,first(x+1,dim.x,dim.y));
 uint c0=max(a,span.x),c1=min(min(b,dim.x),span.x+span.y);Env e;e.lo=1;e.hi=-1;
 for(uint i=c0;i<c1;++i){float s=samples[i-span.x];e.lo=min(e.lo,s);e.hi=max(e.hi,s);}
 return e;}
float4 draw(float4 pos:SV_POSITION):SV_Target{
 int2 p=int2(pos.xy);float l=lo_tex.Load(int3(p.x,0,0)),h=hi_tex.Load(int3(p.x,0,0));if(l>h)return float4(0,0,0,0);
 int last=int(dim.z)-1,y=int(span.w)+p.y;
 int y0=clamp(int((1-h)*.5*float(last)),0,last),y1=clamp(int((1-l)*.5*float(last)),0,last);
 return (y>=y0&&y<=y1)?color:float4(0,0,0,0);}
)HLSL";
// The graphics device of every GpuResolve. The graphics driver starts about 100 threads for each device, so a device
// per worker is 1 device too many for each of them. It lives as long as a GpuResolve uses it.
struct ResolveDevice
{
    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> immediate;
    std::mutex mu; // the immediate context: 1 thread at a time
    static std::shared_ptr<ResolveDevice> get()
    {
        static std::mutex making;
        static std::weak_ptr<ResolveDevice> shared;
        std::lock_guard lock(making);
        auto d = shared.lock();
        if (d && d->dev->GetDeviceRemovedReason() == S_OK)
            return d;
        d = std::make_shared<ResolveDevice>();
        const D3D_FEATURE_LEVEL want[] = {D3D_FEATURE_LEVEL_11_0};
        hr_check(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, want, 1, D3D11_SDK_VERSION, &d->dev,
                                   nullptr, &d->immediate),
                 "Thumbnail GPU device");
        shared = d;
        return d;
    }
};
class GpuResolve
{
    std::shared_ptr<ResolveDevice> device = ResolveDevice::get();
    ComPtr<ID3D11Device> dev = device->dev;
    ComPtr<ID3D11DeviceContext> ctx; // records this object's work; map_result hands it to the graphics card
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11Buffer> cb, big_cb;
    ComPtr<ID3D11VertexShader> area_vs, wave_vs;
    ComPtr<ID3D11PixelShader> area_ps, resolve_ps, reduce_ps, wave_ps;
    ComPtr<ID3D11BlendState> add_blend, minmax_blend;
    ComPtr<ID3D11SamplerState> smp;
    ComPtr<ID3D11RasterizerState> raster, clip_raster;
    ComPtr<ID3D11DepthStencilState> depth;

  public:
    GpuResolve()
    {
        hr_check(dev->CreateDeferredContext(0, &ctx), "Thumbnail GPU context");
        vs = make_shader<ID3D11VertexShader>(kShader, sizeof(kShader) - 1, "vs", "vs_4_0");
        ps = make_shader<ID3D11PixelShader>(kShader, sizeof(kShader) - 1, "ps", "ps_4_0");
        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth = 32;
        bd.Usage = D3D11_USAGE_DEFAULT;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        hr_check(dev->CreateBuffer(&bd, nullptr, &cb), "cb");
        D3D11_SAMPLER_DESC sd{};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        hr_check(dev->CreateSamplerState(&sd, &smp), "sampler");
        D3D11_RASTERIZER_DESC rs{};
        rs.FillMode = D3D11_FILL_SOLID;
        rs.CullMode = D3D11_CULL_NONE;
        rs.DepthClipEnable = TRUE;
        hr_check(dev->CreateRasterizerState(&rs, &raster), "raster");
        D3D11_DEPTH_STENCIL_DESC ds{};
        hr_check(dev->CreateDepthStencilState(&ds, &depth), "depth");
    }
    template <class T> ComPtr<T> make_shader(const char *src, std::size_t size, const char *entry, const char *profile)
    {
        ComPtr<ID3DBlob> blob, err;
        hr_check(compile_shader_cached(src, size, "rut thumbnails", nullptr, nullptr, entry, profile,
                                       D3DCOMPILE_ENABLE_STRICTNESS, 0, &blob, &err),
                 entry);
        ComPtr<T> out;
        if constexpr (std::is_same_v<T, ID3D11VertexShader>)
            hr_check(dev->CreateVertexShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &out), entry);
        else
            hr_check(dev->CreatePixelShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &out), entry);
        return out;
    }
    void area_resources()
    {
        if (area_ps)
            return;
        area_vs = make_shader<ID3D11VertexShader>(kAreaShader, sizeof(kAreaShader) - 1, "vs", "vs_4_0");
        area_ps = make_shader<ID3D11PixelShader>(kAreaShader, sizeof(kAreaShader) - 1, "ps", "ps_4_0");
        resolve_ps = make_shader<ID3D11PixelShader>(kAreaShader, sizeof(kAreaShader) - 1, "resolve", "ps_4_0");
        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth = 64;
        bd.Usage = D3D11_USAGE_DEFAULT;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        hr_check(dev->CreateBuffer(&bd, nullptr, &big_cb), "area cb");
        D3D11_BLEND_DESC b{};
        b.RenderTarget[0].BlendEnable = TRUE;
        b.RenderTarget[0].SrcBlend = b.RenderTarget[0].DestBlend = b.RenderTarget[0].SrcBlendAlpha =
            b.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
        b.RenderTarget[0].BlendOp = b.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        b.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        hr_check(dev->CreateBlendState(&b, &add_blend), "area blend");
    }
    void wave_resources()
    {
        if (wave_ps)
            return;
        area_resources();
        wave_vs = make_shader<ID3D11VertexShader>(kWaveShader, sizeof(kWaveShader) - 1, "vs", "vs_4_0");
        reduce_ps = make_shader<ID3D11PixelShader>(kWaveShader, sizeof(kWaveShader) - 1, "reduce", "ps_4_0");
        wave_ps = make_shader<ID3D11PixelShader>(kWaveShader, sizeof(kWaveShader) - 1, "draw", "ps_4_0");
        D3D11_BLEND_DESC b{};
        b.IndependentBlendEnable = TRUE;
        for (int i = 0; i < 2; ++i)
        {
            auto &t = b.RenderTarget[i];
            t.BlendEnable = TRUE;
            t.SrcBlend = t.DestBlend = t.SrcBlendAlpha = t.DestBlendAlpha = D3D11_BLEND_ONE;
            t.BlendOp = t.BlendOpAlpha = i ? D3D11_BLEND_OP_MAX : D3D11_BLEND_OP_MIN;
            t.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        }
        hr_check(dev->CreateBlendState(&b, &minmax_blend), "wave blend");
    }
    // Largest square tile whose texture of bpp bytes per texel fits D3D11's guaranteed resource size
    // and dimension limits.
    static unsigned chunk_side(unsigned bpp)
    {
        return std::min<unsigned>(
            D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION,
            unsigned(std::sqrt(double(D3D11_REQ_RESOURCE_SIZE_IN_MEGABYTES_EXPRESSION_A_TERM) * 1048576.0 / bpp)));
    }
    static std::uint64_t box_lo(std::uint64_t i, std::uint64_t n, std::uint64_t o) { return i * n / o; }
    static std::uint64_t box_hi(std::uint64_t i, std::uint64_t n, std::uint64_t o)
    {
        return std::min(n, std::max(box_lo(i, n, o) + 1, ((i + 1) * n + o - 1) / o));
    }
    ComPtr<ID3D11Texture2D> target(unsigned w, unsigned h, DXGI_FORMAT f, ComPtr<ID3D11RenderTargetView> &rtv,
                                   ComPtr<ID3D11ShaderResourceView> *srv)
    {
        D3D11_TEXTURE2D_DESC td{};
        td.Width = w;
        td.Height = h;
        td.MipLevels = td.ArraySize = 1;
        td.Format = f;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_RENDER_TARGET | (srv ? D3D11_BIND_SHADER_RESOURCE : 0);
        ComPtr<ID3D11Texture2D> t;
        hr_check(dev->CreateTexture2D(&td, nullptr, &t), "GPU image target");
        hr_check(dev->CreateRenderTargetView(t.Get(), nullptr, &rtv), "GPU image rtv");
        if (srv)
            hr_check(dev->CreateShaderResourceView(t.Get(), nullptr, &*srv), "GPU image srv");
        return t;
    }
    void pass(ID3D11RenderTargetView *const *rtvs, unsigned n, unsigned w, unsigned h, ID3D11BlendState *blend,
              ID3D11VertexShader *v, ID3D11PixelShader *p, ID3D11ShaderResourceView *const *srvs, unsigned nsrv,
              const void *cbdata)
    {
        ctx->UpdateSubresource(big_cb.Get(), 0, nullptr, cbdata, 0, 0);
        ctx->OMSetRenderTargets(n, rtvs, nullptr);
        ctx->OMSetBlendState(blend, nullptr, UINT_MAX);
        ctx->OMSetDepthStencilState(depth.Get(), 0);
        ctx->RSSetState(raster.Get());
        D3D11_VIEWPORT vp{0, 0, float(w), float(h), 0, 1};
        ctx->RSSetViewports(1, &vp);
        ctx->IASetInputLayout(nullptr);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(v, nullptr, 0);
        ctx->PSSetShader(p, nullptr, 0);
        auto *c = big_cb.Get();
        ctx->PSSetConstantBuffers(0, 1, &c);
        ctx->PSSetShaderResources(0, nsrv, srvs);
        ctx->Draw(3, 0);
        ID3D11ShaderResourceView *none[3] = {};
        ctx->PSSetShaderResources(0, nsrv, none);
        ctx->OMSetRenderTargets(0, nullptr, nullptr);
    }
    void submit()
    {
        ComPtr<ID3D11CommandList> work;
        hr_check(ctx->FinishCommandList(FALSE, &work), "Thumbnail GPU commands");
        std::lock_guard lock(device->mu);
        device->immediate->ExecuteCommandList(work.Get(), FALSE);
        device->immediate->Flush();
    }
    // Waits for submitted work without keeping the other threads from handing in theirs.
    void map_result(ID3D11Texture2D *staging, D3D11_MAPPED_SUBRESOURCE &m, const char *what)
    {
        for (;; Sleep(0))
        {
            std::lock_guard lock(device->mu);
            const HRESULT hr = device->immediate->Map(staging, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
            if (hr == DXGI_ERROR_WAS_STILL_DRAWING)
                continue;
            hr_check(hr, what);
            return;
        }
    }
    void unmap_result(ID3D11Texture2D *staging)
    {
        std::lock_guard lock(device->mu);
        device->immediate->Unmap(staging, 0);
    }
    // Reads a w x h RGBA8 render target into out at (x,y).
    void readback(ID3D11Texture2D *t, unsigned w, unsigned h, RgbaImage &out, unsigned x, unsigned y)
    {
        D3D11_TEXTURE2D_DESC td{};
        t->GetDesc(&td);
        td.Usage = D3D11_USAGE_STAGING;
        td.BindFlags = 0;
        td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> staging;
        hr_check(dev->CreateTexture2D(&td, nullptr, &staging), "GPU image staging");
        ctx->CopyResource(staging.Get(), t);
        submit();
        D3D11_MAPPED_SUBRESOURCE m{};
        map_result(staging.Get(), m, "GPU image readback");
        for (unsigned r = 0; r < h; ++r)
            std::memcpy(&out.rgba[(std::size_t(y + r) * out.width + x) * 4],
                        static_cast<const std::uint8_t *>(m.pData) + std::size_t(r) * m.RowPitch, std::size_t(w) * 4);
        unmap_result(staging.Get());
    }
    // GPU area-average of src into a fw x fh rect at (ox,oy) of a transparent cw x ch canvas.
    // Any size: output and source are walked in tiles.
    RgbaImage area(const RgbaImage &src, unsigned fw, unsigned fh, unsigned cw, unsigned ch, unsigned ox, unsigned oy)
    {
        if (!src.width || !src.height || src.rgba.size() < std::size_t(src.width) * src.height * 4)
            throw Error("Malformed image for GPU resample");
        if (std::uint64_t(ox) + fw > cw || std::uint64_t(oy) + fh > ch)
            throw Error("GPU resample rect outside canvas");
        RgbaImage out;
        out.width = cw;
        out.height = ch;
        out.rgba.assign(std::size_t(cw) * ch * 4, 0);
        if (!fw || !fh)
            return out;
        if (fw > 0xFFFFu || fh > 0xFFFFu)
            throw Error("GPU resample output exceeds the shader's 32-bit box indexing");
        area_resources();
        const unsigned acc_side = chunk_side(16), src_side = chunk_side(4);
        const float zero[4] = {0, 0, 0, 0};
        for (unsigned ty = 0; ty < fh; ty += acc_side)
            for (unsigned tx = 0; tx < fw; tx += acc_side)
            {
                const unsigned tw = std::min(acc_side, fw - tx), th = std::min(acc_side, fh - ty);
                ComPtr<ID3D11RenderTargetView> acc_rtv, out_rtv;
                ComPtr<ID3D11ShaderResourceView> acc_srv;
                auto acc = target(tw, th, DXGI_FORMAT_R32G32B32A32_FLOAT, acc_rtv, &acc_srv);
                ctx->ClearRenderTargetView(acc_rtv.Get(), zero);
                const std::uint64_t sx0 = box_lo(tx, src.width, fw), sx1 = box_hi(tx + tw - 1, src.width, fw),
                                    sy0 = box_lo(ty, src.height, fh), sy1 = box_hi(ty + th - 1, src.height, fh);
                for (std::uint64_t sy = sy0; sy < sy1; sy += src_side)
                    for (std::uint64_t sx = sx0; sx < sx1; sx += src_side)
                    {
                        const unsigned sw = unsigned(std::min<std::uint64_t>(src_side, sx1 - sx)),
                                       sh = unsigned(std::min<std::uint64_t>(src_side, sy1 - sy));
                        D3D11_TEXTURE2D_DESC sd{};
                        sd.Width = sw;
                        sd.Height = sh;
                        sd.MipLevels = sd.ArraySize = 1;
                        sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
                        sd.SampleDesc.Count = 1;
                        sd.Usage = D3D11_USAGE_IMMUTABLE;
                        sd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                        D3D11_SUBRESOURCE_DATA init{&src.rgba[(sy * src.width + sx) * 4], src.width * 4, 0};
                        ComPtr<ID3D11Texture2D> stex;
                        ComPtr<ID3D11ShaderResourceView> ssrv;
                        hr_check(dev->CreateTexture2D(&sd, &init, &stex), "GPU resample source");
                        hr_check(dev->CreateShaderResourceView(stex.Get(), nullptr, &ssrv), "GPU resample source srv");
                        const std::uint32_t c[16] = {src.width, src.height, fw, fh, unsigned(sx), unsigned(sy), sw, sh,
                                                     tx,        ty,         0,  0};
                        auto *r = acc_rtv.Get();
                        auto *v = ssrv.Get();
                        pass(&r, 1, tw, th, add_blend.Get(), area_vs.Get(), area_ps.Get(), &v, 1, c);
                    }
                auto tile = target(tw, th, DXGI_FORMAT_R8G8B8A8_UNORM, out_rtv, nullptr);
                const std::uint32_t c[16] = {};
                ID3D11ShaderResourceView *sv[2] = {nullptr, acc_srv.Get()};
                auto *r = out_rtv.Get();
                pass(&r, 1, tw, th, nullptr, area_vs.Get(), resolve_ps.Get(), sv, 2, c);
                readback(tile.Get(), tw, th, out, ox + tx, oy + ty);
            }
        return out;
    }
    // GPU min/max envelope of samples as a w x h image (transparent background, color spans).
    RgbaImage waveform(std::span<const float> s, unsigned w, unsigned h, ImU32 color)
    {
        RgbaImage out;
        out.width = w;
        out.height = h;
        out.rgba.assign(std::size_t(w) * h * 4, 0);
        if (!w || !h || s.empty())
            return out;
        if (s.size() > (std::numeric_limits<std::uint32_t>::max)())
            throw Error("Waveform exceeds 32-bit sample indexing");
        if (w > 0xFFFFu)
            throw Error("Waveform width exceeds the shader's 32-bit column indexing");
        wave_resources();
        const unsigned col_side = std::min<unsigned>(
                           D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION,
                           unsigned(std::uint64_t(D3D11_REQ_RESOURCE_SIZE_IN_MEGABYTES_EXPRESSION_A_TERM) * 1048576 /
                                    4)),
                       row_side = chunk_side(4);
        const std::uint64_t chunk =
            std::uint64_t(D3D11_REQ_RESOURCE_SIZE_IN_MEGABYTES_EXPRESSION_A_TERM) * 1048576 / sizeof(float);
        const std::uint32_t n = std::uint32_t(s.size());
        float rgba[4] = {float(color & 255) / 255.f, float((color >> 8) & 255) / 255.f,
                         float((color >> 16) & 255) / 255.f, float((color >> 24) & 255) / 255.f};
        for (unsigned tx = 0; tx < w; tx += col_side)
        {
            const unsigned tw = std::min(col_side, w - tx);
            ComPtr<ID3D11RenderTargetView> lo_rtv, hi_rtv;
            ComPtr<ID3D11ShaderResourceView> lo_srv, hi_srv;
            auto lo = target(tw, 1, DXGI_FORMAT_R32_FLOAT, lo_rtv, &lo_srv);
            auto hi = target(tw, 1, DXGI_FORMAT_R32_FLOAT, hi_rtv, &hi_srv);
            const float one[4] = {1, 1, 1, 1}, neg[4] = {-1, -1, -1, -1};
            ctx->ClearRenderTargetView(lo_rtv.Get(), one);
            ctx->ClearRenderTargetView(hi_rtv.Get(), neg);
            const std::uint64_t a = box_lo(tx, n, w),
                                b = std::min<std::uint64_t>(
                                    n, std::max(box_lo(tx + tw - 1, n, w) + 1, box_lo(tx + tw, n, w)));
            for (std::uint64_t c0 = a; c0 < b; c0 += chunk)
            {
                const unsigned cn = unsigned(std::min(chunk, b - c0));
                D3D11_BUFFER_DESC bd{};
                bd.ByteWidth = cn * sizeof(float);
                bd.Usage = D3D11_USAGE_IMMUTABLE;
                bd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                D3D11_SUBRESOURCE_DATA init{s.data() + c0, 0, 0};
                ComPtr<ID3D11Buffer> buf;
                ComPtr<ID3D11ShaderResourceView> bsrv;
                hr_check(dev->CreateBuffer(&bd, &init, &buf), "waveform samples");
                D3D11_SHADER_RESOURCE_VIEW_DESC vd{};
                vd.Format = DXGI_FORMAT_R32_FLOAT;
                vd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
                vd.Buffer.FirstElement = 0;
                vd.Buffer.NumElements = cn;
                hr_check(dev->CreateShaderResourceView(buf.Get(), &vd, &bsrv), "waveform samples srv");
                std::uint32_t c[16] = {n, w, h, 0, unsigned(c0), cn, tx, 0};
                ID3D11RenderTargetView *r[2] = {lo_rtv.Get(), hi_rtv.Get()};
                auto *v = bsrv.Get();
                pass(r, 2, tw, 1, minmax_blend.Get(), wave_vs.Get(), reduce_ps.Get(), &v, 1, c);
            }
            for (unsigned ty = 0; ty < h; ty += row_side)
            {
                const unsigned th = std::min(row_side, h - ty);
                ComPtr<ID3D11RenderTargetView> rtv;
                auto tile = target(tw, th, DXGI_FORMAT_R8G8B8A8_UNORM, rtv, nullptr);
                std::uint32_t c[16] = {n, w, h, 0, 0, 0, tx, ty};
                std::memcpy(&c[8], rgba, sizeof rgba);
                ID3D11ShaderResourceView *sv[3] = {nullptr, lo_srv.Get(), hi_srv.Get()};
                auto *r = rtv.Get();
                pass(&r, 1, tw, th, nullptr, wave_vs.Get(), wave_ps.Get(), sv, 3, c);
                readback(tile.Get(), tw, th, out, tx, ty);
            }
        }
        return out;
    }
    // Texture formats that are decoded into an sRGB target, so the stored bytes come back as they are.
    static bool srgb_format(unsigned f)
    {
        return f == 29 || f == 72 || f == 75 || f == 78 || f == 91 || f == 93 || f == 99;
    }
    // plane: single-mip 2D DX10 DDS. out_w/out_h: target size; fit: sample into a centred rect, else 1:1 load.
    RgbaImage run(std::span<const std::uint8_t> plane, unsigned out_w, unsigned out_h, bool fit)
    {
        auto tex = upload_dds(dev.Get(), plane, true);
        const unsigned f = unsigned(tex.format);
        const bool srgb = srgb_format(f);
        D3D11_TEXTURE2D_DESC td{};
        td.Width = out_w;
        td.Height = out_h;
        td.MipLevels = td.ArraySize = 1;
        td.Format = srgb ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_RENDER_TARGET;
        ComPtr<ID3D11Texture2D> target, staging;
        ComPtr<ID3D11RenderTargetView> rtv;
        hr_check(dev->CreateTexture2D(&td, nullptr, &target), "thumb target");
        hr_check(dev->CreateRenderTargetView(target.Get(), nullptr, &rtv), "thumb rtv");
        float rect[8] = {
            0, 0, float(out_w), float(out_h), channel_mode(f), fit ? 0.f : 1.f, 0, is_signed(f) ? 1.f : 0.f};
        if (fit)
        {
            unsigned fw = 0, fh = 0;
            fit_size(tex.width, tex.height, out_w, fw, fh);
            rect[0] = float((out_w - fw) / 2);
            rect[1] = float((out_h - fh) / 2);
            rect[2] = rect[0] + float(fw);
            rect[3] = rect[1] + float(fh);
        }
        ctx->UpdateSubresource(cb.Get(), 0, nullptr, rect, 0, 0);
        const float clear[4] = {0, 0, 0, 0};
        ctx->ClearRenderTargetView(rtv.Get(), clear);
        auto *r = rtv.Get();
        ctx->OMSetRenderTargets(1, &r, nullptr);
        ctx->OMSetBlendState(nullptr, nullptr, UINT_MAX);
        ctx->OMSetDepthStencilState(depth.Get(), 0);
        ctx->RSSetState(raster.Get());
        D3D11_VIEWPORT vp{0, 0, float(out_w), float(out_h), 0, 1};
        ctx->RSSetViewports(1, &vp);
        ctx->IASetInputLayout(nullptr);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(vs.Get(), nullptr, 0);
        ctx->PSSetShader(ps.Get(), nullptr, 0);
        auto *c = cb.Get();
        ctx->PSSetConstantBuffers(0, 1, &c);
        auto *s = smp.Get();
        ctx->PSSetSamplers(0, 1, &s);
        auto *srv = tex.GetSRV();
        ctx->PSSetShaderResources(0, 1, &srv);
        ctx->Draw(3, 0);
        ID3D11ShaderResourceView *none = nullptr;
        ctx->PSSetShaderResources(0, 1, &none);
        ctx->OMSetRenderTargets(0, nullptr, nullptr);
        td.Usage = D3D11_USAGE_STAGING;
        td.BindFlags = 0;
        td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        hr_check(dev->CreateTexture2D(&td, nullptr, &staging), "thumb staging");
        ctx->CopyResource(staging.Get(), target.Get());
        submit();
        D3D11_MAPPED_SUBRESOURCE m{};
        map_result(staging.Get(), m, "thumb readback");
        RgbaImage out;
        out.width = out_w;
        out.height = out_h;
        out.rgba.resize(std::size_t(out_w) * out_h * 4);
        for (unsigned y = 0; y < out_h; ++y)
            std::memcpy(&out.rgba[std::size_t(y) * out_w * 4],
                        static_cast<const std::uint8_t *>(m.pData) + std::size_t(y) * m.RowPitch,
                        std::size_t(out_w) * 4);
        unmap_result(staging.Get());
        return out;
    }
    // One plane of run_all: decoded w x h like run(dds, w, h, false); its first keep_w x keep_h texels are returned.
    struct BatchPlane
    {
        std::span<const std::uint8_t> dds;
        unsigned w = 0, h = 0, keep_w = 0, keep_h = 0;
    };
    /* Decodes every plane as run(plane, w, h, false) does: the same upload, the same shader, a target of the same
       format. The planes are drawn side by side into 1 target per format and read back together, so the GPU is waited
       for once per round instead of once per plane. A round is the planes, in order, that fit 1 target of each format
       (chunk_side, or target_side when that is smaller and not 0); a plane larger than that has a target of its own
       size. out[i] has no image when plane i was not drawn, and says why when its upload failed. */
    void run_all(std::span<const BatchPlane> planes, std::vector<DecodedPlane> &out, unsigned target_side)
    {
        out.assign(planes.size(), DecodedPlane{});
        if (!clip_raster)
        {
            D3D11_RASTERIZER_DESC rs{};
            rs.FillMode = D3D11_FILL_SOLID;
            rs.CullMode = D3D11_CULL_NONE;
            rs.DepthClipEnable = TRUE;
            rs.ScissorEnable = TRUE; // a plane is drawn inside its own rect only
            hr_check(dev->CreateRasterizerState(&rs, &clip_raster), "raster");
        }
        // Shelves in plane order: left to right, the next shelf below when a row is full.
        struct Shelves
        {
            unsigned x = 0, y = 0, row = 0, w = 0, h = 0; // cursor, height of its shelf, extent in use
            bool whole = false;                           // 1 plane larger than a shared target has it to itself
            bool place(unsigned pw, unsigned ph, unsigned side, unsigned &px, unsigned &py)
            {
                if (whole)
                    return false;
                if (pw > side || ph > side)
                {
                    if (w || h)
                        return false;
                    whole = true;
                    px = py = 0;
                    w = pw;
                    h = ph;
                    return true;
                }
                unsigned nx = x, ny = y, nrow = row;
                if (nx + pw > side)
                {
                    ny += nrow;
                    nx = 0;
                    nrow = 0;
                }
                if (ny + ph > side)
                    return false;
                px = nx;
                py = ny;
                x = nx + pw;
                y = ny;
                row = std::max(nrow, ph);
                w = std::max(w, x);
                h = std::max(h, y + row);
                return true;
            }
        };
        struct Item
        {
            std::size_t plane;
            GpuTexture tex;
            unsigned kind, x, y; // kind: 0 linear target, 1 sRGB target
        };
        const unsigned side = target_side ? std::min(target_side, chunk_side(4)) : chunk_side(4);
        const DXGI_FORMAT formats[2] = {DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB};
        const float clear[4] = {0, 0, 0, 0};
        for (std::size_t first = 0; first < planes.size();)
        {
            Shelves pages[2];
            std::vector<Item> drawn;
            std::size_t next = first;
            for (; next < planes.size(); ++next)
            {
                const auto &p = planes[next];
                std::uint32_t format = 0;
                if (p.dds.size() >= 132)
                    std::memcpy(&format, p.dds.data() + 128, 4);
                const unsigned kind = srgb_format(format) ? 1 : 0;
                Shelves tried = pages[kind];
                unsigned x = 0, y = 0;
                if (!tried.place(p.w, p.h, side, x, y))
                    break; // the next round starts with this plane
                try
                {
                    drawn.push_back({next, upload_dds(dev.Get(), p.dds, true), kind, x, y});
                    pages[kind] = tried;
                }
                catch (const std::exception &e)
                {
                    out[next].problem = e.what();
                }
            }
            if (next == first)
                throw Error("Texture batch cannot place a plane");
            ComPtr<ID3D11Texture2D> targets[2], staging[2];
            ComPtr<ID3D11RenderTargetView> rtvs[2];
            for (unsigned k = 0; k < 2; ++k)
                if (pages[k].w && pages[k].h)
                {
                    targets[k] = target(pages[k].w, pages[k].h, formats[k], rtvs[k], nullptr);
                    ctx->ClearRenderTargetView(rtvs[k].Get(), clear);
                }
            ctx->OMSetBlendState(nullptr, nullptr, UINT_MAX);
            ctx->OMSetDepthStencilState(depth.Get(), 0);
            ctx->RSSetState(clip_raster.Get());
            ctx->IASetInputLayout(nullptr);
            ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            ctx->VSSetShader(vs.Get(), nullptr, 0);
            ctx->PSSetShader(ps.Get(), nullptr, 0);
            auto *c = cb.Get();
            ctx->PSSetConstantBuffers(0, 1, &c);
            auto *s = smp.Get();
            ctx->PSSetSamplers(0, 1, &s);
            for (unsigned k = 0; k < 2; ++k)
            {
                if (!targets[k])
                    continue;
                auto *r = rtvs[k].Get();
                ctx->OMSetRenderTargets(1, &r, nullptr);
                for (const auto &item : drawn)
                {
                    const auto &p = planes[item.plane];
                    if (item.kind != k || !p.w || !p.h)
                        continue;
                    // run()'s constants and viewport, moved to the plane's place in the target: the shader loads
                    // texel (pos - rect.xy), which is the same texel for the same pixel of the plane.
                    const unsigned f = unsigned(item.tex.format);
                    const float rect[8] = {float(item.x),
                                           float(item.y),
                                           float(item.x + p.w),
                                           float(item.y + p.h),
                                           channel_mode(f),
                                           1.f,
                                           0,
                                           is_signed(f) ? 1.f : 0.f};
                    ctx->UpdateSubresource(cb.Get(), 0, nullptr, rect, 0, 0);
                    const D3D11_VIEWPORT vp{float(item.x), float(item.y), float(p.w), float(p.h), 0, 1};
                    ctx->RSSetViewports(1, &vp);
                    const D3D11_RECT cut{LONG(item.x), LONG(item.y), LONG(item.x + p.w), LONG(item.y + p.h)};
                    ctx->RSSetScissorRects(1, &cut);
                    auto *srv = item.tex.GetSRV();
                    ctx->PSSetShaderResources(0, 1, &srv);
                    ctx->Draw(3, 0);
                }
            }
            ID3D11ShaderResourceView *none = nullptr;
            ctx->PSSetShaderResources(0, 1, &none);
            ctx->OMSetRenderTargets(0, nullptr, nullptr);
            // Both copies are queued before the first Map, so the GPU is waited for once.
            for (unsigned k = 0; k < 2; ++k)
                if (targets[k])
                {
                    D3D11_TEXTURE2D_DESC td{};
                    targets[k]->GetDesc(&td);
                    td.Usage = D3D11_USAGE_STAGING;
                    td.BindFlags = 0;
                    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                    hr_check(dev->CreateTexture2D(&td, nullptr, &staging[k]), "GPU image staging");
                    ctx->CopyResource(staging[k].Get(), targets[k].Get());
                }
            submit();
            for (unsigned k = 0; k < 2; ++k)
            {
                if (!staging[k])
                    continue;
                D3D11_MAPPED_SUBRESOURCE m{};
                map_result(staging[k].Get(), m, "GPU image readback");
                for (const auto &item : drawn)
                {
                    const auto &p = planes[item.plane];
                    if (item.kind != k || !p.w || !p.h)
                        continue;
                    const unsigned kw = std::min(p.keep_w, p.w), kh = std::min(p.keep_h, p.h);
                    if (!kw || !kh)
                        continue;
                    auto &image = out[item.plane].image;
                    image.width = kw;
                    image.height = kh;
                    image.rgba.resize(std::size_t(kw) * kh * 4);
                    for (unsigned row = 0; row < kh; ++row)
                        std::memcpy(image.rgba.data() + std::size_t(row) * kw * 4,
                                    static_cast<const std::uint8_t *>(m.pData) +
                                        std::size_t(item.y + row) * m.RowPitch + std::size_t(item.x) * 4,
                                    std::size_t(kw) * 4);
                }
                unmap_result(staging[k].Get());
            }
            first = next;
        }
    }
};
// Resolvers between 2 jobs. The thumbnail queue clears them before the process ends: D3D objects must not die in static
// teardown (loader lock).
struct IdleResolvers
{
    std::mutex mutex;
    std::vector<std::unique_ptr<GpuResolve>> items;
    std::unique_ptr<GpuResolve> take()
    {
        {
            std::lock_guard lock(mutex);
            if (!items.empty())
            {
                auto out = std::move(items.back());
                items.pop_back();
                return out;
            }
        }
        return std::make_unique<GpuResolve>();
    }
    void give(std::unique_ptr<GpuResolve> item)
    {
        std::lock_guard lock(mutex);
        items.push_back(std::move(item));
    }
    void clear()
    {
        std::vector<std::unique_ptr<GpuResolve>> old;
        {
            std::lock_guard lock(mutex);
            old.swap(items);
        }
    }
};
IdleResolvers &idle_resolvers()
{
    static auto *items = new IdleResolvers;
    return *items;
}
// The resolver of the running thumbnail job or decode session, taken when it first needs one. Threads outside of both
// get a temporary resolver per call.
thread_local std::unique_ptr<GpuResolve> *t_resolver = nullptr;
struct ResolverLease
{
    std::unique_ptr<GpuResolve> owned;
    std::unique_ptr<GpuResolve> *const before = t_resolver;
    ResolverLease() { t_resolver = &owned; }
    ~ResolverLease()
    {
        t_resolver = before;
        if (owned)
            idle_resolvers().give(std::move(owned));
    }
    ResolverLease(const ResolverLease &) = delete;
    ResolverLease &operator=(const ResolverLease &) = delete;
};
GpuResolve &resolver(std::unique_ptr<GpuResolve> &temp)
{
    if (t_resolver)
    {
        if (!*t_resolver)
            *t_resolver = idle_resolvers().take();
        return **t_resolver;
    }
    temp = std::make_unique<GpuResolve>();
    return *temp;
}

RgbaImage resample(const RgbaImage &src, unsigned w, unsigned h)
{
    std::unique_ptr<GpuResolve> tmp;
    return resolver(tmp).area(src, w, h, w, h, 0, 0);
}
RgbaImage into_square(const RgbaImage &img, unsigned side)
{
    unsigned fw = 0, fh = 0;
    fit_size(img.width, img.height, side, fw, fh);
    std::unique_ptr<GpuResolve> tmp;
    return resolver(tmp).area(img, fw, fh, side, side, (side - fw) / 2, (side - fh) / 2);
}
/* ---------- source access ---------- */

struct Loaded
{
    std::shared_ptr<const std::vector<std::uint8_t>> bytes;
    enum Kind
    {
        Dds,
        Vtf,
        Wic,
        Rgba,
        Render
    } kind = Dds;
};
Loaded load(const ThumbSource &s)
{
    Loaded l;
    if (s.dds)
    {
        l.bytes = s.dds;
        l.kind = Loaded::Dds;
        return l;
    }
    if (s.rgba)
    {
        l.kind = Loaded::Rgba;
        return l;
    }
    if (s.render)
    {
        l.kind = Loaded::Render;
        return l;
    }
    if (s.file.empty())
        throw Error("Empty thumbnail source");
    const auto e = lower_ext(s.file);
    if (is_wic_ext(e))
    {
        l.kind = Loaded::Wic;
        return l;
    }
    std::error_code ec;
    const auto size = std::filesystem::file_size(s.file, ec);
    if (ec)
        throw Error("Cannot read " + path_text(s.file));
    require_memory(size, "Texture");
    l.bytes = std::make_shared<const std::vector<std::uint8_t>>(read_file(s.file));
    if (e == ".dds")
        l.kind = Loaded::Dds;
    else if (e == ".vtf")
        l.kind = Loaded::Vtf;
    else
        throw Error("Unsupported image type " + e);
    return l;
}
// One 2D single-mip DX10 plane of a DDS (works for legacy headers, arrays, cubes and volumes).
std::vector<std::uint8_t> dds_plane(std::span<const std::uint8_t> dds, const TextureExportMetadata &meta, unsigned mip,
                                    unsigned layer)
{
    TextureExportOptions o;
    o.format = TextureExportFormat::dds;
    o.include_metadata = false;
    o.all_mips = false;
    o.mip = std::min(mip, meta.mips - 1);
    o.layer = std::min(layer, meta.layers ? meta.layers - 1 : 0u);
    if (meta.cube)
        o.face = 0;
    if (meta.volume)
        o.slice = 0;
    auto r = export_texture_dds_options(dds, "plane.dds", o);
    for (auto &f : r.files)
        if (f.path.size() >= 4 && f.path.compare(f.path.size() - 4, 4, ".dds") == 0)
            return std::move(f.bytes);
    throw Error("Texture plane selection is empty");
}
unsigned mip_count(unsigned w, unsigned h)
{
    unsigned n = 1;
    for (unsigned m = std::max(w, h); m > 1; m >>= 1)
        ++n;
    return n;
}

/* ---------- budgets ---------- */

std::uint64_t detect_ram()
{
    MEMORYSTATUSEX m{};
    m.dwLength = sizeof m;
    return GlobalMemoryStatusEx(&m) ? m.ullTotalPhys : 0;
}
std::uint64_t detect_vram(ID3D11Device *d)
{
    if (!d)
        return 0;
    ComPtr<IDXGIDevice> x;
    if (FAILED(d->QueryInterface(IID_PPV_ARGS(&x))))
        return 0;
    ComPtr<IDXGIAdapter> a;
    if (FAILED(x->GetAdapter(&a)))
        return 0;
    DXGI_ADAPTER_DESC desc{};
    if (FAILED(a->GetDesc(&desc)))
        return 0;
    return desc.DedicatedVideoMemory ? desc.DedicatedVideoMemory : desc.SharedSystemMemory / 4;
}

/* ---------- cache state ---------- */

enum class St : std::uint8_t
{
    Queued,
    Decoding,
    Cpu,
    Resident,
    Failed
};
struct Entry
{
    ThumbSource source;
    St st = St::Queued;
    std::uint8_t cls = 0;
    std::uint64_t last = 0;
    RgbaImage img;
    int page = -1, slot = -1;
    unsigned src_w = 0, src_h = 0;
};
struct Page
{
    ComPtr<ID3D11Texture2D> tex;
    ComPtr<ID3D11ShaderResourceView> srv[kPageSlices];
    ThumbKey owner[kPageSlices] = {};
};
struct Pool
{
    std::vector<Page> pages;
    std::vector<int> free_slots;
    unsigned capacity = 0;
}; // free_slots: page*kPageSlices+slot

struct Cache
{
    std::mutex mu;
    std::unordered_map<ThumbKey, Entry> map;
    std::deque<std::function<void()>> hi, lo;
    std::atomic<unsigned> running{0}; // jobs taken off hi/lo and still executing
    bool stopping = false, parked = false; /* parked: ReBuild hibernation, queues kept */
    bool release_resolvers = false;
    std::unique_ptr<rsr::map::PoolQueue> make_turns()
    {
        return std::make_unique<rsr::map::PoolQueue>([this] { return take(); }, true, rsr::map::map_available_cpus());
    }
    std::unique_ptr<rsr::map::PoolQueue> turns = make_turns();
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    Pool pools[2];
    ThumbBudget budget;
    std::uint64_t gpu_override = 0, cpu_override = 0;
    unsigned uploads_override = 0;
    std::uint64_t cpu_used = 0;
    std::atomic<std::uint64_t> frame{1};
    std::uint64_t upload_frame = 0;
    unsigned uploads_this_frame = 0, uploads_last_frame = 0;
    std::chrono::steady_clock::time_point upload_start{};
    Cache() { recompute(); }
    ~Cache() { stop(); }
    void recompute()
    {
        budget.ram_total = detect_ram();
        budget.vram_total = detect_vram(device.Get());
        const std::uint64_t mib = 1024ull * 1024;
        budget.gpu_bytes =
            gpu_override ? gpu_override
                         : std::max<std::uint64_t>(
                               budget.vram_total ? budget.vram_total / 64 : 64 * mib,
                               32 * mib) /* scales with the device; floor holds the minimum pages the pools need */;
        budget.cpu_bytes =
            cpu_override ? cpu_override
                         : std::max<std::uint64_t>(budget.ram_total ? budget.ram_total / 256 : 64 * mib, 32 * mib);
        budget.workers = std::max(rsr::map::map_available_cpus(), 1u);
        budget.uploads_per_frame = uploads_override ? uploads_override : 8;
        budget.upload_ms = 1.0f;
        for (int c = 0; c < 2; ++c)
        {
            const std::uint64_t per = std::uint64_t(kSide[c]) * kSide[c] * 4;
            const std::uint64_t share = c == 0 ? budget.gpu_bytes * 3 / 4 : budget.gpu_bytes / 4;
            pools[c].capacity = std::max(kPageSlices, unsigned(share / per / kPageSlices) * kPageSlices);
        }
    }
    // Jobs run on the shared pool, 1 per turn, below normal priority so that the window keeps its core.
    std::function<void()> take()
    {
        std::lock_guard lock(mu);
        if (stopping)
            return {};
        if (std::exchange(release_resolvers, false))
        {
            ask();
            return [] { idle_resolvers().clear(); }; // never run driver cleanup under mu
        }
        if (parked || (hi.empty() && lo.empty()))
            return {};
        std::function<void()> job;
        if (!hi.empty())
        {
            job = std::move(hi.front());
            hi.pop_front();
        }
        else
        {
            job = std::move(lo.back());
            lo.pop_back();
        }
        ++running;
        ask();
        return [this, job = std::move(job)]() mutable {
            {
                const ResolverLease lease;
                try
                {
                    job();
                }
                catch (...)
                {
                }
                job = {};
            }
            --running;
            std::lock_guard lock(mu);
            if (parked && !stopping)
            {
                release_resolvers = true; // the lease gave one back after the window had gone to sleep
                ask();
            }
        };
    }
    void ask(bool prompt = false)
    { /* mu held */
        if (!stopping)
            turns->ready((parked ? 0 : hi.size() + lo.size()) + release_resolvers, prompt);
    }
    void stop()
    {
        {
            std::lock_guard lock(mu);
            stopping = true;
            joining = true;
            hi.clear();
            lo.clear();
        }
        turns->close();
        idle_resolvers().clear();
        joining = false;
        std::lock_guard lock(mu);
        turns = make_turns();
        stopping = false;
    }
    void release_gpu()
    { /* mu held */
        for (auto &p : pools)
        {
            p.pages.clear();
            p.free_slots.clear();
        }
        for (auto it = map.begin(); it != map.end();)
            if (it->second.st == St::Resident)
                it = map.erase(it);
            else
                ++it;
    }
    bool alloc_slot(int cls, int &page, int &slot)
    { /* mu held, device present */
        Pool &pool = pools[cls];
        if (pool.free_slots.empty() && pool.pages.size() * kPageSlices < pool.capacity)
        {
            Page pg;
            D3D11_TEXTURE2D_DESC td{};
            td.Width = td.Height = kSide[cls];
            td.MipLevels = 1;
            td.ArraySize = kPageSlices;
            td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_DEFAULT;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            if (FAILED(device->CreateTexture2D(&td, nullptr, &pg.tex)))
                return false;
            for (unsigned s = 0; s < kPageSlices; ++s)
            {
                D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
                sd.Format = td.Format;
                sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
                sd.Texture2DArray = {0, 1, s, 1};
                if (FAILED(device->CreateShaderResourceView(pg.tex.Get(), &sd, &pg.srv[s])))
                    return false;
            }
            const int base = int(pool.pages.size()) * int(kPageSlices);
            pool.pages.push_back(std::move(pg));
            for (int s = int(kPageSlices) - 1; s >= 0; --s)
                pool.free_slots.push_back(base + s);
        }
        if (pool.free_slots.empty())
        { /* evict the least recently shown resident of this class, never one shown this frame */
            const std::uint64_t now = frame.load();
            ThumbKey victim = 0;
            std::uint64_t oldest = now;
            for (auto &[k, e] : map)
                if (e.st == St::Resident && e.cls == cls && e.last < oldest)
                {
                    oldest = e.last;
                    victim = k;
                }
            if (!victim)
                return false;
            auto &v = map[victim];
            pool.free_slots.push_back(v.page * int(kPageSlices) + v.slot);
            map.erase(victim);
        }
        const int id = pool.free_slots.back();
        pool.free_slots.pop_back();
        page = id / int(kPageSlices);
        slot = id % int(kPageSlices);
        return true;
    }
    void trim_cpu()
    { /* mu held: drop oldest decoded-not-uploaded images beyond the RAM budget */
        while (cpu_used > budget.cpu_bytes)
        {
            ThumbKey victim = 0;
            std::uint64_t oldest = ~0ull;
            for (auto &[k, e] : map)
                if (e.st == St::Cpu && e.last < oldest)
                {
                    oldest = e.last;
                    victim = k;
                }
            if (!victim)
                break;
            auto it = map.find(victim);
            cpu_used -= it->second.img.rgba.size();
            map.erase(it);
        }
    }
    void decode_job(ThumbKey key)
    {
        ThumbSource src;
        int cls = 0;
        {
            std::lock_guard lock(mu);
            auto it = map.find(key);
            if (it == map.end() || it->second.st != St::Queued)
                return;
            if (frame.load() > it->second.last + kStaleFrames)
            {
                map.erase(it);
                return;
            } /* scrolled away: cancel */
            it->second.st = St::Decoding;
            src = it->second.source;
            cls = it->second.cls;
        }
        RgbaImage img;
        unsigned sw = 0, sh = 0;
        bool ok = true;
        try
        {
            const unsigned side = kSide[cls];
            const Loaded l = load(src);
            switch (l.kind)
            {
            case Loaded::Dds: {
                const auto meta = inspect_texture_dds(*l.bytes);
                sw = meta.width;
                sh = meta.height;
                unsigned mip = 0;
                while (mip + 1 < meta.mips && std::max(meta.width >> (mip + 1), meta.height >> (mip + 1)) >= side * 2)
                    ++mip;
                std::unique_ptr<GpuResolve> tmp;
                img = resolver(tmp).run(dds_plane(*l.bytes, meta, mip, 0), side, side, true);
                break;
            }
            case Loaded::Vtf: {
                const auto info = inspect_vtf_preview(*l.bytes);
                sw = info.width;
                sh = info.height;
                unsigned mip = 0;
                while (mip + 1 < info.mips && std::max(info.width >> (mip + 1), info.height >> (mip + 1)) >= side * 2)
                    ++mip;
                const auto plane = vtf_preview_dds(*l.bytes, mip, 0, 0, 0);
                std::unique_ptr<GpuResolve> tmp;
                img = resolver(tmp).run(plane, side, side, true);
                break;
            }
            case Loaded::Wic: {
                auto full = wic_load(src.file, side, &sw, &sh);
                img = into_square(full, side);
                break;
            }
            case Loaded::Rgba: {
                sw = src.rgba->width;
                sh = src.rgba->height;
                img = into_square(*src.rgba, side);
                break;
            }
            case Loaded::Render: {
                auto r = src.render(side);
                sw = r.width;
                sh = r.height;
                if (r.rgba.size() != std::size_t(r.width) * r.height * 4)
                    throw Error("Renderer returned a malformed image");
                img = into_square(r, side);
                break;
            }
            }
        }
        catch (...)
        {
            ok = false;
        }
        std::lock_guard lock(mu);
        auto it = map.find(key);
        if (it == map.end())
            return;
        Entry &e = it->second;
        e.src_w = sw;
        e.src_h = sh;
        e.source = ThumbSource{};
        if (!ok)
        {
            e.st = St::Failed;
            return;
        }
        e.img = std::move(img);
        e.st = St::Cpu;
        cpu_used += e.img.rgba.size();
        trim_cpu();
    }
    void begin_frame_if_needed()
    { /* mu held */
        const std::uint64_t f = ImGui::GetCurrentContext() ? std::uint64_t(ImGui::GetFrameCount()) + 1 : frame.load();
        if (f != upload_frame)
        {
            upload_frame = f;
            uploads_last_frame = uploads_this_frame;
            uploads_this_frame = 0;
            upload_start = std::chrono::steady_clock::now();
            frame.store(f);
        }
    }
    bool upload_allowed()
    {
        if (!device || !context)
            return false;
        if (uploads_this_frame >= budget.uploads_per_frame)
            return false;
        if (uploads_this_frame > 0 &&
            std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - upload_start).count() >
                budget.upload_ms)
            return false;
        return true;
    }
};
Cache &cache()
{
    static Cache c;
    return c;
}
ThumbKey mix(ThumbKey k, ThumbSize s)
{
    return k ^ (std::uint64_t(s) * 0x9E3779B97F4A7C15ull);
}
}

/* ---------- public API ---------- */

ThumbKey thumb_key(std::string_view id, std::uint64_t revision)
{
    std::uint64_t h = 1469598103934665603ull;
    for (unsigned char c : id)
    {
        h ^= c;
        h *= 1099511628211ull;
    }
    for (int i = 0; i < 8; ++i)
    {
        h ^= (revision >> (i * 8)) & 255;
        h *= 1099511628211ull;
    }
    return h ? h : 1;
}
ThumbKey thumb_key_file(const std::filesystem::path &file)
{
    std::error_code ec;
    const auto t = std::filesystem::last_write_time(file, ec);
    const auto s = path_text(file);
    return thumb_key(s, ec ? 0 : std::uint64_t(t.time_since_epoch().count()));
}
const std::vector<std::string> &thumbnail_file_extensions()
{
    static const std::vector<std::string> list = [] {
        std::vector<std::string> out(std::begin(kNativeTextureExtensions), std::end(kNativeTextureExtensions));
        for (const auto &e : wic_extensions())
            if (std::find(out.begin(), out.end(), e) == out.end())
                out.push_back(e);
        return out;
    }();
    return list;
}
bool thumbnail_file_supported(const std::filesystem::path &file)
{
    const auto e = lower_ext(file);
    const auto &list = thumbnail_file_extensions();
    return std::find(list.begin(), list.end(), e) != list.end();
}

ThumbResult thumbnail_cached(ThumbKey key, ThumbSize size)
{
    auto &c = cache();
    ThumbResult r;
    const ThumbKey k = mix(key, size);
    std::lock_guard lock(c.mu);
    c.begin_frame_if_needed();
    auto it = c.map.find(k);
    if (it == c.map.end())
        return r;
    Entry &e = it->second;
    e.last = c.frame.load();
    r.width = e.src_w;
    r.height = e.src_h;
    if (e.st == St::Cpu && c.upload_allowed())
    {
        int page = -1, slot = -1;
        if (c.alloc_slot(e.cls, page, slot))
        {
            it = c.map.find(k); /* eviction may have rehashed nothing, but re-find for safety */
            Entry &en = it->second;
            Page &pg = c.pools[en.cls].pages[std::size_t(page)];
            const unsigned side = kSide[en.cls];
            c.context->UpdateSubresource(pg.tex.Get(), D3D11CalcSubresource(0, unsigned(slot), 1), nullptr,
                                         en.img.rgba.data(), side * 4, 0);
            pg.owner[slot] = k;
            en.page = page;
            en.slot = slot;
            en.st = St::Resident;
            c.cpu_used -= en.img.rgba.size();
            en.img = RgbaImage{};
            ++c.uploads_this_frame;
        }
    }
    it = c.map.find(k);
    if (it == c.map.end())
        return r;
    Entry &e2 = it->second;
    if (e2.st == St::Resident)
    {
        r.ready = true;
        r.texture = ImTextureRef(ImTextureID(
            reinterpret_cast<std::uintptr_t>(c.pools[e2.cls].pages[std::size_t(e2.page)].srv[e2.slot].Get())));
    }
    else if (e2.st == St::Failed)
        r.failed = true;
    else
        r.pending = true;
    return r;
}
ThumbResult thumbnail_request(ThumbKey key, ThumbSource source, ThumbSize size)
{
    auto r = thumbnail_cached(key, size);
    if (r.ready || r.pending || r.failed)
        return r;
    if (source.empty())
    {
        r.failed = true;
        return r;
    }
    auto &c = cache();
    const ThumbKey k = mix(key, size);
    {
        std::lock_guard lock(c.mu);
        Entry e;
        e.source = std::move(source);
        e.cls = std::uint8_t(size);
        e.last = c.frame.load();
        c.map.emplace(k, std::move(e));
        c.lo.push_back([k] { cache().decode_job(k); });
        c.ask();
    }
    r.pending = true;
    return r;
}
void thumbnail_invalidate(ThumbKey key)
{
    auto &c = cache();
    std::lock_guard lock(c.mu);
    for (int s = 0; s < 2; ++s)
    {
        auto it = c.map.find(mix(key, ThumbSize(s)));
        if (it == c.map.end())
            continue;
        Entry &e = it->second;
        if (e.st == St::Resident)
            c.pools[e.cls].free_slots.push_back(e.page * int(kPageSlices) + e.slot);
        else if (e.st == St::Cpu)
            c.cpu_used -= e.img.rgba.size();
        if (e.st == St::Decoding)
            e.st = St::Failed; /* result is discarded below on next request */
        c.map.erase(it);
    }
}
void thumbnails_clear()
{
    auto &c = cache();
    std::lock_guard lock(c.mu);
    /* c.lo also holds thumbnails_post jobs (material/model resolves) that must still run; queued decode
       jobs become no-ops once their entry is erased below. */
    for (auto it = c.map.begin(); it != c.map.end();)
    {
        if (it->second.st == St::Decoding)
        {
            ++it;
            continue;
        }
        it = c.map.erase(it);
    }
    c.cpu_used = 0;
    for (auto &p : c.pools)
    {
        p.free_slots.clear();
        for (int pg = 0; pg < int(p.pages.size()); ++pg)
            for (int s = int(kPageSlices) - 1; s >= 0; --s)
                p.free_slots.push_back(pg * int(kPageSlices) + s);
    }
}
void thumbnails_attach(ID3D11Device *device, ID3D11DeviceContext *context)
{
    auto &c = cache();
    std::lock_guard lock(c.mu);
    if (c.device.Get() == device && c.context.Get() == context)
        return;
    c.release_gpu();
    c.device = device;
    c.context = context;
    c.recompute();
}
void thumbnails_detach()
{
    auto &c = cache();
    std::lock_guard lock(c.mu);
    c.release_gpu();
    c.device.Reset();
    c.context.Reset();
}
void thumbnails_shutdown()
{
    thumbnails_detach();
    cache().stop();
    std::lock_guard lock(cache().mu);
    cache().map.clear();
    cache().cpu_used = 0;
}
ThumbStats thumbnail_stats()
{
    auto &c = cache();
    std::lock_guard lock(c.mu);
    ThumbStats s;
    s.budget = c.budget;
    s.cpu_used = c.cpu_used;
    s.jobs = unsigned(c.hi.size() + c.lo.size()) + c.running.load();
    s.uploads_last_frame = std::max(c.uploads_last_frame, c.uploads_this_frame);
    for (auto &[k, e] : c.map)
    {
        switch (e.st)
        {
        case St::Resident:
            ++s.resident;
            s.gpu_used += std::uint64_t(kSide[e.cls]) * kSide[e.cls] * 4;
            break;
        case St::Cpu:
            ++s.decoded;
            break;
        case St::Failed:
            ++s.failed;
            break;
        default:
            ++s.queued;
        }
    }
    return s;
}
void thumbnails_set_budget(std::uint64_t gpu, std::uint64_t cpu, unsigned uploads)
{
    auto &c = cache();
    std::lock_guard lock(c.mu);
    c.gpu_override = gpu;
    c.cpu_override = cpu;
    c.uploads_override = uploads;
    c.release_gpu();
    c.recompute();
    c.trim_cpu();
}

TextureInfo texture_source_info(const ThumbSource &src)
{
    TextureInfo t;
    const Loaded l = load(src);
    switch (l.kind)
    {
    case Loaded::Dds: {
        const auto m = inspect_texture_dds(*l.bytes);
        t.width = m.width;
        t.height = m.height;
        t.depth = m.depth;
        t.mips = m.mips;
        t.layers = m.layers;
        t.faces = m.faces;
        t.dxgi_format = m.dxgi_format;
        t.srgb = m.srgb;
        t.cube = m.cube;
        t.volume = m.volume;
        t.source_bytes = l.bytes->size();
        t.format = dxgi_format_name(m.dxgi_format);
        break;
    }
    case Loaded::Vtf: {
        const auto i = inspect_vtf_preview(*l.bytes);
        t.width = i.width;
        t.height = i.height;
        t.depth = std::max(1u, i.depth);
        t.mips = std::max(1u, i.mips);
        t.layers = std::max(1u, i.frames);
        t.faces = std::max(1u, i.faces);
        t.cube = i.faces > 1;
        t.source_bytes = l.bytes->size();
        try
        {
            const auto plane = vtf_preview_dds(*l.bytes, 0, 0, 0, 0);
            const auto m = inspect_texture_dds(plane);
            t.dxgi_format = m.dxgi_format;
            t.srgb = m.srgb;
            t.format = std::string("VTF ") + dxgi_format_name(m.dxgi_format);
        }
        catch (...)
        {
            t.format = "VTF";
        }
        break;
    }
    case Loaded::Wic: {
        unsigned w = 0, h = 0;
        wic_size(src.file, w, h);
        t.width = w;
        t.height = h;
        std::error_code ec;
        t.source_bytes = std::filesystem::file_size(src.file, ec);
        auto e = lower_ext(src.file);
        for (auto &ch : e)
            ch = char(std::toupper(static_cast<unsigned char>(ch)));
        t.format = e.size() > 1 ? e.substr(1) + " RGBA8" : "Image";
        t.srgb = true;
        t.mips = mip_count(w, h);
        t.generated_mips = true;
        break;
    }
    case Loaded::Rgba: {
        t.width = src.rgba->width;
        t.height = src.rgba->height;
        t.format = "RGBA8";
        t.srgb = true;
        t.mips = mip_count(t.width, t.height);
        t.generated_mips = true;
        t.source_bytes = src.rgba->rgba.size();
        break;
    }
    case Loaded::Render: {
        auto r = src.render(0);
        t.width = r.width;
        t.height = r.height;
        t.format = "Rendered RGBA8";
        t.srgb = true;
        t.mips = mip_count(t.width, t.height);
        t.generated_mips = true;
        break;
    }
    }
    return t;
}
/* The size an exported DX10 plane is decoded at. D3D11 only creates block-compressed textures whose top level is whole
   4x4 blocks, but a tail mip (2x2, 1x1) is stored as one full block, so such a plane is declared at its padded size:
   padded then holds it with that size in its header. Other planes decode unchanged and leave padded empty. */
static std::pair<unsigned, unsigned> decode_size(std::span<const std::uint8_t> plane, unsigned w, unsigned h,
                                                 std::vector<std::uint8_t> &padded)
{
    const bool dx10 = plane.size() >= 148 && std::memcmp(plane.data() + 84, "DX10", 4) == 0;
    std::uint32_t format = 0;
    if (dx10)
        std::memcpy(&format, plane.data() + 128, 4);
    if (!dx10 || !dds_format_is_block(format) || (w % 4 == 0 && h % 4 == 0))
        return {w, h};
    const std::uint32_t pw = (w + 3) & ~3u, ph = (h + 3) & ~3u;
    padded.assign(plane.begin(), plane.end());
    std::memcpy(padded.data() + 12, &ph, 4);
    std::memcpy(padded.data() + 16, &pw, 4);
    return {pw, ph};
}
/* Decodes one exported DX10 plane at its real size: a padded plane (decode_size) is decoded texel for texel and cropped
   back. */
static RgbaImage resolve_plane(GpuResolve &gpu, std::span<const std::uint8_t> plane, unsigned w, unsigned h)
{
    std::vector<std::uint8_t> padded;
    const auto [pw, ph] = decode_size(plane, w, h, padded);
    if (padded.empty())
        return gpu.run(plane, w, h, false);
    const RgbaImage full = gpu.run(padded, pw, ph, false);
    RgbaImage out;
    out.width = w;
    out.height = h;
    out.rgba.resize(std::size_t(w) * h * 4);
    for (unsigned y = 0; y < h; ++y)
        std::memcpy(out.rgba.data() + std::size_t(y) * w * 4, full.rgba.data() + std::size_t(y) * pw * 4,
                    std::size_t(w) * 4);
    return out;
}
static RgbaImage resolve_plane(std::span<const std::uint8_t> plane, unsigned w, unsigned h)
{
    std::unique_ptr<GpuResolve> tmp;
    return resolve_plane(resolver(tmp), plane, w, h);
}
struct TextureDecodeSession::State
{
    std::unique_ptr<GpuResolve> owned;
};
TextureDecodeSession::TextureDecodeSession()
{
    if (t_resolver)
        return;
    state = std::make_unique<State>();
    t_resolver = &state->owned;
}
TextureDecodeSession::~TextureDecodeSession()
{
    if (state)
        t_resolver = nullptr;
}
// The stored plane of a DDS or VTF source that a mip and layer are decoded from, and its size.
static TexturePlane mip_plane(const Loaded &l, unsigned mip, unsigned layer)
{
    TexturePlane out;
    if (l.kind == Loaded::Dds)
    {
        const auto m = inspect_texture_dds(*l.bytes);
        const unsigned mm = std::min(mip, m.mips - 1);
        out.width = std::max(1u, m.width >> mm);
        out.height = std::max(1u, m.height >> mm);
        out.dds = dds_plane(*l.bytes, m, mm, layer);
        return out;
    }
    const auto i = inspect_vtf_preview(*l.bytes);
    const unsigned mm = std::min(mip, std::max(1u, i.mips) - 1);
    out.dds = vtf_preview_dds(*l.bytes, mm, std::min(layer, i.frames ? i.frames - 1 : 0u), 0, 0);
    const auto m = inspect_texture_dds(out.dds);
    out.width = m.width;
    out.height = m.height;
    return out;
}
RgbaImage decode_texture_mip(const ThumbSource &src, unsigned mip, unsigned layer)
{
    const Loaded l = load(src);
    auto box = [&](RgbaImage base) {
        unsigned w = base.width, h = base.height;
        for (unsigned m = 0; m < mip && (w > 1 || h > 1); ++m)
        {
            w = std::max(1u, w / 2);
            h = std::max(1u, h / 2);
        }
        return (w == base.width && h == base.height) ? base : resample(base, w, h);
    };
    switch (l.kind)
    {
    case Loaded::Dds:
    case Loaded::Vtf: {
        const auto plane = mip_plane(l, mip, layer);
        return resolve_plane(plane.dds, plane.width, plane.height);
    }
    case Loaded::Wic:
        return box(wic_load(src.file, 0));
    case Loaded::Rgba:
        return box(*src.rgba);
    case Loaded::Render:
        return box(src.render(0));
    }
    throw Error("Unsupported texture source");
}
TexturePlane texture_mip_plane(const ThumbSource &src, unsigned mip, unsigned layer)
{
    const Loaded l = load(src);
    if (l.kind != Loaded::Dds && l.kind != Loaded::Vtf)
        throw Error("Texture source has no stored planes");
    return mip_plane(l, mip, layer);
}
RgbaImage decode_texture_plane(const TexturePlane &plane)
{
    return resolve_plane(plane.dds, plane.width, plane.height);
}
struct TextureBatchDecoder::State
{
    std::unique_ptr<GpuResolve> gpu;
    unsigned target_side = 0; // 0: the largest
};
TextureBatchDecoder::TextureBatchDecoder() : state(std::make_unique<State>())
{
}
TextureBatchDecoder::TextureBatchDecoder(unsigned target_side) : state(std::make_unique<State>())
{
    state->target_side = target_side;
}
TextureBatchDecoder::~TextureBatchDecoder() = default;
std::vector<DecodedPlane> TextureBatchDecoder::decode(std::span<const TexturePlane> planes)
{
    std::vector<DecodedPlane> out(planes.size());
    if (planes.empty())
        return out;
    try
    {
        if (!state->gpu)
            state->gpu = std::make_unique<GpuResolve>();
        std::vector<std::vector<std::uint8_t>> padded(planes.size());
        std::vector<GpuResolve::BatchPlane> batch(planes.size());
        for (std::size_t i = 0; i < planes.size(); ++i)
        {
            const auto &plane = planes[i];
            const auto [w, h] = decode_size(plane.dds, plane.width, plane.height, padded[i]);
            batch[i].dds = padded[i].empty() ? std::span<const std::uint8_t>(plane.dds)
                                             : std::span<const std::uint8_t>(padded[i]);
            batch[i].w = w;
            batch[i].h = h;
            batch[i].keep_w = plane.width;
            batch[i].keep_h = plane.height;
        }
        state->gpu->run_all(batch, out, state->target_side);
    }
    catch (...)
    {
        state->gpu.reset(); // a device that failed is not used again
        throw;
    }
    // A plane the shared targets did not take is decoded on its own, so it ends as decode_texture_plane ends it.
    for (std::size_t i = 0; i < planes.size(); ++i)
        if (out[i].image.rgba.empty())
            try
            {
                out[i] = {resolve_plane(*state->gpu, planes[i].dds, planes[i].width, planes[i].height), {}};
            }
            catch (const std::exception &e)
            {
                out[i] = {{}, e.what()};
            }
    return out;
}
/* A running render can itself be waiting for the UI's material pump. Park at
   job boundaries without joining or invalidating queued/in-flight decodes. */
void thumbnails_hibernate(bool suspend)
{
    auto &c = cache();
    if (suspend)
    {
        {
            std::lock_guard lock(c.mu);
            if (c.parked)
                return;
            c.parked = true;
            c.release_gpu();
            c.release_resolvers = true;
            c.ask();
        }
    }
    else
    {
        std::lock_guard lock(c.mu);
        if (!c.parked)
            return;
        c.parked = false;
        c.ask();
    }
}
unsigned thumbnails_worker_count()
{
    auto &c = cache();
    std::lock_guard lock(c.mu);
    return c.parked ? 0u : unsigned(c.turns->running());
}
std::uint64_t thumbnails_vram_bytes()
{
    auto &c = cache();
    std::lock_guard lock(c.mu);
    std::uint64_t b = 0;
    for (int k = 0; k < 2; ++k)
        b += std::uint64_t(c.pools[k].pages.size()) * kPageSlices * kSide[k] * kSide[k] * 4;
    return b;
}
void thumbnails_post(std::function<void()> job, bool high)
{
    auto &c = cache();
    {
        std::lock_guard lock(c.mu);
        (high ? c.hi : c.lo).push_back(std::move(job));
        c.ask(high);
    }
}
bool thumbnails_stopping()
{
    return joining;
}

ID3D11Device *thumbnails_device()
{
    return cache().device.Get();
}
ID3D11DeviceContext *thumbnails_context()
{
    return cache().context.Get();
}

const char *dxgi_format_name(unsigned f)
{
    switch (f)
    {
    case 2:
        return "RGBA32F";
    case 6:
        return "RGB32F";
    case 10:
        return "RGBA16F";
    case 11:
        return "RGBA16";
    case 13:
        return "RGBA16 SNORM";
    case 16:
        return "RG32F";
    case 24:
        return "RGB10A2";
    case 26:
        return "R11G11B10F";
    case 28:
    case 29:
        return "RGBA8";
    case 31:
        return "RGBA8 SNORM";
    case 34:
        return "RG16F";
    case 35:
        return "RG16";
    case 37:
        return "RG16 SNORM";
    case 41:
        return "R32F";
    case 49:
        return "RG8";
    case 51:
        return "RG8 SNORM";
    case 54:
        return "R16F";
    case 56:
        return "R16";
    case 58:
        return "R16 SNORM";
    case 61:
        return "R8";
    case 63:
        return "R8 SNORM";
    case 65:
        return "A8";
    case 67:
        return "RGB9E5";
    case 71:
    case 72:
        return "BC1";
    case 74:
    case 75:
        return "BC2";
    case 77:
    case 78:
        return "BC3";
    case 80:
        return "BC4";
    case 81:
        return "BC4 SNORM";
    case 83:
        return "BC5";
    case 84:
        return "BC5 SNORM";
    case 87:
    case 91:
        return "BGRA8";
    case 88:
    case 93:
        return "BGRX8";
    case 95:
        return "BC6H";
    case 96:
        return "BC6H SF16";
    case 98:
    case 99:
        return "BC7";
    default:
        return "DXGI";
    }
}
RgbaImage render_waveform(std::span<const float> s, unsigned w, unsigned h, ImU32 color)
{
    std::unique_ptr<GpuResolve> tmp;
    return resolver(tmp).waveform(s, w, h, color);
}
}
