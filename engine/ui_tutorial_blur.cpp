// Tutorial focus blur. See foundation/ui_tutorial.hpp.
// A draw callback placed in the tutorial dim window copies what has been drawn so far (every window below the dim
// window), blurs a quarter-size copy and the dim window then draws that picture over everything outside the focused
// regions. Nothing behind it is rendered differently, and none of this exists while no tutorial runs: the callback is
// only queued by a live tutorial step, and the GPU objects are made on its first use.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <backends/imgui_impl_dx11.h>
#include <algorithm>
#include <cstring>
#include <vector>

namespace rsr::ui::tutorial::blur
{
namespace
{
using Microsoft::WRL::ComPtr;

struct Target
{
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11ShaderResourceView> view;
    ComPtr<ID3D11RenderTargetView> target;
};

struct Gpu
{
    ID3D11Device *device = nullptr; // identity only, not owned
    ComPtr<ID3D11VertexShader> vertex;
    ComPtr<ID3D11PixelShader> down, pass;
    ComPtr<ID3D11Buffer> constants;
    ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11RasterizerState> raster;
    ComPtr<ID3D11DepthStencilState> depth;
    ComPtr<ID3D11BlendState> blend;
    Target copy, a, b;
    UINT width = 0, height = 0;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    bool failed = false;
    bool filled = false;                   // a holds a blurred picture
    std::vector<ComPtr<IUnknown>> retired; // views still referenced by draw commands of the frame being rendered
};
Gpu &gpu()
{
    static Gpu g;
    return g;
}

constexpr char kShader[] = R"(
struct V { float4 p : SV_Position; float2 uv : TEXCOORD0; };
V vs(uint id : SV_VertexID)
{
    V o;
    o.uv = float2((id << 1) & 2, id & 2);
    o.p = float4(o.uv * float2(2, -2) + float2(-1, 1), 0, 1);
    return o;
}
Texture2D t : register(t0);
SamplerState s : register(s0);
cbuffer C : register(b0) { float2 texel; float2 dir; };
float4 down(V i) : SV_Target
{
    float3 c = t.Sample(s, i.uv + texel * float2(-1, -1)).rgb + t.Sample(s, i.uv + texel * float2(1, -1)).rgb +
               t.Sample(s, i.uv + texel * float2(-1, 1)).rgb + t.Sample(s, i.uv + texel * float2(1, 1)).rgb;
    return float4(c * 0.25, 1);
}
float4 pass(V i) : SV_Target
{
    float2 d = texel * dir;
    float3 c = t.Sample(s, i.uv).rgb * 0.2270270270;
    c += (t.Sample(s, i.uv + d * 1.3846153846).rgb + t.Sample(s, i.uv - d * 1.3846153846).rgb) * 0.3162162162;
    c += (t.Sample(s, i.uv + d * 3.2307692308).rgb + t.Sample(s, i.uv - d * 3.2307692308).rgb) * 0.0702702703;
    return float4(c, 1);
}
)";

bool compile(ID3D11Device *device, const char *entry, const char *profile, ComPtr<ID3DBlob> &code)
{
    (void)device;
    ComPtr<ID3DBlob> errors;
    return SUCCEEDED(D3DCompile(kShader, sizeof kShader - 1, "tutorial_blur", nullptr, nullptr, entry, profile,
                                D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors));
}

bool make_pipeline(ID3D11Device *device)
{
    auto &g = gpu();
    ComPtr<ID3DBlob> code;
    if (!compile(device, "vs", "vs_4_0", code) ||
        FAILED(device->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &g.vertex)))
        return false;
    if (!compile(device, "down", "ps_4_0", code) ||
        FAILED(device->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &g.down)))
        return false;
    if (!compile(device, "pass", "ps_4_0", code) ||
        FAILED(device->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &g.pass)))
        return false;
    D3D11_BUFFER_DESC buffer{};
    buffer.ByteWidth = 16;
    buffer.Usage = D3D11_USAGE_DEFAULT;
    buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SAMPLER_DESC sampler{};
    sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampler.MaxLOD = D3D11_FLOAT32_MAX;
    D3D11_RASTERIZER_DESC raster{};
    raster.FillMode = D3D11_FILL_SOLID;
    raster.CullMode = D3D11_CULL_NONE;
    raster.DepthClipEnable = TRUE;
    D3D11_DEPTH_STENCIL_DESC depth{};
    D3D11_BLEND_DESC blend{};
    blend.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    return SUCCEEDED(device->CreateBuffer(&buffer, nullptr, &g.constants)) &&
           SUCCEEDED(device->CreateSamplerState(&sampler, &g.sampler)) &&
           SUCCEEDED(device->CreateRasterizerState(&raster, &g.raster)) &&
           SUCCEEDED(device->CreateDepthStencilState(&depth, &g.depth)) &&
           SUCCEEDED(device->CreateBlendState(&blend, &g.blend));
}

