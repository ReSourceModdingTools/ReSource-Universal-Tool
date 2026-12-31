#pragma once
// Visibility query and original VisQuery shader contract. This low-level
// component owns an isolated D3D context pipeline; collection admission is separate.
#include <d3d11.h>
#include <d3dcompiler.h>
#include <engine/shader_compile_cache.hpp>
#include <wrl/client.h>
#include <array>
#include <span>
#include <cstdint>
#include <cstring>
#include <cmath>
#include <stdexcept>
namespace EfctPixelVisibilityGpu
{
using Microsoft::WRL::ComPtr;
struct SampleVertex
{
    int16_t coordinates[8];
    float weight, depth, queryIndexOver32;
};
static_assert(sizeof(SampleVertex) == 28);
inline constexpr char Shader[] = R"HLSL(
Texture2D<float> depthTexture:register(t0);
SamplerComparisonState depthSampler:register(s0);
struct Input{int4 a:TEXCOORD0;int4 b:TEXCOORD1;float3 data:TEXCOORD2;};
struct Output{float4 a:TEXCOORD0;float4 b:TEXCOORD1;float2 data:TEXCOORD2;float4 position:SV_Position;};
Output VS(Input v){Output o;o.a=float4(v.a);o.b=float4(v.b);o.data=v.data.xy;
 float x=frac(v.data.z),y=v.data.z-x;
 o.position=float4(x*2.0-0.96875,-(y*0.0625-0.96875),0,1);return o;}
float PS(Output v):SV_Target{
 uint w,h;depthTexture.GetDimensions(w,h);float4 inverse=1.0/float4(w,h,w,h);
 float4 a=v.a*inverse+inverse,b=v.b*inverse+inverse;
 float s0=depthTexture.SampleCmpLevelZero(depthSampler,a.xy,v.data.y);
 float s1=depthTexture.SampleCmpLevelZero(depthSampler,a.zw,v.data.y);
 float s2=depthTexture.SampleCmpLevelZero(depthSampler,b.xy,v.data.y);
 float s3=depthTexture.SampleCmpLevelZero(depthSampler,b.zw,v.data.y);
 return ((s1+s0)+s2+s3)*v.data.x;
}
)HLSL";
inline D3D11_SAMPLER_DESC Sampler13()
{
    D3D11_SAMPLER_DESC s{};
    s.Filter = D3D11_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
    s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    s.MaxAnisotropy = 1;
    s.ComparisonFunc = D3D11_COMPARISON_GREATER_EQUAL;
    s.MaxLOD = 3.402823466e+38f;
    return s;
}
inline void Check(HRESULT hr)
{
    if (FAILED(hr))
        throw std::runtime_error("Pixel visibility D3D operation failed");
}
struct Result
{
    uint64_t token;
    std::array<float, 1024> fractions;
};
enum class Completion
{
    Empty,
    Pending,
    Ready
};
class QueryPass
{
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11InputLayout> layout;
    ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11BlendState> blend;
    ComPtr<ID3D11RasterizerState> raster;
    ComPtr<ID3D11DepthStencilState> depthState;
    ComPtr<ID3D11Texture2D> target, staging[2];
    ComPtr<ID3D11RenderTargetView> rtv;
    uint64_t tokens[2]{};
    bool pending[2]{};
    unsigned writeSlot = 0, readSlot = 0;

