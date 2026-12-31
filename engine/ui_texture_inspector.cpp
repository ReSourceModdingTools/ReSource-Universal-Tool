// S4 Texture inspector (ui3 design 3.8) and the S4 headless self-test.
#include "engine/ui_texture_inspector.hpp"
#include "foundation/dialogs.hpp"
#include "foundation/core.hpp"
#include "formats/atlas.hpp"
#include "formats/scratch.hpp"
#include "formats/texture_export_options.hpp"
#include "foundation/ui_tutorial.hpp"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "engine/shader_compile_cache.hpp"
#include <deque>
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <shobjidl.h>
#include <wrl/client.h>
#include <imgui_internal.h>
#include <backends/imgui_impl_dx11.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <thread>
#include <string>

namespace rsr::ui
{
using Microsoft::WRL::ComPtr;
namespace
{

constexpr int kBins = 64;
constexpr std::size_t kRetainedDocs =
    6;                       /* view state kept for inspectors that went off screen; visible ones never evict */
constexpr int kMaxMips = 32; /* texture dimensions are 32-bit, so a chain has at most 32 levels */

/* Results written by worker jobs, read by the UI thread. */
struct Shared
{
    std::mutex mu;
    ThumbSource source;
    bool info_ok = false, failed = false, busy = false;
    TextureInfo info;
    std::string error;
    std::shared_ptr<const RgbaImage> pixels;
    int pixels_mip = -1, pixels_req = -1; /* decoded mip (clamped) and the mip that was asked for */
};
std::uint32_t variant_code(int mip, int channel, bool alpha, bool invert)
{
    return std::uint32_t(mip) | (std::uint32_t(channel) << 8) | (alpha ? 1u << 12 : 0) | (invert ? 1u << 13 : 0);
}

/* GPU side: the decoded mip is uploaded once; channel/alpha/invert are a pixel shader with a cbuffer
   (a toggle only re-renders), and the histogram is a compute shader that reads back just the bin buffer. */
constexpr int kHistRows = 5;
int bin_shift()
{
    int s = 0;
    while ((256 >> s) > kBins && s < 8)
        ++s;
    return s;
} /* 256 byte values folded into kBins bins */
const char *kGpuSource = R"HLSL(
cbuffer Cb:register(b0){uint W;uint H;uint Channel;uint Alpha;uint Invert;uint Pad0;uint Pad1;uint Pad2;};
Texture2D<float4> Src:register(t0);
RWStructuredBuffer<uint> Hist:register(u0);
float4 vs(uint id:SV_VertexID):SV_Position{
 float2 uv=float2((id<<1)&2,id&2);
 return float4(uv*float2(2,-2)+float2(-1,1),0,1);
}
float4 ps(float4 pos:SV_Position):SV_Target{
 float4 s=Src.Load(int3(int2(pos.xy),0));
 uint av=uint(round(s.a*255.0));const float a=float(Invert!=0?255u-av:av)/255.0;
 if(Channel==0)return float4(s.rgb,Alpha!=0?a:1.0);
 float v=Channel==4?a:(Channel==1?s.r:(Channel==2?s.g:s.b));
 return float4(v,v,v,1.0);
}
groupshared uint Local[HIST_ROWS*HIST_BINS];
[numthreads(8,8,1)]
void hist(uint3 id:SV_DispatchThreadID,uint gi:SV_GroupIndex){
 for(uint i=gi;i<HIST_ROWS*HIST_BINS;i+=64)Local[i]=0;
 GroupMemoryBarrierWithGroupSync();
 if(id.x<W&&id.y<H){
  uint4 p=uint4(round(Src.Load(int3(id.xy,0))*255.0));
  for(uint k=0;k<4;++k)InterlockedAdd(Local[k*HIST_BINS+(p[k]>>BIN_SHIFT)],1);
  InterlockedAdd(Local[4*HIST_BINS+((((p.x*54u+p.y*183u+p.z*19u)>>8))>>BIN_SHIFT)],1);
 }
 GroupMemoryBarrierWithGroupSync();
 for(uint j=gi;j<HIST_ROWS*HIST_BINS;j+=64)if(Local[j]!=0)InterlockedAdd(Hist[j],Local[j]);
}
)HLSL";
struct GpuCb
{
    std::uint32_t w, h, channel, alpha, invert, pad[3];
};
struct GpuRes
{
    ID3D11Device *dev = nullptr;
    bool failed = false;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11ComputeShader> cs;
    ComPtr<ID3D11Buffer> cb, hist;
    ComPtr<ID3D11UnorderedAccessView> uav;
};
GpuRes g_gpu;
bool gpu_resources()
{
    ID3D11Device *dev = thumbnails_device();
    if (!dev)
        return false;
    if (g_gpu.dev == dev)
        return !g_gpu.failed && g_gpu.cs;
    g_gpu = GpuRes{};
    g_gpu.dev = dev;
    g_gpu.failed = true;
    const std::string bins = std::to_string(kBins), shift = std::to_string(bin_shift()),
                      rows = std::to_string(kHistRows);
    const D3D_SHADER_MACRO defs[] = {
        {"HIST_BINS", bins.c_str()}, {"BIN_SHIFT", shift.c_str()}, {"HIST_ROWS", rows.c_str()}, {nullptr, nullptr}};
    auto compile = [&](const char *entry, const char *target, ComPtr<ID3DBlob> &blob) {
        ComPtr<ID3DBlob> err;
        return SUCCEEDED(rsr::compile_shader_cached(
            kGpuSource, std::strlen(kGpuSource), "RUT texture inspector", defs, nullptr, entry, target,
            D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &err));
    };
    ComPtr<ID3DBlob> bv, bp, bc;
    if (!compile("vs", "vs_5_0", bv) || !compile("ps", "ps_5_0", bp) || !compile("hist", "cs_5_0", bc))
        return false;
    if (FAILED(dev->CreateVertexShader(bv->GetBufferPointer(), bv->GetBufferSize(), nullptr, &g_gpu.vs)) ||
        FAILED(dev->CreatePixelShader(bp->GetBufferPointer(), bp->GetBufferSize(), nullptr, &g_gpu.ps)) ||
        FAILED(dev->CreateComputeShader(bc->GetBufferPointer(), bc->GetBufferSize(), nullptr, &g_gpu.cs)))
        return false;
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = sizeof(GpuCb);
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    if (FAILED(dev->CreateBuffer(&bd, nullptr, &g_gpu.cb)))
        return false;
    bd = D3D11_BUFFER_DESC{};
    bd.ByteWidth = UINT(sizeof(std::uint32_t) * kHistRows * kBins);
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    bd.StructureByteStride = sizeof(std::uint32_t);
    if (FAILED(dev->CreateBuffer(&bd, nullptr, &g_gpu.hist)))
        return false;
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};
    ud.Format = DXGI_FORMAT_UNKNOWN;
    ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    ud.Buffer.NumElements = kHistRows * kBins;
    if (FAILED(dev->CreateUnorderedAccessView(g_gpu.hist.Get(), &ud, &g_gpu.uav)))
        return false;
    g_gpu.failed = false;
    return true;
}
/* Each layer owns its readback buffer, so its bins can be read on a later frame without blocking. */
bool gpu_hist_stage(ID3D11Device *dev, ComPtr<ID3D11Buffer> &stage)
{
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = UINT(sizeof(std::uint32_t) * kHistRows * kBins);
    bd.Usage = D3D11_USAGE_STAGING;
    bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    return SUCCEEDED(dev->CreateBuffer(&bd, nullptr, stage.ReleaseAndGetAddressOf()));
}
void gpu_cb(ID3D11DeviceContext *cx, const RgbaImage &img, int channel, bool alpha, bool invert)
{
    GpuCb c{img.width, img.height, std::uint32_t(channel), alpha ? 1u : 0u, invert ? 1u : 0u, {0, 0, 0}};
    cx->UpdateSubresource(g_gpu.cb.Get(), 0, nullptr, &c, 0, 0);
}
/* Histogram of the uploaded mip. The bins are copied to the layer's staging buffer and read back by
   gpu_hist_read on a later frame, so the UI thread never stalls on the GPU queue. */
void gpu_hist_dispatch(ID3D11DeviceContext *cx, ID3D11ShaderResourceView *src, const RgbaImage &img,
                       ID3D11Buffer *stage)
{
    const UINT zero[4] = {0, 0, 0, 0};
    cx->ClearUnorderedAccessViewUint(g_gpu.uav.Get(), zero);
    gpu_cb(cx, img, 0, true, false);
    ID3D11Buffer *cb = g_gpu.cb.Get();
    ID3D11UnorderedAccessView *uav = g_gpu.uav.Get();
    ID3D11UnorderedAccessView *none = nullptr;
    ID3D11ShaderResourceView *nosrv = nullptr;
    cx->CSSetShader(g_gpu.cs.Get(), nullptr, 0);
    cx->CSSetConstantBuffers(0, 1, &cb);
    cx->CSSetShaderResources(0, 1, &src);
    cx->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
    cx->Dispatch((img.width + 7) / 8, (img.height + 7) / 8, 1);
    cx->CSSetUnorderedAccessViews(0, 1, &none, nullptr);
    cx->CSSetShaderResources(0, 1, &nosrv);
    cx->CSSetShader(nullptr, nullptr, 0);
    cx->CopyResource(stage, g_gpu.hist.Get());
}
/* Normalise per row exactly like the former CPU loop. 1 when read, 0 while the GPU is busy, -1 on failure. */
int gpu_hist_read(ID3D11DeviceContext *cx, ID3D11Buffer *stage, float out[kHistRows][kBins])
{
    D3D11_MAPPED_SUBRESOURCE m{};
    const HRESULT hr = cx->Map(stage, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING)
        return 0;
    if (FAILED(hr))
        return -1;
    const auto *h = static_cast<const std::uint32_t *>(m.pData);
    for (int k = 0; k < kHistRows; ++k)
    {
        std::uint32_t mx = 1;
        for (int b = 0; b < kBins; ++b)
            mx = std::max(mx, h[k * kBins + b]);
        for (int b = 0; b < kBins; ++b)
            out[k][b] = float(h[k * kBins + b]) / float(mx);
    }
    cx->Unmap(stage, 0);
    return 1;
}
void run_job(std::shared_ptr<Shared> sh, int mip_req)
{
    try
    {
        ThumbSource src;
        bool need_info = false;
        TextureInfo info;
        {
            std::lock_guard l(sh->mu);
            src = sh->source;
            need_info = !sh->info_ok;
            info = sh->info;
        }
        if (need_info)
        {
            info = texture_source_info(src);
            std::lock_guard l(sh->mu);
            sh->info = info;
            sh->info_ok = true;
        }
        const int mip = std::clamp(mip_req, 0, int(std::max(1u, info.mips)) - 1);
        auto px = std::make_shared<const RgbaImage>(decode_texture_mip(src, unsigned(mip)));
        std::lock_guard l(sh->mu);
        sh->pixels = px;
        sh->pixels_mip = mip;
        sh->pixels_req = mip_req;
        sh->busy = false;
    }
    catch (const std::exception &e)
    {
        std::lock_guard l(sh->mu);
        sh->error = e.what();
        sh->failed = true;
        sh->busy = false;
    }
    catch (...)
    {
        std::lock_guard l(sh->mu);
        sh->error = "Texture decode failed";
        sh->failed = true;
        sh->busy = false;
    }
}