bool make_target(ID3D11Device *device, UINT width, UINT height, DXGI_FORMAT format, bool renderable, Target &out)
{
    auto &g = gpu();
    if (out.view)
        g.retired.emplace_back(out.view);
    out = {};
    D3D11_TEXTURE2D_DESC d{};
    d.Width = width;
    d.Height = height;
    d.MipLevels = d.ArraySize = 1;
    d.Format = format;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE | (renderable ? D3D11_BIND_RENDER_TARGET : 0u);
    if (FAILED(device->CreateTexture2D(&d, nullptr, &out.texture)) ||
        FAILED(device->CreateShaderResourceView(out.texture.Get(), nullptr, &out.view)))
        return false;
    return !renderable || SUCCEEDED(device->CreateRenderTargetView(out.texture.Get(), nullptr, &out.target));
}

bool ensure(ID3D11Device *device, UINT width, UINT height, DXGI_FORMAT format)
{
    auto &g = gpu();
    if (g.failed)
        return false;
    if (g.device != device)
    {
        g = {};
        g.device = device;
        if (!make_pipeline(device))
        {
            g.failed = true;
            return false;
        }
    }
    if (g.width == width && g.height == height && g.format == format && g.a.view)
        return true;
    g.filled = false;
    g.width = width;
    g.height = height;
    g.format = format;
    const UINT w = std::max(1u, width / 4), h = std::max(1u, height / 4);
    if (!make_target(device, width, height, format, false, g.copy) || !make_target(device, w, h, format, true, g.a) ||
        !make_target(device, w, h, format, true, g.b))
    {
        g.failed = true;
        return false;
    }
    return true;
}

void run(ID3D11DeviceContext *context, ID3D11ShaderResourceView *source, ID3D11RenderTargetView *target,
         ID3D11PixelShader *shader, UINT width, UINT height, float texelX, float texelY, float dirX, float dirY)
{
    auto &g = gpu();
    ID3D11ShaderResourceView *none = nullptr;
    context->PSSetShaderResources(0, 1, &none);
    context->OMSetRenderTargets(1, &target, nullptr);
    const D3D11_VIEWPORT viewport{0, 0, float(width), float(height), 0, 1};
    context->RSSetViewports(1, &viewport);
    const float constants[4]{texelX, texelY, dirX, dirY};
    context->UpdateSubresource(g.constants.Get(), 0, nullptr, constants, 0, 0);
    context->PSSetShader(shader, nullptr, 0);
    context->PSSetShaderResources(0, 1, &source);
    context->Draw(3, 0);
}

