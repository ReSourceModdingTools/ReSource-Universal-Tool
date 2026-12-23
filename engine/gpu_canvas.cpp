#include "formats/gpu_canvas.hpp"
#include "engine/shader_compile_cache.hpp"
#include "foundation/core.hpp"
#include "engine/texture_gpu.hpp"
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <array>
#include <cmath>
#include <cstring>
#include <optional>
namespace rsr
{
namespace
{
using Microsoft::WRL::ComPtr;
void canvas_check(HRESULT result, const char *operation)
{
    if (FAILED(result))
        throw Error(std::string(operation) + " (HRESULT " + std::to_string(unsigned(result)) + ")");
}
constexpr char canvas_shader[] = R"HLSL(
Texture2DArray sourceTexture:register(t0);
Texture3D sourceVolume:register(t1);
SamplerState sourceSampler:register(s0);
cbuffer Display:register(b0){float4 background;float4 options;};
struct Vertex{float4 position:SV_POSITION;float2 uv:TEXCOORD;};
Vertex vs(uint id:SV_VertexID)
{
    Vertex o;
    o.uv=float2(id==2?2:0,id==1?2:0);
    o.position=float4(o.uv.x*2-1,1-o.uv.y*2,0,1);
    return o;
}
float4 ps(Vertex i):SV_Target
{
    float4 color=options.y>.5?sourceVolume.SampleLevel(sourceSampler,float3(i.uv,options.z),0)
                             :sourceTexture.SampleLevel(sourceSampler,float3(i.uv,0),0);
    if(options.x>.5)
        color.rgb=lerp(12.92*color.rgb,1.055*pow(max(color.rgb,0),1.0/2.4)-.055,step(.0031308,color.rgb));
    color.a=options.w>.5?(options.w>1.5?1-color.a:1):color.a;
    float cell=fmod(floor(i.position.x/12)+floor(i.position.y/12),2);
    float3 base=saturate(background.rgb+(background.a>.5?(cell<.5?.04:-.04):0));
    return float4(lerp(base,color.rgb,saturate(color.a)),1);
}
)HLSL";
// Legacy DDS gains a DX10 header; a DDS that already has one needs no copy (nullopt).
std::optional<Bytes> normalized_dds(std::span<const std::uint8_t> bytes)
{
    View v{bytes};
    v.require(0, 128);
    if (v.u32(0) != 0x20534444 || v.u32(4) != 124 || v.u32(76) != 32)
        throw Error("Invalid DDS header");
    const bool cube = (v.u32(112) & 0x200) != 0, volume = (v.u32(112) & 0x200000) != 0 || v.u32(24) > 1;
    if (cube && volume)
        throw Error("DDS cannot be cube and volume");
    if (cube && ((v.u32(112) & 0xfe00) != 0xfe00 || v.u32(12) != v.u32(16)))
        throw Error("Legacy DDS cube requires all six square faces");
    if ((v.u32(80) & 4) && v.u32(84) == 0x30315844)
        return std::nullopt;
    unsigned format = 0;
    if (v.u32(80) & 4)
        switch (v.u32(84))
        {
        case 0x31545844:
            format = 71;
            break;
        case 0x33545844:
            format = 74;
            break;
        case 0x35545844:
            format = 77;
            break;
        case 0x31495441:
        case 0x55344342:
            format = 80;
            break;
        case 0x32495441:
        case 0x55354342:
            format = 83;
            break;
        }
    else if ((v.u32(80) & 0x40) && v.u32(88) == 32 && v.u32(96) == 0xff00 && v.u32(104) == 0xff000000)
    {
        if (v.u32(92) == 0xff && v.u32(100) == 0xff0000)
            format = 28;
        else if (v.u32(92) == 0xff0000 && v.u32(100) == 0xff)
            format = 87;
    }
    if (!format)
        throw Error("Unsupported legacy DDS format");
    Bytes out(bytes.size() + 20);
    std::copy_n(bytes.begin(), 128, out.begin());
    std::copy(bytes.begin() + 128, bytes.end(), out.begin() + 148);
    auto put = [&](size_t at, unsigned n) {
        for (unsigned i = 0; i < 4; ++i)
            out[at + i] = std::uint8_t(n >> (8 * i));
    };
    put(80, 4);
    put(84, 0x30315844);
    put(128, format);
    put(132, volume ? 4 : 3);
    put(136, cube ? 4 : 0);
    put(140, 1);
    return out;
}
}
class TextureCanvas::Impl
{
  public:
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11Texture2D> output;
    ComPtr<ID3D11RenderTargetView> target;
    ComPtr<ID3D11ShaderResourceView> outputView, full, selected;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11RasterizerState> raster;
    ComPtr<ID3D11Buffer> constants;
    ComPtr<ID3D11DepthStencilState> noDepth;
    TextureViewSelection info;
    unsigned cw = 0, ch = 0;
    float scale = 1;
    bool srgb = false;
    float alpha_mode = 0;
    float bg[4]{.075f, .08f, .1f, 1};
    Impl(ID3D11Device *d, ID3D11DeviceContext *c) : device(d), context(c)
    {
        if (!d || !c)
            throw Error("Texture canvas requires shared D3D11 device/context");
        ComPtr<ID3D11Device> owner;
        c->GetDevice(&owner);
        if (owner.Get() != d)
            throw Error("Texture canvas device/context mismatch");
        ComPtr<ID3DBlob> v, p, error;
        canvas_check(rsr::compile_shader_cached(canvas_shader, sizeof(canvas_shader) - 1, "ReSource texture canvas",
                                                nullptr, nullptr, "vs", "vs_4_0", D3DCOMPILE_ENABLE_STRICTNESS, 0, &v,
                                                &error),
                     "Texture canvas vertex shader");
        canvas_check(rsr::compile_shader_cached(canvas_shader, sizeof(canvas_shader) - 1, "ReSource texture canvas",
                                                nullptr, nullptr, "ps", "ps_4_0", D3DCOMPILE_ENABLE_STRICTNESS, 0, &p,
                                                &error),
                     "Texture canvas pixel shader");
        canvas_check(d->CreateVertexShader(v->GetBufferPointer(), v->GetBufferSize(), nullptr, &vs),
                     "Texture canvas vertex shader creation");
        canvas_check(d->CreatePixelShader(p->GetBufferPointer(), p->GetBufferSize(), nullptr, &ps),
                     "Texture canvas pixel shader creation");
        D3D11_SAMPLER_DESC sm{};
        sm.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sm.AddressU = sm.AddressV = sm.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sm.MaxLOD = D3D11_FLOAT32_MAX;
        canvas_check(d->CreateSamplerState(&sm, &sampler), "Texture canvas sampler");
        D3D11_RASTERIZER_DESC rs{};
        rs.FillMode = D3D11_FILL_SOLID;
        rs.CullMode = D3D11_CULL_NONE;
        rs.DepthClipEnable = TRUE;
        canvas_check(d->CreateRasterizerState(&rs, &raster), "Texture canvas rasterizer");
        D3D11_BUFFER_DESC cb{};
        cb.ByteWidth = 32;
        cb.Usage = D3D11_USAGE_DEFAULT;
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        canvas_check(d->CreateBuffer(&cb, nullptr, &constants), "Texture canvas constants");
        D3D11_DEPTH_STENCIL_DESC ds{};
        canvas_check(d->CreateDepthStencilState(&ds, &noDepth), "Texture canvas depth state");
    }
    void resize(unsigned w, unsigned h)
    {
        const auto limit = gpu_texture_limits(device.Get()).dimension_2d;
        if (!w || !h || w > limit || h > limit)
            throw Error("Texture canvas dimensions exceed the device texture limit");
        if (cw == w && ch == h)
            return;
        ID3D11ShaderResourceView *empty = nullptr;
        context->PSSetShaderResources(0, 1, &empty);
        context->OMSetRenderTargets(0, nullptr, nullptr);
        outputView.Reset();
        target.Reset();
        output.Reset();
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = w;
        desc.Height = h;
        desc.MipLevels = desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        canvas_check(device->CreateTexture2D(&desc, nullptr, &output), "Texture canvas output");
        canvas_check(device->CreateRenderTargetView(output.Get(), nullptr, &target), "Texture canvas target");
        canvas_check(device->CreateShaderResourceView(output.Get(), nullptr, &outputView),
                     "Texture canvas output image");
        cw = w;
        ch = h;
    }
};
TextureCanvas::TextureCanvas(ID3D11Device *d, ID3D11DeviceContext *c) : impl_(std::make_unique<Impl>(d, c)) {}
TextureCanvas::~TextureCanvas() = default;
void TextureCanvas::set(std::span<const std::uint8_t> bytes)
{
    const auto converted = normalized_dds(bytes);
    const std::span<const std::uint8_t> normalized = converted ? std::span<const std::uint8_t>(*converted) : bytes;
    const View v{normalized};
    auto next = upload_dds(impl_->device.Get(), normalized, true);
    auto selected = texture_subresource_view(impl_->device.Get(), next.GetSRV(), 0, 0);
    auto &s = *impl_;
    s.full = std::move(next.view);
    s.selected = std::move(selected);
    // volumes select depth slices, matching select()
    const unsigned layers = next.volume ? std::max(1u, next.depth) : next.slices;
    s.info = {next.width, next.height, layers, std::max(1u, v.u32(28)), 0, 0, next.cube, next.volume, next.depth};
    s.srgb = next.format == DXGI_FORMAT_BC1_UNORM_SRGB || next.format == DXGI_FORMAT_BC2_UNORM_SRGB ||
             next.format == DXGI_FORMAT_BC3_UNORM_SRGB || next.format == DXGI_FORMAT_BC7_UNORM_SRGB ||
             next.format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || next.format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    s.scale = 1;
}
void TextureCanvas::clear()
{
    impl_->selected.Reset();
    impl_->full.Reset();
    impl_->info = {};
    impl_->scale = 1;
}
void TextureCanvas::select(unsigned layer, unsigned mip)
{
    auto next = texture_subresource_view(impl_->device.Get(), impl_->full.Get(), layer, mip);
    impl_->selected = std::move(next);
    impl_->info.layer = layer;
    impl_->info.mip = mip;
    if (impl_->info.volume)
        impl_->info.layers = std::max(1u, impl_->info.depth >> mip);
}
TextureViewSelection TextureCanvas::selection() const
{
    return impl_->info;
}
void TextureCanvas::background(COLORREF color)
{
    impl_->bg[0] = GetRValue(color) / 255.f;
    impl_->bg[1] = GetGValue(color) / 255.f;
    impl_->bg[2] = GetBValue(color) / 255.f;
}
void TextureCanvas::alpha(bool show, bool invert)
{
    impl_->alpha_mode = !show ? 1.f : invert ? 2.f : 0.f;
}
void TextureCanvas::checkerboard(bool show)
{
    impl_->bg[3] = show ? 1.f : 0.f;
}
void TextureCanvas::zoom(float factor)
{
    if (!std::isfinite(factor))
        throw Error("Invalid texture zoom");
    impl_->scale = std::clamp(factor, .125f, 8.f);
}
float TextureCanvas::zoom() const
{
    return impl_->scale;
}
ID3D11ShaderResourceView *TextureCanvas::render(unsigned width, unsigned height)
{
    auto &s = *impl_;
    s.resize(width, height);
    ID3D11ShaderResourceView *empty[2]{};
    s.context->PSSetShaderResources(0, 2, empty);
    auto *target = s.target.Get();
    s.context->OMSetRenderTargets(1, &target, nullptr);
    s.context->ClearRenderTargetView(target, s.bg);
    if (s.selected)
    {
        const float mw = float(std::max(1u, s.info.width >> s.info.mip)),
                    mh = float(std::max(1u, s.info.height >> s.info.mip));
        const float scale = std::min(width / mw, height / mh) * s.scale;
        D3D11_VIEWPORT viewport{(width - mw * scale) / 2, (height - mh * scale) / 2, mw * scale, mh * scale, 0, 1};
        s.context->RSSetViewports(1, &viewport);
        s.context->RSSetState(s.raster.Get());
        s.context->OMSetBlendState(nullptr, nullptr, 0xffffffff);
        s.context->OMSetDepthStencilState(s.noDepth.Get(), 0);
        const std::array<float, 8> params{s.bg[0],
                                          s.bg[1],
                                          s.bg[2],
                                          s.bg[3],
                                          s.srgb ? 1.f : 0.f,
                                          s.info.volume ? 1.f : 0.f,
                                          (s.info.layer + .5f) / std::max(1u, s.info.layers),
                                          s.alpha_mode};
        s.context->UpdateSubresource(s.constants.Get(), 0, nullptr, params.data(), 0, 0);
        s.context->IASetInputLayout(nullptr);
        s.context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        s.context->VSSetShader(s.vs.Get(), nullptr, 0);
        s.context->GSSetShader(nullptr, nullptr, 0);
        s.context->PSSetShader(s.ps.Get(), nullptr, 0);
        ID3D11ShaderResourceView *images[2] = {s.info.volume ? nullptr : s.selected.Get(),
                                               s.info.volume ? s.selected.Get() : nullptr};
        auto *sampler = s.sampler.Get();
        auto *constants = s.constants.Get();
        s.context->PSSetShaderResources(0, 2, images);
        s.context->PSSetSamplers(0, 1, &sampler);
        s.context->PSSetConstantBuffers(0, 1, &constants);
        s.context->Draw(3, 0);
    }
    s.context->PSSetShaderResources(0, 2, empty);
    s.context->OMSetRenderTargets(0, nullptr, nullptr);
    return s.outputView.Get();
}
}