/* UI-side view of one source (main or compare). */
struct Layer
{
    ThumbKey key = 0;
    std::shared_ptr<Shared> sh;
    ComPtr<ID3D11ShaderResourceView> srv;
    unsigned tw = 0, th = 0;
    std::uint32_t shown = ~0u;
    int requested_mip = -1, pixels_req = -1;
    ComPtr<ID3D11ShaderResourceView> src_srv;
    ComPtr<ID3D11Texture2D> out_tex;
    ComPtr<ID3D11RenderTargetView> out_rtv;
    ComPtr<ID3D11Buffer> hist_stage;
    bool uploaded = false, hist_pending = false;
    bool info_ok = false, failed = false;
    TextureInfo info;
    std::string error;
    std::shared_ptr<const RgbaImage> pixels;
    int pixels_mip = -1;
    float hist[kHistRows][kBins] = {};
    bool hist_ok = false;
    void reset(ThumbKey k, const ThumbSource &s)
    {
        *this = Layer{};
        key = k;
        sh = std::make_shared<Shared>();
        sh->source = s;
    }
    void release() { *this = Layer{}; }
    // Pull worker results, upload a finished display image, queue the next job if the wanted view changed.
    void update(int mip, int channel, bool alpha, bool invert)
    {
        if (!sh)
            return;
        const std::uint32_t want = variant_code(mip, channel, alpha, invert);
        {
            std::lock_guard l(sh->mu);
            if (sh->info_ok && !info_ok)
            {
                info = sh->info;
                info_ok = true;
            }
            if (sh->failed && !failed)
            {
                failed = true;
                error = sh->error;
            }
            if (sh->pixels && (sh->pixels_mip != pixels_mip || sh->pixels_req != pixels_req))
            {
                const RgbaImage &img = *sh->pixels;
                /* Upload, readout and PNG export read w*h*4 bytes, so a short image is never adopted. */
                if (!img.width || !img.height || img.rgba.size() / 4 / img.width < img.height)
                {
                    failed = true;
                    error = "Decoded texture has no pixels";
                    sh->pixels.reset();
                    pixels.reset();
                }
                else
                    pixels = sh->pixels;
                pixels_mip = sh->pixels_mip;
                pixels_req = sh->pixels_req;
                uploaded = false;
                hist_ok = false;
            }
            if (!failed && !sh->busy && pixels_req != mip && requested_mip != mip)
            {
                sh->busy = true;
                requested_mip = mip;
                thumbnails_post([s = sh, mip] { run_job(s, mip); }, true);
            }
        }
        if (!pixels || pixels_req != mip || failed)
            return;
        ID3D11Device *dev = thumbnails_device();
        ID3D11DeviceContext *cx = thumbnails_context();
        if (!dev || !cx)
            return;
        if (!gpu_resources())
        {
            if (g_gpu.dev == dev && g_gpu.failed)
            {
                failed = true;
                error = "GPU texture inspector unavailable";
            }
            return;
        }
        if (!uploaded)
        {
            src_srv.Reset();
            out_tex.Reset();
            out_rtv.Reset();
            srv.Reset();
            shown = ~0u;
            D3D11_TEXTURE2D_DESC td{};
            td.Width = pixels->width;
            td.Height = pixels->height;
            td.MipLevels = td.ArraySize = 1;
            td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_IMMUTABLE;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA init{pixels->rgba.data(), pixels->width * 4, 0};
            ComPtr<ID3D11Texture2D> tex;
            ComPtr<ID3D11ShaderResourceView> view;
            bool ok = SUCCEEDED(dev->CreateTexture2D(&td, &init, &tex)) &&
                      SUCCEEDED(dev->CreateShaderResourceView(tex.Get(), nullptr, &src_srv));
            td.Usage = D3D11_USAGE_DEFAULT;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
            ok = ok && SUCCEEDED(dev->CreateTexture2D(&td, nullptr, &out_tex)) &&
                 SUCCEEDED(dev->CreateRenderTargetView(out_tex.Get(), nullptr, &out_rtv)) &&
                 SUCCEEDED(dev->CreateShaderResourceView(out_tex.Get(), nullptr, &view));
            if (!ok)
            {
                /* Report once instead of retrying the same allocation every frame. */
                failed = true;
                error = "GPU upload failed for " + std::to_string(td.Width) + " x " + std::to_string(td.Height);
                return;
            }
            hist_pending = (hist_stage || gpu_hist_stage(dev, hist_stage));
            if (hist_pending)
                gpu_hist_dispatch(cx, src_srv.Get(), *pixels, hist_stage.Get());
            srv = view;
            tw = pixels->width;
            th = pixels->height;
            uploaded = true;
        }
        if (hist_pending)
        {
            const int read = gpu_hist_read(cx, hist_stage.Get(), hist);
            hist_pending = read == 0;
            hist_ok = read > 0;
        }
        if (shown == want)
            return;
        gpu_cb(cx, *pixels, channel, alpha, invert);
        ID3D11Buffer *cb = g_gpu.cb.Get();
        ID3D11RenderTargetView *rtv = out_rtv.Get();
        ID3D11ShaderResourceView *s0 = src_srv.Get();
        ID3D11ShaderResourceView *nosrv = nullptr;
        const D3D11_VIEWPORT vp{0, 0, float(pixels->width), float(pixels->height), 0, 1};
        cx->OMSetRenderTargets(1, &rtv, nullptr);
        cx->RSSetViewports(1, &vp);
        cx->RSSetState(nullptr);
        cx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
        cx->OMSetDepthStencilState(nullptr, 0);
        cx->IASetInputLayout(nullptr);
        cx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        cx->VSSetShader(g_gpu.vs.Get(), nullptr, 0);
        cx->PSSetShader(g_gpu.ps.Get(), nullptr, 0);
        cx->PSSetConstantBuffers(0, 1, &cb);
        cx->PSSetShaderResources(0, 1, &s0);
        cx->Draw(3, 0);
        cx->PSSetShaderResources(0, 1, &nosrv);
        ID3D11RenderTargetView *nort = nullptr;
        cx->OMSetRenderTargets(1, &nort, nullptr);
        shown = want;
    }
};

struct Doc
{
    ImGuiID id = 0;
    int last_frame = -1;
    Layer layer[2];
    bool details = false;
    int mip = 0, channel = 0, compare = 0;
    float zoom = 1;
    ImVec2 pan{0, 0};
    bool fit = true, alpha = true, invert = false, checker = true, grid = true;
    char size_text[128] = "", source_text[300] = "", file_text[32] = "", zoom_text[16] = "",
         mip_labels[kMaxMips][12] = {};
    int mip_label_count = 0;
    bool texts_ok = false;
    std::string export_error; /* last failed export, shown on the canvas until the next click or export */
};
std::deque<Doc> g_docs; /* deque: growing keeps the Doc& handed out this frame valid */

/* Device resources for drawing: point-wrap sampler and a 2x2 checker. */
struct DrawRes
{
    ID3D11Device *dev = nullptr;
    ComPtr<ID3D11SamplerState> point;
    ComPtr<ID3D11ShaderResourceView> checker;
};
DrawRes g_res;
bool draw_resources()
{
    ID3D11Device *dev = thumbnails_device();
    if (!dev)
        return false;
    if (g_res.dev == dev && g_res.point)
        return true;
    g_res = DrawRes{};
    g_res.dev = dev;
    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    if (FAILED(dev->CreateSamplerState(&sd, &g_res.point)))
        return false;
    const ImU32 a = tok().raised, b = tok().hover;
    const ImU32 px[4] = {a, b, b, a};
    D3D11_TEXTURE2D_DESC td{};
    td.Width = td.Height = 2;
    td.MipLevels = td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init{px, 8, 0};
    ComPtr<ID3D11Texture2D> tex;
    if (FAILED(dev->CreateTexture2D(&td, &init, &tex)) ||
        FAILED(dev->CreateShaderResourceView(tex.Get(), nullptr, &g_res.checker)))
    {
        g_res.point.Reset();
        return false;
    }
    return true;
}
void set_sampler_cb(const ImDrawList *, const ImDrawCmd *cmd)
{
    auto *rs = static_cast<ImGui_ImplDX11_RenderState *>(ImGui::GetPlatformIO().Renderer_RenderState);
    if (!rs || !rs->DeviceContext)
        return;
    auto *s = static_cast<ID3D11SamplerState *>(cmd->UserCallbackData);
    rs->DeviceContext->PSSetSamplers(0, 1, &s);
}
ImTextureRef tex_ref(ID3D11ShaderResourceView *v)
{
    return ImTextureRef(ImTextureID(reinterpret_cast<std::uintptr_t>(v)));
}