/* Render time, inside the dim window's draw list: the current target holds everything drawn below that window. */
void render(const ImDrawList *, const ImDrawCmd *)
{
    const auto *state = static_cast<const ImGui_ImplDX11_RenderState *>(ImGui::GetPlatformIO().Renderer_RenderState);
    if (!state || !state->Device || !state->DeviceContext)
        return;
    auto *context = state->DeviceContext;
    ComPtr<ID3D11RenderTargetView> target;
    ComPtr<ID3D11DepthStencilView> depth;
    context->OMGetRenderTargets(1, &target, &depth);
    if (!target)
        return;
    ComPtr<ID3D11Resource> resource;
    target->GetResource(&resource);
    ComPtr<ID3D11Texture2D> back;
    if (!resource || FAILED(resource.As(&back)))
        return;
    D3D11_TEXTURE2D_DESC bd{};
    back->GetDesc(&bd);
    D3D11_RENDER_TARGET_VIEW_DESC td{};
    target->GetDesc(&td);
    const DXGI_FORMAT format = td.Format != DXGI_FORMAT_UNKNOWN ? td.Format : bd.Format;
    if (!ensure(state->Device, bd.Width, bd.Height, format))
        return;
    auto &g = gpu();
    if (bd.SampleDesc.Count > 1)
        context->ResolveSubresource(g.copy.texture.Get(), 0, back.Get(), 0, format);
    else
        context->CopyResource(g.copy.texture.Get(), back.Get());

    const UINT w = std::max(1u, bd.Width / 4), h = std::max(1u, bd.Height / 4);
    context->IASetInputLayout(nullptr);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(g.vertex.Get(), nullptr, 0);
    context->PSSetConstantBuffers(0, 1, g.constants.GetAddressOf());
    context->PSSetSamplers(0, 1, g.sampler.GetAddressOf());
    context->RSSetState(g.raster.Get());
    context->OMSetDepthStencilState(g.depth.Get(), 0);
    const float factor[4]{};
    context->OMSetBlendState(g.blend.Get(), factor, 0xffffffffu);
    const D3D11_RECT all{0, 0, LONG(bd.Width), LONG(bd.Height)};
    context->RSSetScissorRects(1, &all);

    run(context, g.copy.view.Get(), g.a.target.Get(), g.down.Get(), w, h, 1.f / float(bd.Width), 1.f / float(bd.Height),
        0, 0);
    const float tx = 1.f / float(w), ty = 1.f / float(h);
    for (const float spread : {1.f, 2.f})
    {
        run(context, g.a.view.Get(), g.b.target.Get(), g.pass.Get(), w, h, tx, ty, spread, 0);
        run(context, g.b.view.Get(), g.a.target.Get(), g.pass.Get(), w, h, tx, ty, 0, spread);
    }
    ID3D11ShaderResourceView *none = nullptr;
    context->PSSetShaderResources(0, 1, &none);
    ID3D11RenderTargetView *restore = target.Get();
    context->OMSetRenderTargets(1, &restore, depth.Get());
    g.filled = true;
    // ImDrawCallback_ResetRenderState, queued right after this callback, restores the ImGui pipeline state.
}
} // namespace

/* Frame build time. Queues the blur for this frame and draws its picture over `pieces` (screen rectangles outside the
   focused regions). False while no blurred picture exists yet (first frame, or no GPU path): the caller dims plainly. */
bool draw(ImDrawList *list, const ImGuiViewport *viewport, const ImRect *pieces, int count, ImU32 tint)
{
    auto &g = gpu();
    g.retired.clear(); // the frame that referenced them has been rendered
    if (g.failed)
        return false;
    list->AddCallback(render, nullptr);
    list->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
    const bool sized = g.filled && g.a.view && g.width == UINT(viewport->Size.x) && g.height == UINT(viewport->Size.y);
    if (!sized)
        return false;
    const ImTextureRef texture((ImTextureID)(intptr_t)g.a.view.Get());
    for (int i = 0; i < count; ++i)
    {
        const auto &r = pieces[i];
        const ImVec2 uv0{(r.Min.x - viewport->Pos.x) / viewport->Size.x, (r.Min.y - viewport->Pos.y) / viewport->Size.y};
        const ImVec2 uv1{(r.Max.x - viewport->Pos.x) / viewport->Size.x, (r.Max.y - viewport->Pos.y) / viewport->Size.y};
        list->AddImage(texture, r.Min, r.Max, uv0, uv1, tint);
    }
    return true;
}

void release()
{
    gpu() = {};
}
} // namespace rsr::ui::tutorial::blur