  public:
    QueryPass(const QueryPass &) = delete;
    QueryPass &operator=(const QueryPass &) = delete;
    QueryPass(ID3D11Device *d, ID3D11DeviceContext *c) : device(d), context(c)
    {
        ComPtr<ID3DBlob> v, p, error;
        Check(rsr::compile_shader_cached(Shader, sizeof(Shader) - 1, "effect pixel visibility", nullptr, nullptr, "VS", "vs_5_0",
                         D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &v, &error));
        Check(rsr::compile_shader_cached(Shader, sizeof(Shader) - 1, "effect pixel visibility", nullptr, nullptr, "PS", "ps_5_0",
                         D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &p, &error));
        Check(d->CreateVertexShader(v->GetBufferPointer(), v->GetBufferSize(), nullptr, &vs));
        Check(d->CreatePixelShader(p->GetBufferPointer(), p->GetBufferSize(), nullptr, &ps));
        D3D11_INPUT_ELEMENT_DESC elements[] = {
            {"TEXCOORD", 0, DXGI_FORMAT_R16G16B16A16_SINT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 1, DXGI_FORMAT_R16G16B16A16_SINT, 0, 8, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 2, DXGI_FORMAT_R32G32B32_FLOAT, 0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0}};
        Check(d->CreateInputLayout(elements, 3, v->GetBufferPointer(), v->GetBufferSize(), &layout));
        auto s = Sampler13();
        Check(d->CreateSamplerState(&s, &sampler));
        D3D11_BLEND_DESC b{};
        b.RenderTarget[0].BlendEnable = TRUE;
        b.RenderTarget[0].SrcBlend = b.RenderTarget[0].DestBlend = D3D11_BLEND_ONE;
        b.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        b.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
        b.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
        b.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        b.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED;
        Check(d->CreateBlendState(&b, &blend));
        D3D11_RASTERIZER_DESC r{};
        r.FillMode = D3D11_FILL_SOLID;
        r.CullMode = D3D11_CULL_NONE;
        r.DepthClipEnable = TRUE;
        Check(d->CreateRasterizerState(&r, &raster));
        D3D11_DEPTH_STENCIL_DESC ds{};
        ds.DepthFunc = D3D11_COMPARISON_ALWAYS;
        Check(d->CreateDepthStencilState(&ds, &depthState));
        D3D11_TEXTURE2D_DESC t{};
        t.Width = t.Height = 32;
        t.MipLevels = t.ArraySize = 1;
        t.Format = DXGI_FORMAT_R32_FLOAT;
        t.SampleDesc.Count = 1;
        t.BindFlags = D3D11_BIND_RENDER_TARGET;
        Check(d->CreateTexture2D(&t, nullptr, &target));
        Check(d->CreateRenderTargetView(target.Get(), nullptr, &rtv));
        t.BindFlags = 0;
        t.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        t.Usage = D3D11_USAGE_STAGING;
        for (auto &slot : staging)
            Check(d->CreateTexture2D(&t, nullptr, &slot));
    }
    // token belongs to the caller's frame/query batch. Never substitute a newer
    // result for an older token. Two in-flight batches bound memory and ownership.
    bool Submit(std::span<const SampleVertex> vertices, ID3D11ShaderResourceView *sceneDepth, uint64_t token)
    {
        if (pending[writeSlot])
            return false;
        if (!sceneDepth || vertices.size() > 65536)
            throw std::invalid_argument("Pixel visibility sample/depth input");
        for (const auto &v : vertices)
            if (!std::isfinite(v.weight) || v.weight < 0 || !std::isfinite(v.depth) ||
                !std::isfinite(v.queryIndexOver32) || v.queryIndexOver32 < 0 || v.queryIndexOver32 > 1023.f / 32.f ||
                std::floor(v.queryIndexOver32 * 32.f) != v.queryIndexOver32 * 32.f)
                throw std::invalid_argument("Pixel visibility vertex contract");
        D3D11_SHADER_RESOURCE_VIEW_DESC desc{};
        sceneDepth->GetDesc(&desc);
        if (desc.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D || desc.Format != DXGI_FORMAT_R32_FLOAT)
            throw std::invalid_argument("Pixel visibility requires non-MS R32_FLOAT scene-depth SRV");
        ComPtr<ID3D11Resource> resource;
        sceneDepth->GetResource(&resource);
        ComPtr<ID3D11Device> owner;
        resource->GetDevice(&owner);
        if (owner.Get() != device.Get())
            throw std::invalid_argument("Pixel visibility depth belongs to another device");
        ComPtr<ID3D11Texture2D> texture;
        Check(resource.As(&texture));
        D3D11_TEXTURE2D_DESC td{};
        texture->GetDesc(&td);
        if (td.SampleDesc.Count != 1 || !(td.BindFlags & D3D11_BIND_DEPTH_STENCIL))
            throw std::invalid_argument("Pixel visibility requires actual single-sample scene depth");
        D3D11_BUFFER_DESC b{};
        b.ByteWidth = UINT(vertices.size_bytes());
        b.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        b.Usage = D3D11_USAGE_IMMUTABLE;
        D3D11_SUBRESOURCE_DATA init{vertices.data(), 0, 0};
        ComPtr<ID3D11Buffer> buffer;
        if (!vertices.empty())
            Check(device->CreateBuffer(&b, &init, &buffer));
        ID3D11RenderTargetView *rt = rtv.Get();
        context->OMSetRenderTargets(1, &rt, nullptr);
        context->OMSetDepthStencilState(depthState.Get(), 0);
        context->OMSetBlendState(blend.Get(), nullptr, ~0u);
        context->RSSetState(raster.Get());
        D3D11_VIEWPORT vp{0, 0, 32, 32, 0, 1};
        context->RSSetViewports(1, &vp);
        context->VSSetShader(vs.Get(), nullptr, 0);
        context->PSSetShader(ps.Get(), nullptr, 0);
        context->GSSetShader(nullptr, nullptr, 0);
        context->HSSetShader(nullptr, nullptr, 0);
        context->DSSetShader(nullptr, nullptr, 0);
        context->IASetInputLayout(layout.Get());
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
        auto vb = buffer.Get();
        UINT stride = 28, offset = 0;
        context->IASetVertexBuffers(0, 1, &vb, &stride, &offset);
        auto s = sampler.Get();
        context->PSSetSamplers(0, 1, &s);
        context->PSSetShaderResources(0, 1, &sceneDepth);
        float clear[4]{};
        context->ClearRenderTargetView(rt, clear);
        if (!vertices.empty())
            context->Draw(UINT(vertices.size()), 0);
        context->CopyResource(staging[writeSlot].Get(), target.Get());
        ID3D11ShaderResourceView *none = nullptr;
        context->PSSetShaderResources(0, 1, &none);
        tokens[writeSlot] = token;
        pending[writeSlot] = true;
        writeSlot ^= 1;
        return true;
    }
    Completion Poll(Result &out, bool wait = false)
    {
        if (!pending[readSlot])
            return Completion::Empty;
        D3D11_MAPPED_SUBRESOURCE mapped{};
        auto hr =
            context->Map(staging[readSlot].Get(), 0, D3D11_MAP_READ, wait ? 0 : D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
        if (hr == DXGI_ERROR_WAS_STILL_DRAWING)
            return Completion::Pending;
        Check(hr);
        out.token = tokens[readSlot];
        for (unsigned y = 0; y < 32; ++y)
            std::memcpy(out.fractions.data() + y * 32, static_cast<const char *>(mapped.pData) + mapped.RowPitch * y,
                        32 * sizeof(float));
        context->Unmap(staging[readSlot].Get(), 0);
        pending[readSlot] = false;
        readSlot ^= 1;
        return Completion::Ready;
    }
    bool CanSubmit() const { return !pending[writeSlot]; }
};
} // namespace EfctPixelVisibilityGpu