Doc &doc_for(ImGuiID id)
{
    const int frame = ImGui::GetFrameCount();
    Doc *oldest = nullptr;
    for (auto &d : g_docs)
    {
        if (d.id == id)
        {
            d.last_frame = frame;
            return d;
        }
        if (d.last_frame < frame - 1 && (!oldest || d.last_frame < oldest->last_frame))
            oldest = &d;
    }
    Doc &slot = (oldest && g_docs.size() >= kRetainedDocs) ? *oldest : g_docs.emplace_back();
    slot = Doc{};
    slot.id = id;
    slot.last_frame = frame;
    return slot;
}
void human_bytes(std::uint64_t b, char *out, std::size_t n)
{
    if (b >= 1024ull * 1024 * 1024)
        std::snprintf(out, n, "%.2f GB", double(b) / (1024.0 * 1024 * 1024));
    else if (b >= 1024ull * 1024)
        std::snprintf(out, n, "%.1f MB", double(b) / (1024.0 * 1024));
    else if (b >= 1024)
        std::snprintf(out, n, "%.1f KB", double(b) / 1024.0);
    else
        std::snprintf(out, n, "%u B", unsigned(b));
}
void build_texts(Doc &d, const TextureView &v)
{
    const auto &i = d.layer[0].info;
    int n = std::snprintf(d.size_text, sizeof d.size_text, "%u x %u  %s  %s", i.width, i.height, i.format.c_str(),
                          i.srgb ? "sRGB" : "Linear");
    if (i.layers > 1 && n > 0 && n < int(sizeof d.size_text))
        n += std::snprintf(d.size_text + n, sizeof d.size_text - std::size_t(n), "  %u layers", i.layers);
    if (i.cube && n > 0 && n < int(sizeof d.size_text))
        n += std::snprintf(d.size_text + n, sizeof d.size_text - std::size_t(n), "  cube");
    if (i.volume && n > 0 && n < int(sizeof d.size_text))
        std::snprintf(d.size_text + n, sizeof d.size_text - std::size_t(n), "  depth %u", i.depth);
    const std::string label = !v.source.label.empty()  ? v.source.label
                              : !v.source.file.empty() ? path_text(v.source.file)
                                                       : (v.name ? std::string(v.name) : std::string("Memory"));
    std::snprintf(d.source_text, sizeof d.source_text, "%s", label.c_str());
    human_bytes(i.source_bytes, d.file_text, sizeof d.file_text);
    d.mip_label_count = int(std::min(unsigned(kMaxMips), std::max(1u, i.mips)));
    for (int m = 0; m < d.mip_label_count; ++m)
        std::snprintf(d.mip_labels[m], sizeof d.mip_labels[m], "%u", std::max(1u, std::max(i.width, i.height) >> m));
    d.texts_ok = true;
}

/* ---------- export ---------- */
std::filesystem::path pick_path(bool folder, const std::wstring &name, const wchar_t *filter_name,
                                const wchar_t *filter_spec)
{
    const bool own = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE));
    std::filesystem::path out;
    ComPtr<IFileDialog> dlg;
    if (SUCCEEDED(folder ? rsr::dialogs::create_open(&dlg)
                         : rsr::dialogs::create_save(&dlg)))
    {
        DWORD o = 0;
        dlg->GetOptions(&o);
        dlg->SetOptions(o | FOS_FORCEFILESYSTEM | (folder ? FOS_PICKFOLDERS : FOS_OVERWRITEPROMPT));
        if (!folder)
        {
            COMDLG_FILTERSPEC f{filter_name, filter_spec};
            dlg->SetFileTypes(1, &f);
            dlg->SetFileName(name.c_str());
        }
        if (SUCCEEDED(dlg->Show(GetActiveWindow())))
        {
            ComPtr<IShellItem> item;
            PWSTR p = nullptr;
            if (SUCCEEDED(dlg->GetResult(&item)) && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p)))
            {
                out = p;
                CoTaskMemFree(p);
            }
        }
    }
    if (own)
        CoUninitialize();
    return out;
}
void write_bytes(const std::filesystem::path &p, const std::vector<std::uint8_t> &b)
{
    std::ofstream f(p, std::ios::binary);
    f.write(reinterpret_cast<const char *>(b.data()), std::streamsize(b.size()));
    if (!f)
        throw Error("Cannot write " + path_text(p));
}
bool is_dds_file(const std::filesystem::path &file)
{
    std::string e = file.extension().string();
    for (auto &c : e)
        c = char(std::tolower(static_cast<unsigned char>(c)));
    return e == ".dds";
}
std::shared_ptr<const std::vector<std::uint8_t>> dds_bytes(const ThumbSource &s)
{
    if (s.dds)
        return s.dds;
    if (is_dds_file(s.file))
        return std::make_shared<const std::vector<std::uint8_t>>(read_file(s.file));
    throw Error("Source is not a DDS texture");
}
std::wstring stem_of(const TextureView &v)
{
    std::string s = v.export_name            ? v.export_name
                    : v.name                 ? v.name
                    : !v.source.file.empty() ? v.source.file.stem().string()
                                             : "texture";
    for (auto &c : s)
        if (c == '/' || c == '\\' || c == ':')
            c = '_';
    return path_utf8(s).wstring();
}
bool export_menu(Doc &d, const TextureView &v)
{
    bool done = false;
    const Layer &L = d.layer[0];
    const bool dds = v.source.dds || is_dds_file(v.source.file);
    char label[64];
    std::snprintf(label, sizeof label, "PNG of mip %d", d.mip);
    try
    {
        if (ImGui::MenuItem(label, nullptr, false, L.pixels && L.pixels_mip == d.mip))
        {
            const std::wstring name = stem_of(v) + L"_mip" + std::to_wstring(d.mip) + L".png";
            auto p = pick_path(false, name, L"PNG image", L"*.png");
            if (!p.empty())
            {
                write_bytes(p, encode_texture_png(L.pixels->width, L.pixels->height, L.pixels->rgba));
                done = true;
            }
        }
        if (ImGui::MenuItem("Every mip as PNG", nullptr, false, dds))
        {
            auto folder = pick_path(true, L"", nullptr, nullptr);
            if (!folder.empty())
            {
                auto bytes = dds_bytes(v.source);
                TextureExportOptions o;
                o.format = TextureExportFormat::png;
                o.all_mips = true;
                o.include_metadata = false;
                auto r = export_texture_dds_options(*bytes, path_text(std::filesystem::path(stem_of(v))), o);
                for (auto &f : r.files)
                    write_bytes(folder / path_utf8(f.path), f.bytes);
                done = true;
            }
        }
        if (ImGui::MenuItem("Original DDS", nullptr, false, dds))
        {
            auto p = pick_path(false, stem_of(v) + L".dds", L"DDS texture", L"*.dds");
            if (!p.empty())
            {
                write_bytes(p, *dds_bytes(v.source));
                done = true;
            }
        }
    }
    catch (const std::exception &e)
    {
        d.export_error = std::string("Export failed: ") + e.what();
    }
    if (done)
        d.export_error.clear();
    return done;
}

/* ---------- canvas ---------- */
void draw_image(ImDrawList *dl, const Layer &L, ImVec2 mn, ImVec2 mx, float zoom, bool checker, ImU32 tint)
{
    const bool res = draw_resources();
    if (checker && res)
    {
        dl->AddCallback(set_sampler_cb, g_res.point.Get());
        dl->AddImage(tex_ref(g_res.checker.Get()), mn, mx, {0, 0}, {(mx.x - mn.x) / 16.f, (mx.y - mn.y) / 16.f});
        if (zoom < 1)
            dl->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
    }
    else if (res && zoom >= 1)
        dl->AddCallback(set_sampler_cb, g_res.point.Get());
    if (L.srv)
        dl->AddImage(tex_ref(L.srv.Get()), mn, mx, {0, 0}, {1, 1}, tint);
    if (res)
        dl->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
}
void draw_grid(ImDrawList *dl, ImVec2 mn, unsigned w, unsigned h, float zoom, ImVec2 c0, ImVec2 c1)
{
    const ImU32 col = (tok().line & 0x00ffffffu) | 0x90000000u;
    const int x0 = std::max(0, int((c0.x - mn.x) / zoom)), x1 = std::min(int(w), int(std::ceil((c1.x - mn.x) / zoom)));
    const int y0 = std::max(0, int((c0.y - mn.y) / zoom)), y1 = std::min(int(h), int(std::ceil((c1.y - mn.y) / zoom)));
    const float top = std::max(c0.y, mn.y), bot = std::min(c1.y, mn.y + float(h) * zoom), lef = std::max(c0.x, mn.x),
                rig = std::min(c1.x, mn.x + float(w) * zoom);
    for (int x = x0; x <= x1; ++x)
    {
        const float px = std::floor(mn.x + float(x) * zoom) + .5f;
        dl->AddLine({px, top}, {px, bot}, col);
    }
    for (int y = y0; y <= y1; ++y)
    {
        const float py = std::floor(mn.y + float(y) * zoom) + .5f;
        dl->AddLine({lef, py}, {rig, py}, col);
    }
}
}

void texture_inspector_release_all()
{
    g_docs.clear();
    g_res = DrawRes{};
    g_gpu = GpuRes{};
}

static int inspector(const char *id, const TextureView &v, ImVec2 size, const InspectorOptions &opt, bool packing,
                     int *mode = nullptr, float initialZoom = 0)
{
    const auto &m = met();
    const auto &t = tok();
    int result = InspectorNone;
    ImGui::PushID(id);
    Doc &d = doc_for(ImGui::GetID("doc"));
    if (d.layer[0].key != v.key || !d.layer[0].sh)
    {
        d.layer[0].reset(v.key, v.source);
        d.texts_ok = false;
        d.mip = 0;
        d.fit = initialZoom <= 0;
        d.zoom = d.fit ? 1 : initialZoom;
        d.pan = {0, 0};
    }
    const ThumbKey ck = v.compare ? v.compare->key : 0;
    if (d.layer[1].key != ck)
    {
        if (ck)
            d.layer[1].reset(ck, v.compare->source);
        else
            d.layer[1].release();
    }
    if (!v.compare)
        d.compare = 0;
    const bool compare_on = d.compare != 0 && d.layer[1].sh;
    d.layer[0].update(d.mip, d.channel, d.alpha, d.invert);
    if (compare_on)
        d.layer[1].update(std::min(d.mip, int(std::max(1u, d.layer[1].info.mips)) - 1), d.channel, d.alpha, d.invert);
    Layer &L = d.layer[0];
    if (opt.transparent_canvas && !L.srv && !L.failed)
        result |= InspectorPending;
    if (L.info_ok && !d.texts_ok)
        build_texts(d, v);
    if (size.x <= 0)
        size.x = ImGui::GetContentRegionAvail().x;
    if (size.y <= 0)
        size.y = ImGui::GetContentRegionAvail().y;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, opt.transparent_canvas ? IM_COL32(0, 0, 0, 0)
                                            : mode                 ? IM_COL32(18, 19, 21, 255)
                                                                   : t.bg);
    ImGui::BeginChild("inspector", size, ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    const bool details = opt.show_info && (!packing || d.details);
    const float info_h =
        details ? (m.row_h * .8f) * float(mode ? (v.placement ? 3 : 2) : (v.placement ? 5 : 4)) + m.space_m * 2 : 0.f;
    float toolbarHeight = 0;
    if (mode)
    {
        ImGui::SetCursorPos({m.space_s, m.space_s});
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {5 * m.scale, 4 * m.scale});
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {2 * m.scale, m.space_xs});
        auto group = [&](const char *gid, int &active, std::initializer_list<const char *> labels) {
            float width = 0;
            for (auto label : labels)
                width += ImGui::CalcTextSize(label).x + 12 * m.scale;
            if (ImGui::GetCursorPosX() + width > size.x - m.space_s)
            {
                ImGui::NewLine();
                ImGui::SetCursorPosX(m.space_s);
            }
            ImGui::PushID(gid);
            int i = 0;
            for (auto label : labels)
            {
                ImGui::PushStyleColor(ImGuiCol_Button, active == i ? t.accent : t.bg);
                if (ImGui::Button(label))
                    active = i;
                if (std::string_view(gid) == "mode")
                    RSR_TUT_CONTROL_N("textureinspector.mode.", label);
                else if (std::string_view(gid) == "channels")
                    RSR_TUT_CONTROL_N("textureinspector.channel.", label);
                else if (std::string_view(gid) == "compare")
                    RSR_TUT_CONTROL_N("textureinspector.compare.", label);
                ImGui::PopStyleColor();
                ++i;
                ImGui::SameLine();
            }
            ImGui::PopID();
        };
        group("mode", *mode, {"Flipbook", "Inspector"});
        if (L.tw)
        {
            std::snprintf(d.zoom_text, sizeof d.zoom_text, "%d%%", int(std::lround(d.zoom * 100)));
            if (ImGui::Button(d.zoom_text))
                d.fit = true;
            RSR_TUT_CONTROL("textureinspector.zoom");
            ImGui::SameLine();
        }
        group("channels", d.channel, {"RGBA", "R", "G", "B", "A"});
        if (v.compare)
            group("compare", d.compare, {"Single", "Side by side", "Onion"});
        if (ImGui::GetContentRegionAvail().x < m.icon_button + m.space_s)
            ImGui::NewLine();
        if (icon_button("view", Icon::Sliders, "View options, mips and export"))
            ImGui::OpenPopup("view_menu");
        ImGui::PopStyleVar(2);
        toolbarHeight = ImGui::GetCursorPosY() + m.space_xs;
        if (ImGui::BeginPopup("view_menu"))
        {
            if (ImGui::MenuItem("Fit to view", "F"))
                d.fit = true;
            ImGui::Checkbox("Alpha", &d.alpha);
            ImGui::BeginDisabled(!d.alpha && d.channel != 4);
            ImGui::Checkbox("Invert alpha", &d.invert);
            ImGui::EndDisabled();
            ImGui::Checkbox("Checkerboard", &d.checker);
            ImGui::Checkbox("Pixel grid", &d.grid);
            if (d.texts_ok)
            {
                if (ImGui::BeginMenu("Mips"))
                {
                    for (int i = 0; i < d.mip_label_count; ++i)
                        if (ImGui::MenuItem(d.mip_labels[i], nullptr, d.mip == i))
                        {
                            d.mip = i;
                            d.fit = true;
                        }
                    ImGui::EndMenu();
                }
                ImGui::PushTextWrapPos(340 * m.scale);
                ImGui::TextDisabled("Source  %s  %s", d.source_text, d.file_text);
                ImGui::PopTextWrapPos();
            }
            if (ImGui::BeginMenu("Export"))
            {
                if (export_menu(d, v))
                    result |= InspectorExported;
                ImGui::EndMenu();
            }
            ImGui::EndPopup();
        }
    }
    else if (opt.show_toolbar)
    {
        ImGui::SetCursorPos({m.space_m, m.space_s});
        if (packing && v.name && ImGui::CalcTextSize(v.name).x + 500 * m.scale < size.x)
        {
            push_font_small();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(v.name);
            pop_font();
            ImGui::SameLine();
        }
        if (!packing && L.tw)
        {
            std::snprintf(d.zoom_text, sizeof d.zoom_text, "%d%%", int(std::lround(d.zoom * 100)));
            if (chip(d.zoom_text, Tone::Neutral, false, "Fit to view  F"))
                d.fit = true;
            RSR_TUT_CONTROL("textureinspector.zoom");
            ImGui::SameLine();
        }
        const char *const chans[] = {packing ? "RGB" : "RGBA", "R", "G", "B", "A"};
        segmented("ch", &d.channel, chans, 5);
        if (v.compare)
        {
            ImGui::SameLine(0, m.space_l);
            static const char *const cmp[] = {"Single", "Side by side", "Onion"};
            segmented("cmp", &d.compare, cmp, 3);
        }
        const float right =
            m.icon_button * (opt.allow_export ? 3.f : 2.f) + ImGui::GetStyle().ItemSpacing.x * 2 + m.space_m;
        if (packing && d.texts_ok)
        {
            char stats[224];
            std::snprintf(stats, sizeof stats, "%s   %u %s   %s", d.size_text, L.info.mips,
                          L.info.mips == 1 ? "mip" : "mips", d.file_text);
            push_font_small();
            const float x = size.x - right - m.space_l - ImGui::CalcTextSize(stats).x;
            if (x > ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x + m.space_m)
            {
                ImGui::SameLine(x);
                ImGui::AlignTextToFramePadding();
                ImGui::TextDisabled("%s", stats);
            }
            pop_font();
        }
        ImGui::SameLine(
            std::max(ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x + m.space_l, ImGui::GetWindowWidth() - right));
        if (icon_button("view", Icon::Sliders, "View options"))
            ImGui::OpenPopup("view_menu");
        ImGui::SameLine();
        if (icon_button("fit", Icon::Maximize, "Fit to view  F"))
            d.fit = true;
        if (opt.allow_export)
        {
            ImGui::SameLine();
            if (icon_button("export", Icon::Download, "Export"))
                ImGui::OpenPopup("export_menu");
        }
        if (ImGui::BeginPopup("view_menu"))
        {
            ImGui::Checkbox("Alpha", &d.alpha);
            ImGui::BeginDisabled(!d.alpha && d.channel != 4);
            ImGui::Checkbox("Invert alpha", &d.invert);
            ImGui::EndDisabled();
            if (packing)
            {
                ImGui::Checkbox("Details and histogram", &d.details);
                ImGui::Text("Zoom %.0f%%", d.zoom * 100);
            }
            ImGui::Checkbox("Checkerboard", &d.checker);
            ImGui::Checkbox("Pixel grid", &d.grid);
            ImGui::EndPopup();
        }
        if (ImGui::BeginPopup("export_menu"))
        {
            if (export_menu(d, v))
                result |= InspectorExported;
            ImGui::EndPopup();
        }
    }
    const float top = mode ? toolbarHeight : opt.show_toolbar ? m.space_s * 2 + m.control_h : 0.f;
    RSR_TUT_TARGET_RECT(
        "textureinspector.toolbar", ImGui::GetWindowPos(),
        (ImVec2{ImGui::GetWindowPos().x + ImGui::GetWindowWidth(), ImGui::GetWindowPos().y + top}));
    ImGui::SetCursorPos({0, top});
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const ImVec2 cs(ImGui::GetWindowWidth(), std::max(32.f, ImGui::GetWindowHeight() - top - info_h));
    if (packing && d.checker && draw_resources())
    {
        auto *bg = ImGui::GetWindowDrawList();
        bg->AddCallback(set_sampler_cb, g_res.point.Get());
        bg->AddImage(tex_ref(g_res.checker.Get()), p0, {p0.x + cs.x, p0.y + cs.y}, {0, 0}, {cs.x / 24.f, cs.y / 24.f});
        bg->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
    }
    ImGui::InvisibleButton("canvas", cs, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle);
    RSR_TUT_TARGET("textureinspector.canvas");
    const bool hovered = ImGui::IsItemHovered(), active = ImGui::IsItemActive();
    auto &io = ImGui::GetIO();
    if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
        result |= InspectorDoubleClicked;
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const bool split = compare_on && d.compare == 1;
    const float pane_w = split ? (cs.x - 2) * .5f : cs.x;
    const unsigned w = L.tw, h = L.th;
    if (w && h)
    {
        const float fitz =
            std::min(8.f, std::min((pane_w - m.space_xl * 2) / float(w), (cs.y - m.space_xl * 2) / float(h)));
        const float fitted =
            std::max(.01f, packing && !details
                               ? fitz * std::clamp(480 * m.scale / std::max(1.f, cs.y - m.space_xl * 2), .62f, 1.f)
                               : fitz);
        if (d.fit)
        {
            d.zoom = fitted;
            d.pan = {0, 0};
        }
        const ImVec2 centre(p0.x + pane_w * .5f + d.pan.x, p0.y + cs.y * .5f + d.pan.y);
        ImVec2 mn(centre.x - float(w) * d.zoom * .5f, centre.y - float(h) * d.zoom * .5f);
        if (hovered && io.MouseWheel != 0)
        {
            const float nz = std::clamp(d.zoom * std::pow(1.25f, io.MouseWheel), .01f, 64.f);
            const float mx_ = split && io.MousePos.x > p0.x + pane_w ? io.MousePos.x - pane_w - 2 : io.MousePos.x;
            const ImVec2 rel((mx_ - mn.x) / d.zoom, (io.MousePos.y - mn.y) / d.zoom);
            const ImVec2 nmn(mx_ - rel.x * nz, io.MousePos.y - rel.y * nz);
            d.pan = {nmn.x + float(w) * nz * .5f - p0.x - pane_w * .5f,
                     nmn.y + float(h) * nz * .5f - p0.y - cs.y * .5f};
            d.zoom = nz;
            d.fit = false;
            mn = nmn;
        }
        if (active &&
            (ImGui::IsMouseDragging(ImGuiMouseButton_Left, 1) || ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 1)))
        {
            d.pan.x += io.MouseDelta.x;
            d.pan.y += io.MouseDelta.y;
            d.fit = false;
            mn.x += io.MouseDelta.x;
            mn.y += io.MouseDelta.y;
        }
        if (hovered && ImGui::IsKeyPressed(ImGuiKey_F, false))
            d.fit = true;
        if (hovered && ImGui::IsKeyPressed(ImGuiKey_1, false))
        {
            d.zoom = 1;
            d.fit = false;
        }
        RSR_TUT_STATE("textureinspector.zoomed", !d.fit && d.zoom != fitted);
        const bool checker = !opt.transparent_canvas && !packing && d.checker && d.channel == 0 && d.alpha;
        for (int pane = 0; pane < (split ? 2 : 1); ++pane)
        {
            const float ox = pane ? pane_w + 2 : 0;
            const ImVec2 c0(p0.x + ox, p0.y), c1(p0.x + ox + pane_w, p0.y + cs.y);
            dl->PushClipRect(c0, c1, true);
            const Layer &show = pane ? d.layer[1] : L;
            const unsigned sw = show.tw ? show.tw : w, sh = show.th ? show.th : h;
            const ImVec2 smn(mn.x + ox + (float(w) - float(sw)) * d.zoom * .5f,
                             mn.y + (float(h) - float(sh)) * d.zoom * .5f),
                smx(smn.x + float(sw) * d.zoom, smn.y + float(sh) * d.zoom);
            draw_image(dl, show, smn, smx, d.zoom, checker, IM_COL32_WHITE);
            if (!pane && compare_on && d.compare == 2 && d.layer[1].srv)
            {
                const Layer &c = d.layer[1];
                const ImVec2 cmn(mn.x + (float(w) - float(c.tw)) * d.zoom * .5f,
                                 mn.y + (float(h) - float(c.th)) * d.zoom * .5f);
                draw_image(dl, c, cmn, {cmn.x + float(c.tw) * d.zoom, cmn.y + float(c.th) * d.zoom}, d.zoom, false,
                           IM_COL32(255, 255, 255, 128));
            }
            if (d.grid && d.zoom >= 4 && (!packing || !d.fit))
                draw_grid(dl, smn, sw, sh, d.zoom, c0, c1);
            if (pane)
            {
                const char *lbl = v.compare_label ? v.compare_label : "Compare";
                push_font_small();
                dl->AddText({c0.x + m.space_m, c0.y + m.space_s}, t.dim, lbl);
                pop_font();
            }
            dl->PopClipRect();
        }
        if (split)
            dl->AddLine({p0.x + pane_w + 1, p0.y}, {p0.x + pane_w + 1, p0.y + cs.y}, t.line, 2);
    }
    else
    {
        const char *msg = L.failed ? nullptr : "Decoding texture";
        if (msg)
        {
            push_font_small();
            const ImVec2 ts = ImGui::CalcTextSize(msg);
            dl->AddText({p0.x + (cs.x - ts.x) * .5f, p0.y + (cs.y - ts.y) * .5f}, t.dim, msg);
            pop_font();
        }
        else
        {
            ImGui::SetCursorScreenPos({p0.x + m.pad, p0.y + m.pad});
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + cs.x - m.pad * 2);
            hint_box(L.error.c_str(), Tone::Err, Icon::Error);
            ImGui::PopTextWrapPos();
        }
    }
    if (!d.export_error.empty())
    {
        if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            d.export_error.clear();
        else
        {
            ImGui::SetCursorScreenPos({p0.x + m.pad, p0.y + m.pad});
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + cs.x - m.pad * 2);
            hint_box(d.export_error.c_str(), Tone::Err, Icon::Error);
            ImGui::PopTextWrapPos();
        }
    }
    /* pixel readout */
    char pixel[96] = "";
    int hx = -1, hy = -1;
    if ((hovered || (mode && d.zoom >= 4)) && w && h)
    {
        // When zoomed, keep a live reading for the pixel under the centre crosshair.
        const ImVec2 sample = hovered ? io.MousePos : ImVec2{p0.x + pane_w * .5f, p0.y + cs.y * .5f};
        const float pane_x = split && sample.x > p0.x + pane_w ? pane_w + 2 : 0;
        const ImVec2 centre(p0.x + pane_x + pane_w * .5f + d.pan.x, p0.y + cs.y * .5f + d.pan.y);
        const ImVec2 mn(centre.x - float(w) * d.zoom * .5f, centre.y - float(h) * d.zoom * .5f);
        hx = int(std::floor((sample.x - mn.x) / d.zoom));
        hy = int(std::floor((sample.y - mn.y) / d.zoom));
        if (hx >= 0 && hy >= 0 && hx < int(w) && hy < int(h))
        {
            if (L.pixels && L.pixels->width == w && L.pixels->height == h)
            {
                const std::uint8_t *p = &L.pixels->rgba[(std::size_t(hy) * w + std::size_t(hx)) * 4];
                if (mode)
                    std::snprintf(pixel, sizeof pixel, "%d %d   %u %u %u %u", hx, hy, p[0], p[1], p[2], p[3]);
                else
                    std::snprintf(pixel, sizeof pixel, "x %d  y %d    %u %u %u %u", hx, hy, p[0], p[1], p[2], p[3]);
            }
            if (d.zoom >= 4)
            {
                const ImVec2 a(mn.x + float(hx) * d.zoom, mn.y + float(hy) * d.zoom);
                dl->AddRect(a, {a.x + d.zoom, a.y + d.zoom}, IM_COL32_WHITE, 0, 0, 1.5f);
            }
        }
        else
            hx = hy = -1;
    }
    if (packing && !details && d.texts_ok && cs.y > 150 * m.scale)
    {
        // Separate child keeps clicks on the mip selector out of the pan gesture.
        const float step = std::clamp(cs.x * .038f, 34 * m.scale, 46 * m.scale),
                    stripH = step + m.type_small + m.space_s * 3 + ImGui::GetStyle().ScrollbarSize;
        const float stripW = std::min(cs.x * .34f, step * d.mip_label_count + 2 * m.space_s);
        ImGui::SetCursorPos({m.space_m, top + cs.y - stripH - m.space_m});
        ImGui::PushStyleColor(ImGuiCol_ChildBg, t.bg);
        ImGui::BeginChild("mip-strip", {stripW, stripH}, ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
        push_font_small();
        RSR_TUT_TARGET_WINDOW("textureinspector.mips");
        for (int i = 0; i < d.mip_label_count; ++i)
        {
            ImGui::SetCursorPos({m.space_s + i * step, m.space_xs});
            ImGui::PushID(i);
            const auto a = ImGui::GetCursorScreenPos();
            const float side = std::max(8.f * m.scale, std::ldexp(step * .86f, -i)); /* i reaches 31 */
            if (ImGui::InvisibleButton("select", {step, step + m.type_small + m.space_s}))
            {
                d.mip = i;
                d.fit = true;
            }
            RSR_TUT_CONTROL_N("textureinspector.mip.", d.mip_labels[i]);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Mip %d   %u x %u", i, std::max(1u, L.info.width >> i),
                                  std::max(1u, L.info.height >> i));
            auto *strip = ImGui::GetWindowDrawList();
            const float cx = a.x + step * .5f;
            if (!ImGui::IsItemVisible())
            {
                ImGui::PopID();
                continue;
            }
            const auto thumb = i == 0 ? thumbnail(v.key, [&] { return v.source; })
                                      : thumbnail(thumb_key("packing-mip-" + std::to_string(i), v.key), [&] {
                                            ThumbSource s;
                                            s.render = [src = v.source, i](unsigned) {
                                                return decode_texture_mip(src, unsigned(i));
                                            };
                                            return s;
                                        });
            if (thumb.ready)
                strip->AddImage(thumb.texture, {cx - side * .5f, a.y + step - side}, {cx + side * .5f, a.y + step});
            const ImU32 color = d.mip == i ? t.accent : t.dim;
            strip->AddText({cx - ImGui::CalcTextSize(d.mip_labels[i]).x * .5f, a.y + step + m.space_xs}, color,
                           d.mip_labels[i]);
            ImGui::PopID();
        }
        pop_font();
        ImGui::EndChild();
        ImGui::PopStyleColor();
        if (pixel[0])
            ImGui::SetTooltip("%s", pixel);
    }
    /* info rows and histogram */
    if (details)
    {
        const float y0 = top + cs.y;
        dl->AddRectFilled({p0.x, p0.y + cs.y}, {p0.x + cs.x, p0.y + cs.y + info_h}, t.panel);
        dl->AddLine({p0.x, p0.y + cs.y}, {p0.x + cs.x, p0.y + cs.y}, t.line);
        RSR_TUT_TARGET_RECT("textureinspector.facts", (ImVec2{p0.x, p0.y + cs.y}),
                            (ImVec2{p0.x + cs.x, p0.y + cs.y + info_h}));
        const float hist_w =
            mode ? std::clamp(cs.x - 342 * m.scale, 0.f, 220 * m.scale) : std::min(260.f * m.scale, cs.x * .3f);
        const float row = m.row_h * .8f;
        float y = y0 + m.space_m;
        const float lx = m.pad, vx = m.pad + (mode ? 74 : 96) * m.scale;
        auto label = [&](const char *s) {
            ImGui::SetCursorPos({lx, y + (row - ImGui::GetTextLineHeight()) * .5f});
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(t.dim), "%s", s);
            ImGui::SetCursorPos({vx, y + (row - ImGui::GetTextLineHeight()) * .5f});
        };
        label("Size");
        push_font_mono();
        ImGui::TextUnformatted(d.texts_ok ? d.size_text : "");
        pop_font();
        y += row;
        if (!mode)
        {
            label("Mips");
            RSR_TUT_TARGET_RECT("textureinspector.mips", (ImVec2{p0.x, ImGui::GetWindowPos().y + y}),
                                (ImVec2{p0.x + cs.x - hist_w, ImGui::GetWindowPos().y + y + row}));
            if (d.texts_ok)
            {
                ImGui::SetCursorPosY(y + (row - m.chip_h) * .5f);
                for (int i = 0; i < d.mip_label_count; ++i)
                {
                    ImGui::PushID(i);
                    if (chip(d.mip_labels[i], i == d.mip ? Tone::Accent : Tone::Neutral, false,
                             L.info.generated_mips ? "Box filtered view of the source" : nullptr))
                    {
                        d.mip = i;
                        d.fit = true;
                    }
                    RSR_TUT_CONTROL_N("textureinspector.mip.", d.mip_labels[i]);
                    ImGui::PopID();
                    if (i + 1 < d.mip_label_count)
                    {
                        ImGui::SameLine(0, 4);
                        if (ImGui::GetCursorPosX() > cs.x - hist_w - m.space_xl - 40)
                        {
                            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(t.faint), "+%d",
                                               d.mip_label_count - i - 1);
                            break;
                        }
                    }
                }
            }
            y += row;
            label("Source");
            {
                const float maxw = cs.x - hist_w - vx - m.space_xl;
                ImGui::PushClipRect(ImGui::GetCursorScreenPos(),
                                    {ImGui::GetCursorScreenPos().x + maxw, ImGui::GetCursorScreenPos().y + row}, true);
                ImGui::TextUnformatted(d.texts_ok ? d.source_text : "");
                ImGui::SameLine(0, m.space_l);
                ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(t.dim), "%s", d.texts_ok ? d.file_text : "");
                ImGui::PopClipRect();
            }
            if (ImGui::IsItemHovered() && d.texts_ok)
                ImGui::SetTooltip("%s", d.source_text);
            y += row;
        }
        if (v.placement)
        {
            label("Atlas UV");
            push_font_mono();
            const auto &pl = *v.placement;
            ImGui::Text(mode ? "%.3f %.3f %.3f %.3f" : "%.3f %.3f %.3f %.3f    pad %d  extrude %d", pl.uv[0], pl.uv[1],
                        pl.uv[2], pl.uv[3], pl.padding, pl.extrude);
            if (mode && ImGui::IsItemHovered())
                ImGui::SetTooltip("Padding %d, extrusion %d", pl.padding, pl.extrude);
            pop_font();
            y += row;
        }
        label("Pixel");
        if (pixel[0])
        {
            push_font_mono();
            ImGui::TextUnformatted(pixel);
            pop_font();
        }
        else
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(t.faint), "%s", "Hover the image");
        if (L.hist_ok && hist_w > 0)
        {
            const int ch = d.channel == 0 ? 4 : d.channel - 1;
            const ImU32 colors[5] = {tone_color(Tone::Err), tone_color(Tone::Ok), t.accent, t.dim, t.dim};
            const ImVec2 hmn(p0.x + cs.x - hist_w - m.pad, p0.y + cs.y + m.space_m),
                hmx(p0.x + cs.x - m.pad, p0.y + cs.y + info_h - m.space_m);
            const float bw = (hmx.x - hmn.x) / float(kBins);
            const ImU32 col = (colors[mode && ch == 4 ? 0 : ch] & 0x00ffffffu) | 0xb0000000u;
            for (int b = 0; b < kBins; ++b)
            {
                const float hh = std::max(1.f, (mode ? std::sqrt(L.hist[ch][b]) : L.hist[ch][b]) * (hmx.y - hmn.y));
                dl->AddRectFilled({hmn.x + float(b) * bw, hmx.y - hh},
                                  {hmn.x + float(b + 1) * bw - (mode ? 0 : 1), hmx.y}, col);
            }
        }
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::PopID();
    return result;
}

int texture_inspector(const char *id, const TextureView &v, ImVec2 size, const InspectorOptions &opt)
{
    return inspector(id, v, size, opt, false);
}
void atlas_inspector(const TextureView &view, ImVec2 size, int &mode, float initialZoom)
{
    inspector("atlas-inspector", view, size, {}, false, &mode, initialZoom);
}
int packing_texture_inspector(const TextureView &view)
{
    return inspector("pk-texture", view, {0, 0}, {}, true);
}

/* ================= headless self-test ================= */
namespace
{
void need(bool ok, const char *why)
{
    if (!ok)
        throw Error(std::string("ui-thumbnails self-test: ") + why);
}
std::uint16_t rgb565(int r, int g, int b)
{
    return std::uint16_t(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}
// DX10 BC1 DDS with a full mip chain: rings and a gradient so mips, sampling and the grid are visible.
std::vector<std::uint8_t> make_bc1(unsigned size)
{
    unsigned mips = 0;
    for (unsigned s = size; s >= 1; s >>= 1)
    {
        ++mips;
        if (s == 1)
            break;
    }
    std::vector<std::uint8_t> out(148, 0);
    auto put = [&](std::size_t at, std::uint32_t v) {
        for (int i = 0; i < 4; ++i)
            out[at + i] = std::uint8_t(v >> (i * 8));
    };
    put(0, 0x20534444);
    put(4, 124);
    put(8, 0x000A1007);
    put(12, size);
    put(16, size);
    put(20, size * size / 2);
    put(28, mips);
    put(76, 32);
    put(80, 4);
    put(84, 0x30315844);
    put(108, 0x401008);
    put(128, 71);
    put(132, 3);
    put(140, 1);
    for (unsigned m = 0; m < mips; ++m)
    {
        const unsigned s = std::max(1u, size >> m), blocks = std::max(1u, (s + 3) / 4);
        for (unsigned by = 0; by < blocks; ++by)
            for (unsigned bx = 0; bx < blocks; ++bx)
            {
                const float u = (float(bx) + .5f) / float(blocks) - .5f, v = (float(by) + .5f) / float(blocks) - .5f;
                const float r = std::sqrt(u * u + v * v);
                const int ring = int(r * 16) & 1;
                const int R = int(255 * (.5f + u)), G = int(120 + 100 * ring), B = int(255 * (.5f + v));
                const std::uint16_t c0 = rgb565(std::clamp(R, 0, 255), std::clamp(G, 0, 255), std::clamp(B, 0, 255)),
                                    c1 = rgb565(std::clamp(R / 3, 0, 255), std::clamp(G / 3, 0, 255),
                                                std::clamp(B / 3, 0, 255));
                const std::uint16_t a = std::max(c0, c1), b = std::min(c0, c1);
                std::uint32_t idx = 0;
                for (int p = 0; p < 16; ++p)
                {
                    const int x = p & 3, y = p >> 2;
                    idx |= std::uint32_t(((x + y) & 3) == 0 ? 1 : 0) << (p * 2);
                }
                out.push_back(std::uint8_t(a));
                out.push_back(std::uint8_t(a >> 8));
                out.push_back(std::uint8_t(b));
                out.push_back(std::uint8_t(b >> 8));
                for (int i = 0; i < 4; ++i)
                    out.push_back(std::uint8_t(idx >> (i * 8)));
            }
    }
    return out;
}
RgbaImage make_rgba(unsigned w, unsigned h, int variant)
{
    RgbaImage img;
    img.width = w;
    img.height = h;
    img.rgba.resize(std::size_t(w) * h * 4);
    for (unsigned y = 0; y < h; ++y)
        for (unsigned x = 0; x < w; ++x)
        {
            std::uint8_t *p = &img.rgba[(std::size_t(y) * w + x) * 4];
            const float u = float(x) / float(w) - .5f, v = float(y) / float(h) - .5f;
            const float r = std::sqrt(u * u + v * v);
            const float core = std::clamp(1 - r * 4.f, 0.f, 1.f), glow = std::clamp(1 - r * 2.2f, 0.f, 1.f);
            const float k = float(variant % 8) / 8.f;
            p[0] = std::uint8_t(std::clamp(255 * (glow * .9f + core), 0.f, 255.f));
            p[1] = std::uint8_t(std::clamp(255 * (glow * (.35f + .3f * k) + core), 0.f, 255.f));
            p[2] = std::uint8_t(std::clamp(255 * (glow * .08f + core * .85f), 0.f, 255.f));
            p[3] = std::uint8_t(std::clamp(255 * glow * 1.4f, 0.f, 255.f));
        }
    return img;
}
RgbaImage sphere(unsigned side, float hue)
{
    RgbaImage img;
    img.width = img.height = side;
    img.rgba.assign(std::size_t(side) * side * 4, 0);
    const float cr = .5f + .5f * std::cos(hue), cg = .5f + .5f * std::cos(hue - 2.1f),
                cb = .5f + .5f * std::cos(hue + 2.1f);
    for (unsigned y = 0; y < side; ++y)
        for (unsigned x = 0; x < side; ++x)
        {
            const float u = (float(x) + .5f) / float(side) * 2 - 1, v = (float(y) + .5f) / float(side) * 2 - 1;
            const float rr = u * u + v * v;
            if (rr > .9f)
                continue;
            const float z = std::sqrt(.9f - rr);
            const float nl = std::max(0.f, (-.5f * u - .6f * v + .62f * z) / std::sqrt(.9f));
            const float spec = std::pow(std::max(0.f, nl), 24.f);
            std::uint8_t *p = &img.rgba[(std::size_t(y) * side + x) * 4];
            p[0] = std::uint8_t(std::clamp(255 * (cr * (.12f + .8f * nl) + spec * .6f), 0.f, 255.f));
            p[1] = std::uint8_t(std::clamp(255 * (cg * (.12f + .8f * nl) + spec * .6f), 0.f, 255.f));
            p[2] = std::uint8_t(std::clamp(255 * (cb * (.12f + .8f * nl) + spec * .6f), 0.f, 255.f));
            p[3] = 255;
        }
    return img;
}
struct Gpu
{
    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> ctx;
    ComPtr<ID3D11Texture2D> rt, staging;
    ComPtr<ID3D11RenderTargetView> rtv;
};
void draw_frame(Gpu &g)
{
    const float clear[4] = {13 / 255.f, 14 / 255.f, 16 / 255.f, 1};
    auto *r = g.rtv.Get();
    g.ctx->OMSetRenderTargets(1, &r, nullptr);
    g.ctx->ClearRenderTargetView(r, clear);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
}
std::vector<std::uint8_t> render_frame(Gpu &g, int w, int h)
{
    g.ctx->CopyResource(g.staging.Get(), g.rt.Get());
    D3D11_MAPPED_SUBRESOURCE m{};
    need(SUCCEEDED(g.ctx->Map(g.staging.Get(), 0, D3D11_MAP_READ, 0, &m)), "readback");
    std::vector<std::uint8_t> out(std::size_t(w) * h * 4);
    for (int y = 0; y < h; ++y)
        std::memcpy(&out[std::size_t(y) * w * 4],
                    static_cast<const std::uint8_t *>(m.pData) + std::size_t(y) * m.RowPitch, std::size_t(w) * 4);
    g.ctx->Unmap(g.staging.Get(), 0);
    for (std::size_t i = 3; i < out.size(); i += 4)
        out[i] = 255;
    return out;
}
}

void test_ui_thumbnails(const char *png_path)
{
    const int W = 1920, H = 1080;
    Gpu g;
    const D3D_FEATURE_LEVEL want[] = {D3D_FEATURE_LEVEL_11_0};
    need(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, want, 1, D3D11_SDK_VERSION, &g.dev,
                                     nullptr, &g.ctx)),
         "GPU device");
    D3D11_TEXTURE2D_DESC td{};
    td.Width = W;
    td.Height = H;
    td.MipLevels = td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET;
    need(SUCCEEDED(g.dev->CreateTexture2D(&td, nullptr, &g.rt)) &&
             SUCCEEDED(g.dev->CreateRenderTargetView(g.rt.Get(), nullptr, &g.rtv)),
         "render target");
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    need(SUCCEEDED(g.dev->CreateTexture2D(&td, nullptr, &g.staging)), "staging");

    /* Built before anything can throw, so a failed step still restores the caller's ImGui context. */
    struct Cleanup
    {
        ImGuiContext *p; /* the caller's context, captured before CreateContext can make the new one current */
        ImGuiContext *c;
        bool backend = false;
        std::filesystem::path tmp;
        ~Cleanup()
        {
            texture_inspector_release_all();
            thumbnails_shutdown();
            if (backend)
                ImGui_ImplDX11_Shutdown();
            ImGui::DestroyContext(c);
            ImGui::SetCurrentContext(p);
            std::error_code ec;
            if (!tmp.empty())
                std::filesystem::remove_all(tmp, ec);
        }
    };
    Cleanup cleanup{ImGui::GetCurrentContext(), ImGui::CreateContext()};
    ImGui::SetCurrentContext(cleanup.c);
    auto &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.DisplaySize = {float(W), float(H)};
    io.DeltaTime = 1.f / 60;
    load_fonts();
    auto &style = ImGui::GetStyle();
    studio_palette(style.Colors);
    apply_style_metrics(style);
    cleanup.backend = ImGui_ImplDX11_Init(g.dev.Get(), g.ctx.Get());
    need(cleanup.backend, "imgui dx11");
    thumbnails_shutdown();
    thumbnails_attach(g.dev.Get(), g.ctx.Get());
    const auto budget = thumbnail_stats().budget;
    need(budget.workers >= 1 && budget.gpu_bytes >= 32ull << 20 && budget.cpu_bytes >= 32ull << 20, "budgets");

    /* sources */
    const auto bc1 = std::make_shared<const std::vector<std::uint8_t>>(make_bc1(512));
    const auto glow = std::make_shared<const RgbaImage>(make_rgba(256, 256, 3));
    const auto glow_dds = std::make_shared<const std::vector<std::uint8_t>>(atlas_dds(256, 256, glow->rgba, true));
    const auto prev = std::make_shared<const RgbaImage>(make_rgba(256, 256, 7));
    /* Planes decoded together (TextureBatchDecoder) are the mips decoded 1 by 1 (decode_texture_mip): every mip of the
       BC1 chain as BC1, BC1 sRGB and BC4 (its tail mips are padded blocks) and an sRGB RGBA8 picture. Shared targets
       of 3 sizes, so the planes take several shelves, several targets and, when a plane is larger than the target, a
       target of their own. */
    {
        struct Mip
        {
            ThumbSource source;
            unsigned mip;
        };
        std::vector<Mip> mips;
        for (int repeat = 0; repeat < 4; ++repeat)
        {
            for (const std::uint32_t format : {71u, 72u, 80u})
            {
                const auto bytes = std::make_shared<std::vector<std::uint8_t>>(*bc1);
                std::memcpy(bytes->data() + 128, &format, 4);
                ThumbSource source;
                source.dds = bytes;
                const unsigned count = texture_source_info(source).mips;
                for (unsigned mip = 0; mip < count; ++mip)
                    mips.push_back({source, mip});
            }
            ThumbSource source;
            source.dds = glow_dds;
            mips.push_back({source, 0u});
        }
        std::vector<TexturePlane> planes;
        std::vector<RgbaImage> alone;
        {
            const TextureDecodeSession session;
            for (const auto &m : mips)
            {
                planes.push_back(texture_mip_plane(m.source, m.mip));
                alone.push_back(decode_texture_mip(m.source, m.mip));
            }
        }
        for (const unsigned side : {0u, 600u, 300u})
        {
            TextureBatchDecoder together(side);
            const auto decoded = together.decode(planes);
            need(decoded.size() == planes.size(), "batch decode count");
            for (std::size_t i = 0; i < planes.size(); ++i)
                need(decoded[i].problem.empty() && decoded[i].image.width == alone[i].width &&
                         decoded[i].image.height == alone[i].height && decoded[i].image.rgba == alone[i].rgba,
                     "planes decoded together differ from planes decoded 1 by 1");
        }
        // Threads that decode at the same time share 1 graphics device and still each get their own picture.
        std::atomic<unsigned> wrong{0};
        const auto before = std::chrono::steady_clock::now();
        {
            std::vector<std::jthread> threads;
            for (unsigned t = 0; t < 8; ++t)
                threads.emplace_back([&, t] {
                    try
                    {
                        const TextureDecodeSession session;
                        for (std::size_t i = t; i < planes.size() * 8; ++i)
                            if (decode_texture_plane(planes[i % planes.size()]).rgba != alone[i % planes.size()].rgba)
                                ++wrong;
                    }
                    catch (const std::exception &)
                    {
                        ++wrong;
                    }
                });
        }
        need(!wrong, "planes decoded by several threads at once differ from planes decoded 1 by 1");
        std::printf("8 threads decoded %zu planes in %lld ms\n", planes.size() * 64,
                    static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                               std::chrono::steady_clock::now() - before)
                                               .count()));
    }
    cleanup.tmp = new_scratch_folder("rut-uthumb-selftest");
    const std::filesystem::path tmp = cleanup.tmp / "thumbnail.png";
    {
        auto png = encode_texture_png(glow->width, glow->height, glow->rgba);
        write_bytes(tmp, png);
    }
    std::vector<float> wave(4096);
    for (std::size_t i = 0; i < wave.size(); ++i)
        wave[i] = std::sin(float(i) * .07f) * std::exp(-float(i) / 1500.f) * .9f;
    struct Item
    {
        const char *caption;
        ThumbKey key;
        ThumbSource src;
        bool expect_fail = false;
    };
    std::vector<Item> items;
    items.push_back(
        {"bc1_rings.dds", thumb_key("selftest/bc1"), ThumbSource{bc1, {}, {}, {}, "selftest/bc1_rings.dds"}});
    items.push_back(
        {"flash_a.dds", thumb_key("selftest/glow_dds"), ThumbSource{glow_dds, {}, {}, {}, "selftest/flash_a.dds"}});
    items.push_back({"flash_a.png", thumb_key_file(tmp), ThumbSource{{}, tmp, {}, {}, ""}});
    items.push_back({"flash_b", thumb_key("selftest/prev"), ThumbSource{{}, {}, prev, {}, ""}});
    items.push_back({"impact.wav", thumb_key("selftest/wave"),
                     ThumbSource{{},
                                 {},
                                 {},
                                 [wave](unsigned s) {
                                     return render_waveform(wave, s ? s : 256, s ? s / 2 : 128,
                                                            IM_COL32(76, 141, 255, 255));
                                 },
                                 ""}});
    items.push_back({"missing.png", thumb_key("selftest/missing"),
                     ThumbSource{{}, std::filesystem::path("Z:/definitely/missing.png"), {}, {}, ""}, true});
    static const char *const balls[] = {"r97_body",   "r97_scope",  "r97_mag",    "wraith_skin", "wraith_hair",
                                        "rock_cliff", "sand_dune",  "metal_rust", "glass_win",   "neon_sign",
                                        "foliage_a",  "water_lake", "crate_wood", "concrete"};
    for (int i = 0; i < int(std::size(balls)); ++i)
    {
        const float hue = float(i) * .45f;
        items.push_back({balls[i], thumb_key(std::string("selftest/ball/") + balls[i]),
                         ThumbSource{{}, {}, {}, [hue](unsigned s) { return sphere(s ? s : 256, hue); }, ""}});
    }

    auto frame = [&](auto &&body_fn) {
        ImGui_ImplDX11_NewFrame();
        kit_begin_frame();
        ImGui::NewFrame();
        body_fn();
        ImGui::Render();
        draw_frame(g);
    };

    /* 1: LRU eviction under a tiny GPU budget (64 small slots), stale requests cancelled */
    thumbnails_set_budget(4ull << 20, 0, 0);
    unsigned max_uploads = 0;
    for (int batch = 0; batch < 2; ++batch)
    {
        bool all = false;
        for (int f = 0; f < 600 && !all; ++f)
        {
            frame([&] {
                ImGui::Begin("evict");
                all = true;
                for (int i = 0; i < 48; ++i)
                {
                    const int n = batch * 48 + i;
                    const float hue = float(n) * .1f;
                    auto r = thumbnail(thumb_key("selftest/evict", std::uint64_t(n)), [&] {
                        ThumbSource s;
                        s.render = [hue](unsigned side) {
                            return sphere(side, hue);
                        };
                        return s;
                    });
                    all &= r.ready;
                }
                ImGui::End();
            });
            max_uploads = std::max(max_uploads, thumbnail_stats().uploads_last_frame);
            if (!all)
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        need(all, "eviction batch did not become resident");
    }
    {
        auto s = thumbnail_stats();
        need(s.resident <= 64, "LRU exceeded the GPU budget");
        need(max_uploads <= 8, "upload budget exceeded");
    }
    thumbnails_set_budget(0, 0, 0);

    /* 2: gallery with thumbnails and the inspector */
    TextureView compare;
    compare.key = thumb_key("selftest/prev");
    compare.source.rgba = prev;
    compare.name = "flash_b";
    TexturePlacement placement;
    placement.uv[0] = .25f;
    placement.uv[1] = .25f;
    placement.uv[2] = .5f;
    placement.uv[3] = .5f;
    placement.padding = 4;
    placement.extrude = 2;
    TextureView view;
    view.key = thumb_key("selftest/bc1");
    view.source.dds = bc1;
    view.source.label = "selftest/bc1_rings.dds";
    view.name = "bc1_rings";
    TextureView view2;
    view2.key = thumb_key("selftest/glow_dds");
    view2.source.dds = glow_dds;
    view2.source.label = "texture/atlases/muzzle_sheet.rpak  flash_a_05";
    view2.name = "flash_a_05";
    view2.compare = &compare;
    view2.compare_label = "Previous revision";
    view2.placement = &placement;
    int selected = 0;
    auto gallery = [&](bool zoomed) {
        const auto &m = met();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
        ImGui::Begin("uthumb gallery", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
        ImGui::PopStyleVar();
        ImGui::PushStyleColor(ImGuiCol_ChildBg, tok().panel);
        ImGui::BeginChild("left", {470 * m.scale, 0}, ImGuiChildFlags_AlwaysUseWindowPadding);
        section_title("THUMBNAILS", int(items.size()));
        const float card = 96 * m.scale;
        int col = 0;
        for (std::size_t i = 0; i < items.size(); ++i)
        {
            auto &it = items[i];
            ThumbCard c;
            c.caption = it.caption;
            c.icon = Icon::Image;
            c.selected = int(i) == selected;
            auto r = thumbnail(it.key, [&] { return it.src; });
            apply_thumb(c, r);
            if (r.failed)
                c.tone = Tone::Err;
            ImGui::PushID(int(i));
            if (thumb_card("c", c, {card, card + 22 * m.scale}))
                selected = int(i);
            ImGui::PopID();
            if (++col < 4)
                ImGui::SameLine();
            else
                col = 0;
        }
        if (col)
            ImGui::NewLine();
        section_title("ROWS");
        for (int i = 0; i < 3; ++i)
        {
            auto &it = items[std::size_t(i)];
            ThumbRow row;
            row.title = it.caption;
            row.subtitle = i == 0 ? "Texture  BC1" : i == 1 ? "Texture  RGBA8" : "Image  PNG";
            row.icon = Icon::Texture;
            row.status_dot_only = true;
            apply_thumb(row, thumbnail(it.key, [&] { return it.src; }));
            ImGui::PushID(100 + i);
            thumb_row("r", row);
            ImGui::PopID();
        }
        ImGui::EndChild();
        ImGui::PopStyleColor();
        ImGui::SameLine(0, 1);
        ImGui::BeginChild("right", {0, 0});
        const float half = (ImGui::GetContentRegionAvail().x - 1) * .5f;
        texture_inspector("insp_a", view, {zoomed ? 0.f : half, 0});
        if (!zoomed)
        {
            ImGui::SameLine(0, 1);
            texture_inspector("insp_b", view2, {0, 0});
        }
        ImGui::EndChild();
        ImGui::End();
    };
    /* drive the second inspector into side-by-side compare */
    bool ready = false;
    std::vector<std::uint8_t> shot;
    for (int f = 0; f < 1500 && !ready; ++f)
    {
        frame([&] { gallery(false); });
        ready = true;
        for (auto &it : items)
        {
            auto r = thumbnail_cached(it.key);
            ready &= it.expect_fail ? r.failed : r.ready;
        }
        int shown = 0;
        for (auto &d : g_docs)
            if (d.id && d.layer[0].srv && d.layer[0].hist_ok && (!d.layer[1].sh || d.layer[1].srv || d.compare == 0))
                ++shown;
        ready &= shown >= 2;
        for (auto &d : g_docs)
            if (d.id && d.layer[1].sh)
                d.compare = 1;
        if (!ready)
            std::this_thread::sleep_for(std::chrono::milliseconds(3));
    }
    need(ready, "thumbnails or inspectors did not finish");
    for (int f = 0; f < 40; ++f)
    {
        frame([&] { gallery(false); });
        bool cmp = true;
        for (auto &d : g_docs)
            if (d.id && d.layer[1].sh)
                cmp &= bool(d.layer[1].srv);
        if (cmp && f > 4)
            break;
        std::this_thread::sleep_for(std::chrono::milliseconds(3));
    }
    /* hover a pixel in the first inspector for the readout */
    io.AddMousePosEvent(470.f * met().scale + 330, 420);
    frame([&] { gallery(false); });
    frame([&] { gallery(false); });
    /* steady state: a cached hit is cheap */
    {
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < 20000; ++i)
            (void)thumbnail_cached(items[std::size_t(i % items.size())].key);
        const double us =
            std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count() / 20000;
        need(us < 20, "cached lookup too slow");
        std::printf("{\"cached_lookup_us\":%.3f}\n", us);
    }
    shot = render_frame(g, W, H);
    if (png_path && *png_path)
        write_bytes(std::filesystem::path(png_path), encode_texture_png(W, H, shot));

    /* 3: zoomed single inspector: 1200 percent, pixel grid, alpha channel solo */
    for (auto &d : g_docs)
        if (d.id && d.layer[0].key == view.key)
        {
            d.fit = false;
            d.zoom = 12;
            d.pan = {-900, -650};
        }
    io.AddMousePosEvent(470.f * met().scale + 700, 480);
    for (int f = 0; f < 200; ++f)
    {
        frame([&] { gallery(true); });
        bool ok = false;
        for (auto &d : g_docs)
            if (d.id && d.layer[0].key == view.key && d.layer[0].srv &&
                d.layer[0].shown == variant_code(d.mip, d.channel, d.alpha, d.invert))
                ok = true;
        if (ok && f > 3)
            break;
        std::this_thread::sleep_for(std::chrono::milliseconds(3));
    }
    if (png_path && *png_path)
    {
        auto zp = std::filesystem::path(png_path);
        zp.replace_filename(zp.stem().string() + "_zoom.png");
        shot = render_frame(g, W, H);
        write_bytes(zp, encode_texture_png(W, H, shot));
    }
    auto s = thumbnail_stats();
    std::printf(
        "{\"resident\":%u,\"failed\":%u,\"gpu_budget_mb\":%llu,\"cpu_budget_mb\":%llu,\"workers\":%u,"
        "\"vram_mb\":%llu,\"ram_mb\":%llu,\"max_uploads_per_frame\":%u}\n",
        s.resident, s.failed, (unsigned long long)(s.budget.gpu_bytes >> 20),
        (unsigned long long)(s.budget.cpu_bytes >> 20), s.budget.workers,
        (unsigned long long)(s.budget.vram_total >> 20), (unsigned long long)(s.budget.ram_total >> 20), max_uploads);
}
}
