#pragma once
// Private to the scene view translation units (scene_view*.cpp). Split from scene_view.cpp for build speed.
#include "formats/asset_profiles.hpp"
#include "foundation/ui_hibernate.hpp"
#include "engine/scene_view.hpp"
#include "foundation/thumbnail_view.hpp"
#include <limits>
#include <atomic>
#include <mutex>
#include "engine/shader_compile_cache.hpp"
#include "engine/efct_render.hpp"
#include "foundation/guid.hpp"
#include "engine/efct_material_gpu.hpp"
#include "formats/model_preview.hpp"
#include "formats/animation_preview.hpp"
#include "engine/model_material.hpp"
#include "engine/map_native_shader.hpp"
#include "engine/preview_studio_cube.hpp"
#include "foundation/runtime_settings.hpp"
#include "engine/texture_gpu.hpp"
#include "formats/wrap.hpp"
#include "engine/alpha/attachment_preview.h"
#include "formats/alpha/viewmodel_state.hpp"
#include "formats/alpha/ads_motion.hpp"
#include "formats/preview_settings.hpp"
#include <sstream>
#include <foundation/core/render/preview/efct_alternate_view.h>
#include <commctrl.h>
#include <windowsx.h>
#include <d3d11_1.h>
#include <d3d11sdklayers.h>
#include <DirectXMath.h>
#include <wrl/client.h>
#include <chrono>
#include <cstdio>
#include <cmath>
#include <cstring>
#include <algorithm>
#include <memory>
#include <climits>
#include <set>
#include <tuple>
#include <optional>
#include <span>
#include <string>
#include <vector>
#pragma comment(lib, "comctl32.lib")
// The following three pure helpers are our user-authorized Alpha additions.
// Retain original research notices. No old Scene/DX/ImGui scaffold is reused.
#include "engine/gui_actions.hpp"
#include "formats/map_model_thumbnails.hpp"
namespace rsr::scene_detail
{

// Authorized helper: lighting_options.h
// Local RSX preview extension; upstream renderer: r-ex / RSX contributors.
struct PreviewLightingOptions
{
    bool reflections = true;
    bool useGameEnvironment = true;
    uint64_t environmentGuid = 0; // Zero chooses the first supported loaded cube v3 asset.
    bool bloom = true;
    float reflectionStrength = 0.8f;
    float bloomStrength = 0.35f;
    float bloomThreshold = 0.9f;
    float bloomRadius = 1.5f;
    float exposure = 1.0f;
    float ambient = .25f, keyIntensity = .75f, fillIntensity = .15f;
    float keyDirection[3]{-.4f, .7f, .6f};
    float keyColor[3]{1, 1, 1};
    float ambientColor[3]{1, 1, 1};
};

// Authorized helper: free_roam.h
// Local camera extension. Existing preview renderer: r-ex / RSX contributors.
struct PreviewFreeRoam
{
    bool enabled = true;
    float speed = 50.f;
    std::array<float, 3> position = {0, 0, 25};
    float yaw = 3.141592654f, pitch = 0;
    std::array<float, 3> Forward() const { return {sinf(yaw) * cosf(pitch), sinf(pitch), cosf(yaw) * cosf(pitch)}; }
    void Reset(float distance = 25.f)
    {
        position = {0, 0, distance};
        yaw = 3.141592654f;
        pitch = 0;
    }
    void Look(float x, float y)
    {
        if (!std::isfinite(x) || !std::isfinite(y))
            return;
        yaw = std::remainder(yaw + x * .005f, 6.283185307f);
        pitch = std::clamp(pitch - y * .005f, -1.553343f, 1.553343f);
    }
    void Move(float forward, float right, float vertical, float dt)
    {
        if (!enabled || !std::isfinite(dt) || dt <= 0 || !std::isfinite(speed))
            return;
        auto f = Forward();
        std::array<float, 3> direction = {f[0] * forward + cosf(yaw) * right, f[1] * forward + vertical,
                                          f[2] * forward - sinf(yaw) * right};
        float length = sqrtf(direction[0] * direction[0] + direction[1] * direction[1] + direction[2] * direction[2]);
        if (length < 1e-6f)
            return;
        float scale = std::clamp(speed, .25f, 1000.f) * std::min(dt, .1f) / length;
        for (int i = 0; i < 3; ++i)
            position[i] += direction[i] * scale;
    }
};

// Authorized helper: postprocess.h
// Local RSX preview extension; existing renderer: r-ex / RSX contributors.

// Embedded shaders are shared by the product and the offscreen regression harness.
constexpr const char *s_PreviewPostVS = R"HLSL(
struct Output { float4 position:SV_POSITION; float2 uv:TEXCOORD; };
Output main(uint id:SV_VertexID) {
    Output o; float2 p=float2((id<<1)&2,id&2);
    o.position=float4(p*float2(2,-2)+float2(-1,1),0,1);o.uv=p;return o;
})HLSL";
constexpr const char *s_PreviewPostPS = R"HLSL(
Texture2D sceneTexture:register(t0);
Texture2D bloomTexture:register(t1);
Texture2D<float> sceneDepth:register(t2);
SamplerState linearClamp:register(s0);
cbuffer Parameters:register(b0) {float4 stepThreshold;float4 options;float4 blurWeights[3];};
struct Input {float4 position:SV_POSITION;float2 uv:TEXCOORD;};
float3 bright(float3 color) {
    float brightness=max(color.r,max(color.g,color.b));
    float knee=max(stepThreshold.w*.2,0.0001);
    float soft=clamp(brightness-stepThreshold.w+knee,0,2*knee);
    soft=soft*soft/(4*knee+0.0001);
    float contribution=max(brightness-stepThreshold.w,soft)/max(brightness,0.0001);
    return color*contribution;
}

float4 extract(Input i):SV_Target {
    uint width,height;sceneTexture.GetDimensions(width,height);
    uint2 origin=(uint2)i.position.xy*2;
    float3 color=0;float count=0;
    [unroll] for(uint y=0;y<2;++y) [unroll] for(uint x=0;x<2;++x) {
        uint2 coordinate=origin+uint2(x,y);
        if(coordinate.x<width && coordinate.y<height) {
            color+=bright(sceneTexture.Load(int3(coordinate,0)).rgb);count+=1;
        }
    }
    return float4(color/max(count,1),1);
}
float4 blur(Input i):SV_Target {
    float3 color=sceneTexture.Sample(linearClamp,i.uv).rgb*blurWeights[0].x;
    // Pair adjacent Gaussian taps with bilinear filtering: all 17 kernel texels,
    // using nine fetches. Radius changes weights, never a sparse grid spacing.
    [unroll] for(int pair=0;pair<4;++pair) {
        int first=pair*2+1,second=first+1;
        float w1=blurWeights[first/4][first%4];
        float w2=blurWeights[second/4][second%4];
        float weight=w1+w2;
        float offset=first+w2/max(weight,1e-20);
        float2 delta=stepThreshold.xy*offset;
        color+=(sceneTexture.Sample(linearClamp,i.uv+delta).rgb+sceneTexture.Sample(linearClamp,i.uv-delta).rgb)*weight;
    }
    return float4(color,1);
}
float4 compose(Input i):SV_Target {
    float4 original=sceneTexture.Sample(linearClamp,i.uv);
    float3 color=max(0,original.rgb+bloomTexture.Sample(linearClamp,i.uv).rgb*options.x)*options.y;
    // Filmic preview fit, not Apex's exact tonemapper.
    color=saturate((color*(2.51*color+.03))/(color*(2.43*color+.59)+.14));
    // ImGui samples this UNORM preview into RSX's linear float swapchain.
    // Keep the composite linear; encoding here caused a second display transfer.
    // See-through background: solid surfaces are the texels with depth (reverse Z, cleared to 0); blended ones keep
    // the coverage they wrote.
    float alpha=original.a;
    if(options.z>0) alpha=sceneDepth.Load(int3(i.position.xy,0))>0?1:saturate(original.a);
    return float4(color,alpha);
})HLSL";

class PreviewPostProcess
{
    template <class T> using Ptr = Microsoft::WRL::ComPtr<T>;
    struct Target
    {
        Ptr<ID3D11Texture2D> texture;
        Ptr<ID3D11RenderTargetView> rtv;
        Ptr<ID3D11ShaderResourceView> srv;
    };
    Ptr<ID3D11Device> owner;
    Ptr<ID3D11VertexShader> vs;
    Ptr<ID3D11PixelShader> extractPS, blurPS, composePS;
    Ptr<ID3D11Buffer> constants;
    Ptr<ID3D11SamplerState> sampler;
    Ptr<ID3D11RasterizerState> rasterizer;
    Ptr<ID3D11ShaderResourceView> environment;
    Target hdr, a, b;
    UINT width = 0, height = 0, bw = 0, bh = 0;
    struct Parameters
    {
        float step[4]{};
        float options[4]{};
        float weights[12]{};
    };
    static void Check(HRESULT result)
    {
        if (FAILED(result))
            throw std::runtime_error("Preview postprocessing D3D11 resource/shader failure");
    }
    static Ptr<ID3DBlob> Compile(const char *source, const char *entry, const char *profile)
    {
        Ptr<ID3DBlob> result, error;
        HRESULT hr =
            rsr::compile_shader_cached(source, strlen(source), "ReSource ReSearch preview postprocessing", nullptr,
                                       nullptr, entry, profile, D3DCOMPILE_ENABLE_STRICTNESS, 0, &result, &error);
        if (FAILED(hr))
            throw std::runtime_error(error ? static_cast<const char *>(error->GetBufferPointer())
                                           : "Preview shader compilation failed");
        return result;
    }
    Target MakeTarget(UINT w, UINT h)
    {
        Target result;
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = w;
        desc.Height = h;
        desc.MipLevels = desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        desc.SampleDesc.Count = 1;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        Check(owner->CreateTexture2D(&desc, nullptr, &result.texture));
        Check(owner->CreateRenderTargetView(result.texture.Get(), nullptr, &result.rtv));
        Check(owner->CreateShaderResourceView(result.texture.Get(), nullptr, &result.srv));
        return result;
    }
    void MakeEnvironment(ID3D11DeviceContext *context)
    {
        constexpr UINT size = 64;
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = desc.Height = size;
        desc.ArraySize = 6;
        desc.MipLevels = 0;
        desc.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
        desc.SampleDesc.Count = 1;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        desc.MiscFlags = D3D11_RESOURCE_MISC_TEXTURECUBE | D3D11_RESOURCE_MISC_GENERATE_MIPS;
        Ptr<ID3D11Texture2D> cube;
        Check(owner->CreateTexture2D(&desc, nullptr, &cube));
        D3D11_TEXTURE2D_DESC actual{};
        cube->GetDesc(&actual);
        std::vector<float> pixels(size * size * 4);
        for (UINT face = 0; face < 6; ++face)
        {
            for (UINT y = 0; y < size; ++y)
                for (UINT x = 0; x < size; ++x)
                {
                    float u = 2 * (x + .5f) / size - 1, v = 2 * (y + .5f) / size - 1;
                    float direction[6][3] = {{1, -v, -u}, {-1, -v, u}, {u, 1, v},
                                             {u, -1, -v}, {u, -v, 1},  {-u, -v, -1}};
                    auto d = direction[face];
                    float length = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                    for (int i = 0; i < 3; ++i)
                        d[i] /= length;
                    const float key = std::max(0.f, d[0] * -.35218f + d[1] * .61632f + d[2] * .70436f);
                    const float fill = std::max(0.f, d[0] * .741998f + d[1] * .212f + d[2] * -.635999f);
                    float radiance = .06f + .16f * std::max(0.f, d[1]) + 8.f * powf(key, 64.f) + 3.f * powf(fill, 24.f);
                    const size_t index = (y * size + x) * 4;
                    pixels[index] = pixels[index + 1] = pixels[index + 2] = radiance;
                    pixels[index + 3] = 1;
                }
            context->UpdateSubresource(cube.Get(), D3D11CalcSubresource(0, face, actual.MipLevels), nullptr,
                                       pixels.data(), size * 16, 0);
        }
        D3D11_SHADER_RESOURCE_VIEW_DESC view{};
        view.Format = desc.Format;
        view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE;
        view.TextureCube.MipLevels = actual.MipLevels;
        Check(owner->CreateShaderResourceView(cube.Get(), &view, &environment));
        context->GenerateMips(environment.Get());
    }

  public:
    void Ensure(ID3D11Device *device, ID3D11DeviceContext *context, UINT w, UINT h)
    {
        if (owner.Get() != device)
        {
            *this = PreviewPostProcess{};
            owner = device;
            auto code = Compile(s_PreviewPostVS, "main", "vs_5_0");
            Check(device->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &vs));
            auto pixel = [&](const char *entry, Ptr<ID3D11PixelShader> &result) {
                auto blob = Compile(s_PreviewPostPS, entry, "ps_5_0");
                Check(device->CreatePixelShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &result));
            };
            pixel("extract", extractPS);
            pixel("blur", blurPS);
            pixel("compose", composePS);
            D3D11_BUFFER_DESC buffer{};
            buffer.ByteWidth = sizeof(Parameters);
            buffer.Usage = D3D11_USAGE_DEFAULT;
            buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            Check(device->CreateBuffer(&buffer, nullptr, &constants));
            D3D11_SAMPLER_DESC sample{};
            sample.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
            sample.AddressU = sample.AddressV = sample.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
            sample.MaxLOD = D3D11_FLOAT32_MAX;
            Check(device->CreateSamplerState(&sample, &sampler));
            D3D11_RASTERIZER_DESC raster{};
            raster.FillMode = D3D11_FILL_SOLID;
            raster.CullMode = D3D11_CULL_NONE;
            raster.DepthClipEnable = TRUE;
            Check(device->CreateRasterizerState(&raster, &rasterizer));
            MakeEnvironment(context);
        }
        if (!hdr.rtv || width != w || height != h)
        {
            width = 0;
            height = 0;
            hdr = {};
            a = {};
            b = {};
            bw = std::max(1u, (w + 1) / 2);
            bh = std::max(1u, (h + 1) / 2);
            hdr = MakeTarget(w, h);
            a = MakeTarget(bw, bh);
            b = MakeTarget(bw, bh);
            width = w;
            height = h;
        }
    }
    ID3D11RenderTargetView *SceneRTV() const { return hdr.rtv.Get(); }
    ID3D11ShaderResourceView *Environment() const { return environment.Get(); }
    ID3D11SamplerState *EnvironmentSampler() const { return sampler.Get(); }
    /* coverage: the scene's depth when the background is see-through, else null */
    void Finish(ID3D11DeviceContext *context, ID3D11RenderTargetView *output, const PreviewLightingOptions &settings,
                ID3D11ShaderResourceView *coverage)
    {
        context->OMSetDepthStencilState(nullptr, 0);
        context->OMSetBlendState(nullptr, nullptr, 0xffffffff);
        context->RSSetState(rasterizer.Get());
        context->IASetInputLayout(nullptr);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->VSSetShader(vs.Get(), nullptr, 0);
        context->GSSetShader(nullptr, nullptr, 0);
        context->PSSetSamplers(0, 1, sampler.GetAddressOf());
        context->PSSetConstantBuffers(0, 1, constants.GetAddressOf());
        auto pass = [&](ID3D11RenderTargetView *destination, UINT w, UINT h, ID3D11ShaderResourceView *first,
                        ID3D11ShaderResourceView *second, ID3D11PixelShader *shader, const Parameters &params) {
            ID3D11ShaderResourceView *empty[2]{};
            context->PSSetShaderResources(0, 2, empty);
            context->OMSetRenderTargets(1, &destination, nullptr);
            D3D11_VIEWPORT viewport{0, 0, float(w), float(h), 0, 1};
            context->RSSetViewports(1, &viewport);
            ID3D11ShaderResourceView *textures[] = {first, second};
            context->PSSetShaderResources(0, 2, textures);
            context->UpdateSubresource(constants.Get(), 0, nullptr, &params, 0, 0);
            context->PSSetShader(shader, nullptr, 0);
            context->Draw(3, 0);
        };
        Parameters params{};
        if (settings.bloom)
        {
            params.step[0] = 1.f / width;
            params.step[1] = 1.f / height;
            params.step[3] = settings.bloomThreshold;
            pass(a.rtv.Get(), bw, bh, hdr.srv.Get(), nullptr, extractPS.Get(), params);
            // Two dense separable passes give a smoother, near-circular halo at half resolution.
            const float sigma = std::max(0.6f, settings.bloomRadius * 1.5f);
            float total = 0;
            for (int tap = 0; tap <= 8; ++tap)
            {
                params.weights[tap] = expf(-0.5f * tap * tap / (sigma * sigma));
                total += params.weights[tap] * (tap ? 2.f : 1.f);
            }
            for (int tap = 0; tap <= 8; ++tap)
                params.weights[tap] /= total;
            for (int iteration = 0; iteration < 2; ++iteration)
            {
                params.step[0] = 1.f / bw;
                params.step[1] = 0;
                params.step[2] = settings.bloomRadius;
                pass(b.rtv.Get(), bw, bh, a.srv.Get(), nullptr, blurPS.Get(), params);
                params.step[0] = 0;
                params.step[1] = 1.f / bh;
                pass(a.rtv.Get(), bw, bh, b.srv.Get(), nullptr, blurPS.Get(), params);
            }
        }
        params.options[0] = settings.bloom ? settings.bloomStrength : 0;
        params.options[1] = settings.exposure;
        params.options[2] = coverage ? 1.f : 0.f;
        context->OMSetRenderTargets(0, nullptr, nullptr); // releases the depth for reading
        context->PSSetShaderResources(2, 1, &coverage);
        pass(output, width, height, hdr.srv.Get(), settings.bloom ? a.srv.Get() : nullptr, composePS.Get(), params);
        ID3D11ShaderResourceView *empty[3]{};
        context->PSSetShaderResources(0, 3, empty);
        context->OMSetRenderTargets(0, nullptr, nullptr);
    }
};

}

namespace rsr::scene_detail
{
using Microsoft::WRL::ComPtr;
using namespace DirectX;
constexpr int ToolbarHeight = 64, Play = 201, Restart = 202, Loop = 203, Camera = 204, ResetCamera = 205, Seek = 206,
              Bloom = 207, Lod = 208, Skin = 209, Bones = 210;
inline void hr(HRESULT value, const char *message)
{
    if (FAILED(value))
        throw Error(std::string(message) + " (HRESULT " + std::to_string(static_cast<unsigned long>(value)) + ")");
}
inline std::wstring wide(std::string_view text)
{
    try
    {
        return path_utf8(text).wstring();
    }
    catch (...)
    {
        return L"Scene preview failed";
    }
}
inline float linear(unsigned byte)
{
    const float v = byte / 255.f;
    return v <= .04045f ? v / 12.92f : std::pow((v + .055f) / 1.055f, 2.4f);
}
// Original orientation grid on a solid floor. Uses the scene HDR target, without writing scene depth,
// so nothing below the floor plane is ever hidden.
// ModelPreview vertices, bones, attachments and EFCT simulation space are Source studio coordinates:
// right-handed, +Z up, +X forward (ReMDL resolves the source's up axis when it compiles).
// The preview world (camera, floor grid, orbit centre) is the left-handed +Y-up D3D space.
// Swapping Y and Z maps one onto the other and is its own inverse; every Source-space draw uses it.
inline XMMATRIX SourceToPreview()
{
    return XMMATRIX(1, 0, 0, 0, 0, 0, 1, 0, 0, 1, 0, 0, 0, 0, 0, 1);
}
struct OrientationGrid
{
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11InputLayout> layout;
    ComPtr<ID3D11Buffer> vertices, constants;
    UINT count = 0;
    ComPtr<ID3D11DepthStencilState> depth;
    ComPtr<ID3D11RasterizerState> raster;
    void draw(ID3D11Device *device, ID3D11DeviceContext *context, const XMFLOAT4X4 &matrix, bool floor)
    {
        if (!vs)
        {
            constexpr const char *shader =
                R"HLSL(cbuffer Grid:register(b0){row_major float4x4 transform;float4 color;};float4 vs(float3 position:POSITION):SV_POSITION{return mul(float4(position,1),transform);}float4 ps():SV_Target{return color;})HLSL";
            ComPtr<ID3DBlob> vertex, pixel, error;
            hr(rsr::compile_shader_cached(shader, strlen(shader), "ReSource orientation grid", nullptr, nullptr, "vs",
                                          "vs_5_0", 0, 0, &vertex, &error),
               "Grid vertex shader failed");
            hr(rsr::compile_shader_cached(shader, strlen(shader), "ReSource orientation grid", nullptr, nullptr, "ps",
                                          "ps_5_0", 0, 0, &pixel, &error),
               "Grid pixel shader failed");
            hr(device->CreateVertexShader(vertex->GetBufferPointer(), vertex->GetBufferSize(), nullptr, &vs),
               "Grid VS upload failed");
            hr(device->CreatePixelShader(pixel->GetBufferPointer(), pixel->GetBufferSize(), nullptr, &ps),
               "Grid PS upload failed");
            D3D11_INPUT_ELEMENT_DESC input{
                "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0};
            hr(device->CreateInputLayout(&input, 1, vertex->GetBufferPointer(), vertex->GetBufferSize(), &layout),
               "Grid input layout failed");
            std::vector<XMFLOAT3> points{{-32, 0, -32}, {-32, 0, 32}, {32, 0, 32},
                                         {-32, 0, -32}, {32, 0, 32},  {32, 0, -32}};
            for (int i = -32; i <= 32; ++i)
            {
                const float at = float(i);
                points.push_back({at, 0, -32});
                points.push_back({at, 0, 32});
                points.push_back({-32, 0, at});
                points.push_back({32, 0, at});
            }
            count = UINT(points.size());
            D3D11_BUFFER_DESC desc{};
            desc.ByteWidth = UINT(points.size() * sizeof(XMFLOAT3));
            desc.Usage = D3D11_USAGE_IMMUTABLE;
            desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
            D3D11_SUBRESOURCE_DATA data{points.data(), 0, 0};
            hr(device->CreateBuffer(&desc, &data, &vertices), "Grid vertex upload failed");
            desc = {};
            desc.ByteWidth = 80;
            desc.Usage = D3D11_USAGE_DEFAULT;
            desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            hr(device->CreateBuffer(&desc, nullptr, &constants), "Grid constants failed");
            D3D11_DEPTH_STENCIL_DESC ds{};
            ds.DepthEnable = TRUE;
            ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
            ds.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
            hr(device->CreateDepthStencilState(&ds, &depth), "Grid depth state failed");
            D3D11_RASTERIZER_DESC rs{};
            rs.FillMode = D3D11_FILL_SOLID;
            rs.CullMode = D3D11_CULL_NONE;
            rs.DepthClipEnable = TRUE;
            hr(device->CreateRasterizerState(&rs, &raster), "Grid raster state failed");
        }
        struct Constants
        {
            XMFLOAT4X4 matrix;
            float color[4];
        } values{matrix, {.34f, .29f, .29f, 1}};
        if (floor)
        {
            values = {matrix, {.045f, .04f, .04f, 1}};
        }
        context->UpdateSubresource(constants.Get(), 0, nullptr, &values, 0, 0);
        context->IASetInputLayout(layout.Get());
        context->IASetPrimitiveTopology(floor ? D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST
                                              : D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
        UINT stride = sizeof(XMFLOAT3), offset = 0;
        context->IASetVertexBuffers(0, 1, vertices.GetAddressOf(), &stride, &offset);
        context->VSSetShader(vs.Get(), nullptr, 0);
        context->PSSetShader(ps.Get(), nullptr, 0);
        context->GSSetShader(nullptr, nullptr, 0);
        context->VSSetConstantBuffers(0, 1, constants.GetAddressOf());
        context->PSSetConstantBuffers(0, 1, constants.GetAddressOf());
        context->OMSetBlendState(nullptr, nullptr, UINT_MAX);
        context->OMSetDepthStencilState(depth.Get(), 0);
        context->RSSetState(raster.Get());
        if (floor)
        {
            context->Draw(6, 0);
            values = {matrix, {.34f, .29f, .29f, 1}};
            context->UpdateSubresource(constants.Get(), 0, nullptr, &values, 0, 0);
            context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
        }
        context->Draw(count - 6, 6);
    }
};
// Live material time for one frame. The view keeps one steady clock; every model draw evaluates its materials' own
// time-dependent data at it (VMT proxies, VTF frames). stages/engine: the game pixel shader pass for materials whose
// reflected game PS reads c_gameTime (or animates VS displacement), fed NativeFrame::time from the same clock.
// Scene views whose game shader stages are still compiling (scene_views_compiling).
inline std::atomic<int> &compiling_views()
{
    static std::atomic<int> count{0};
    return count;
}
// Headless capture knobs (unset in normal use): RSR_GUI_CAPTURE_MATERIAL_TIME fixes the material clock (seconds) so
// captures can compare chosen moments; RSR_GUI_CAPTURE_ZOOM divides the camera's fit distance at reset (close-up
// captures).
inline double capture_setting(const char *name, double fallback)
{
    if (const char *v = rsr::env_setting(name))
    {
        char *end = nullptr;
        const double d = std::strtod(v, &end);
        if (end != v && std::isfinite(d))
            return d;
    }
    return fallback;
}
inline double capture_material_time()
{
    static const double t = capture_setting("RSR_GUI_CAPTURE_MATERIAL_TIME", -1);
    return t;
}
inline float capture_zoom()
{
    static const float z = [] {
        const double v = capture_setting("RSR_GUI_CAPTURE_ZOOM", 1);
        return v > 0 ? float(v) : 1.f;
    }();
    return z;
}
struct MaterialFrame
{
    double time = 0;
    // Clip matrix of the frame's shared model space (where NativeFrame::camera_origin lives) and its inverse: any
    // draw's matrix times inverse maps its vertices into that space for the game shaders (main model, actors, effect
    // instances).
    XMFLOAT4X4 reference{}, inverseReference{};
    map::NativeVertexStages *stages = nullptr;
    map::NativeEngineState *engine = nullptr;
    ID3D11InputLayout *layout = nullptr;
    ID3D11Buffer *selected = nullptr;
    // Editor PS state the game pass overwrites (restored after each game-shader draw).
    ID3D11Buffer *lights = nullptr;
    ID3D11ShaderResourceView *environment = nullptr;
    ID3D11SamplerState *environmentSampler = nullptr;
};
// Editor-side vertex contract for NativeVertexStages (map_native_vs.cpp): the ReSearch model vertex with the same GPU
// skinning as model_material_shader(). world is the skinned Source model-space position (NativeFrame::camera_origin
// uses the same space), color carries 2+COLOR0 so the game PS receives the model vertex colour, weights.x its alpha.
// selected/InstIn/vsinstanced/pivot globals complete the contract; ReSearch never selects or instances these draws.
constexpr const char *kReSearchNativeSource = R"HLSL(
cbuffer ReSearchModel:register(b0){row_major float4x4 researchViewProjection;float4 researchColor;
float4 researchOptions;row_major float4x4 researchWorld;row_major float4x4 researchReference;};
struct ReSearchBone{float4 row0,row1,row2;};struct ReSearchInfluence{uint bone;float weight;};
StructuredBuffer<ReSearchBone> researchBones:register(t8);
StructuredBuffer<ReSearchInfluence> researchInfluences:register(t9);
static const float4 pivotActive=float4(0,0,0,0),transformX=float4(1,0,0,0),transformY=float4(0,1,0,0),transformZ=float4(
  0,0,1,0);
struct In{float3 position:POSITION;float3 normal:NORMAL;float2 uv:TEXCOORD0;float2 uv2:TEXCOORD1;
uint2 influence:TEXCOORD2;float4 vertexColor:COLOR;float selected:TEXCOORD6;};
#define RSR_EDITOR_UV2(v) v.uv2
struct InstIn{float3 position:POSITION;float3 normal:NORMAL;float2 uv:TEXCOORD0;uint2 influence:TEXCOORD2;
float4 vertexColor:COLOR;float4 row0:TEXCOORD7;float4 row1:TEXCOORD8;float4 row2:TEXCOORD9;float4 extra:TEXCOORD10;};
struct Out{float4 position:SV_POSITION;float3 color:COLOR;float3 normal:NORMAL;float3 world:TEXCOORD0;
float selected:TEXCOORD1;float2 uv:TEXCOORD2;float4 weights:TEXCOORD3;};
float4 editorProject(float3 w){return mul(float4(w,1),researchReference);}
Out researchVertex(float3 position,float3 normal,float2 uv,uint2 influence,float4 vertexColor){
    if(researchOptions.y>.5&&influence.y>0){
        float3 p=0,n=0;float sum=0;
        [loop] for(uint index=0;index<influence.y;++index){
            ReSearchInfluence w=researchInfluences[influence.x+index];ReSearchBone b=researchBones[w.bone];
            float4 q=float4(position,1);
            p+=float3(dot(b.row0,q),dot(b.row1,q),dot(b.row2,q))*w.weight;
            n+=float3(dot(b.row0.xyz,normal),dot(b.row1.xyz,normal),dot(b.row2.xyz,normal))*w.weight;sum+=w.weight;
        }
        position=p/max(sum,1e-8);float l=dot(n,n);if(l>1e-12)normal=n*rsqrt(l);
    }
    const float4 common=mul(float4(position,1),researchWorld);float3 n=mul(normal,(float3x3)researchWorld);
    const float l=dot(n,n);
    Out o;o.world=common.xyz/common.w;o.position=mul(float4(position,1),researchViewProjection);
    o.color=2+saturate(vertexColor.rgb);o.normal=l>1e-12?n*rsqrt(l):normal;o.selected=0;o.uv=uv;
    o.weights=float4(vertexColor.a,0,0,0);return o;
}
Out vs(In i){return researchVertex(i.position,i.normal,i.uv,i.influence,i.vertexColor);}
Out vsinstanced(InstIn i){float4 p=float4(i.position,1);
return researchVertex(float3(dot(i.row0,p),dot(i.row1,p),dot(i.row2,p)),float3(dot(i.row0.xyz,i.normal),dot(i.row1.xyz,
  i.normal),dot(i.row2.xyz,i.normal)),i.uv,i.influence,i.vertexColor);
}
)HLSL";
struct ModelGpu
{
    struct Vertex
    {
        float position[3], normal[3], uv[2];
        std::uint32_t first = 0, count = 0;
        std::uint32_t color = 0xffffffff;
        float uv2[2]{};
    }; // color: source COLOR0 RGBA8; uv2: second mesh UV set (game VS TEXCOORD2), zero when the mesh has none
    // Vertex.first/count, Influence.bone and R32 indices are 32-bit GPU references.
    static constexpr std::size_t kGpuReferenceLimit = (std::numeric_limits<std::uint32_t>::max)();
    struct Influence
    {
        std::uint32_t bone;
        float weight;
    };
    struct Constants
    {
        XMFLOAT4X4 matrix;
        float color[4], options[4];
        XMFLOAT4X4 world, reference;
    };
    ComPtr<ID3D11Buffer> vertices, indices, bones, constants, palette, influences;
    ComPtr<ID3D11ShaderResourceView> paletteView, influenceView;
    bool poseEnabled = false;
    ComPtr<ID3D11VertexShader> vertex;
    ComPtr<ID3D11PixelShader> pixel;
    ComPtr<ID3D11InputLayout> layout;
    ComPtr<ID3D11RasterizerState> raster, wire;
    ComPtr<ID3D11DepthStencilState> depth, noDepth;
    SceneShading shading = SceneShading::Textured;
    bool meshVisible = true;
    UINT boneVertices = 0;
    std::vector<ModelMaterialBinding> materials;
    static std::vector<Vertex> boneLines(const ModelPreview &model, std::span<const PreviewMatrix> skinning = {})
    {
        const bool posed = !skinning.empty();
        std::vector<Vertex> lines;
        auto point = [&](std::size_t index) {
            const auto &bind = model.bones[index];
            std::array<float, 3> position{bind.world[3], bind.world[7], bind.world[11]};
            if (posed)
            {
                const auto &m = skinning[index];
                std::array<float, 3> p{};
                for (unsigned row = 0; row < 3; ++row)
                    p[row] = m[row * 4 + 3] + m[row * 4] * position[0] + m[row * 4 + 1] * position[1] +
                             m[row * 4 + 2] * position[2];
                position = p;
            }
            for (float value : position)
                if (!std::isfinite(value))
                    throw Error("Bone position is not finite");
            return Vertex{{position[0], position[1], position[2]}, {0, 0, 0}, {0, 0}};
        };
        for (std::size_t i = 0; i < model.bones.size(); ++i)
        {
            const auto &bone = model.bones[i];
            if (bone.parent < -1 || bone.parent >= int64_t(model.bones.size()) || bone.parent == int64_t(i))
                throw Error("Model bone parent is invalid");
            for (float value : bone.world)
                if (!std::isfinite(value))
                    throw Error("Bone matrix is not finite");
            auto p = point(i);
            if (bone.parent >= 0)
            {
                lines.push_back(point(std::size_t(bone.parent)));
                lines.push_back(p);
            }
            if (model.vertices.empty())
            {
                for (unsigned axis = 0; axis < 3; ++axis)
                {
                    auto a = p, b = p;
                    a.position[axis] -= 1;
                    b.position[axis] += 1;
                    lines.push_back(a);
                    lines.push_back(b);
                }
            }
        }
        return lines;
    }
    void initialize(ID3D11Device *device, const ModelPreview &model)
    {
        if (model.vertices.empty() && model.bones.empty())
            throw Error("There is nothing to show. The model has no mesh and no bones");
        if (model.vertices.size() > kGpuReferenceLimit ||
            model.indices.size() > kGpuReferenceLimit ||
            (!model.vertices.empty() && (model.indices.empty() || model.submeshes.empty())) ||
            model.bones.size() > kGpuReferenceLimit)
            throw Error("Model geometry exceeds the 32-bit GPU reference range");
        std::vector<Vertex> converted;
        converted.reserve(model.vertices.size());
        std::vector<Influence> weights;
        for (const auto &v : model.vertices)
        {
            for (float x : v.position)
                if (!std::isfinite(x))
                    throw Error("Model position is not finite");
            for (float n : v.normal)
                if (!std::isfinite(n))
                    throw Error("Nonfinite model normal");
            for (float uv : v.uv)
                if (!std::isfinite(uv))
                    throw Error("Nonfinite model UV");
            Vertex value{{v.position[0], v.position[1], v.position[2]},
                         {v.normal[0], v.normal[1], v.normal[2]},
                         {v.uv[0], v.uv[1]}};
            value.color = v.color;
            value.uv2[0] = v.uv2[0];
            value.uv2[1] = v.uv2[1];
            if (v.influences.size() > kGpuReferenceLimit - weights.size())
                throw Error(
                    "Model vertex influences exceed the 32-bit GPU reference range; no influences were discarded");
            value.first = static_cast<std::uint32_t>(weights.size());
            value.count = static_cast<std::uint32_t>(v.influences.size());
            float sum = 0;
            for (const auto &weight : v.influences)
            {
                if (weight.bone >= model.bones.size() || !std::isfinite(weight.weight) || weight.weight < 0)
                    throw Error("Model vertex influence is invalid");
                weights.push_back({weight.bone, weight.weight});
                sum += weight.weight;
            }
            if (value.count && (!std::isfinite(sum) || sum < 1e-8f))
                throw Error("Model vertex weight sum is invalid");
            converted.push_back(value);
        }
        for (auto i : model.indices)
            if (i >= model.vertices.size())
                throw Error("Model triangle references an absent vertex");
        for (const auto &s : model.submeshes)
            if (s.first_vertex > model.vertices.size() || s.vertex_count > model.vertices.size() - s.first_vertex ||
                s.first_index > model.indices.size() || s.index_count > model.indices.size() - s.first_index ||
                s.index_count % 3)
                throw Error("Model submesh range is invalid");
        const auto shader = model_material_shader();
        ComPtr<ID3DBlob> vs, ps, errors;
        hr(rsr::compile_shader_cached(shader.data(), shader.size(), "Original textured model viewer", nullptr, nullptr,
                                      "vs", "vs_5_0", D3DCOMPILE_ENABLE_STRICTNESS, 0, &vs, &errors),
           "Model vertex shader compilation failed");
        hr(rsr::compile_shader_cached(shader.data(), shader.size(), "Original textured model viewer", nullptr, nullptr,
                                      "ps", "ps_5_0", D3DCOMPILE_ENABLE_STRICTNESS, 0, &ps, &errors),
           "Model pixel shader compilation failed");
        hr(device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &vertex),
           "Model vertex shader creation failed");
        hr(device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &pixel),
           "Model pixel shader creation failed");
        const D3D11_INPUT_ELEMENT_DESC elements[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 2, DXGI_FORMAT_R32G32_UINT, 0, 32, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 40, D3D11_INPUT_PER_VERTEX_DATA, 0}};
        hr(device->CreateInputLayout(elements, UINT(std::size(elements)), vs->GetBufferPointer(), vs->GetBufferSize(),
                                     &layout),
           "Model vertex layout failed");
        const auto buffer = [&](const void *data, size_t bytes, UINT bind, ComPtr<ID3D11Buffer> &out,
                                bool mutableBuffer = false) {
            if (!bytes || bytes > UINT_MAX)
                throw Error("Model GPU buffer byte range invalid");
            D3D11_BUFFER_DESC desc{};
            desc.ByteWidth = UINT(bytes);
            desc.Usage = mutableBuffer ? D3D11_USAGE_DEFAULT : D3D11_USAGE_IMMUTABLE;
            desc.BindFlags = bind;
            D3D11_SUBRESOURCE_DATA input{data, 0, 0};
            hr(device->CreateBuffer(&desc, &input, &out), "Model GPU upload failed");
        };
        if (!converted.empty())
            buffer(converted.data(), converted.size() * sizeof(Vertex), D3D11_BIND_VERTEX_BUFFER, vertices);
        if (!model.indices.empty())
            buffer(model.indices.data(), model.indices.size() * 4, D3D11_BIND_INDEX_BUFFER, indices);
        auto structured = [&](const void *data, UINT count, UINT stride, D3D11_USAGE usage,
                              ComPtr<ID3D11Buffer> &target, ComPtr<ID3D11ShaderResourceView> &view) {
            if (!count)
                return;
            D3D11_BUFFER_DESC desc{};
            desc.ByteWidth = count * stride;
            desc.Usage = usage;
            desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
            desc.StructureByteStride = stride;
            D3D11_SUBRESOURCE_DATA initial{data, 0, 0};
            hr(device->CreateBuffer(&desc, data ? &initial : nullptr, &target),
               "Model skinning buffer creation failed");
            D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
            srv.Format = DXGI_FORMAT_UNKNOWN;
            srv.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
            srv.Buffer.NumElements = count;
            hr(device->CreateShaderResourceView(target.Get(), &srv, &view), "Model skinning buffer view failed");
        };
        structured(weights.data(), static_cast<UINT>(weights.size()), sizeof(Influence), D3D11_USAGE_IMMUTABLE,
                   influences, influenceView);
        std::vector<PreviewMatrix> identity(model.bones.size(), PreviewMatrix{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0});
        structured(identity.data(), static_cast<UINT>(identity.size()), sizeof(PreviewMatrix), D3D11_USAGE_DEFAULT,
                   palette, paletteView);
        auto lines = boneLines(model);
        boneVertices = UINT(lines.size());
        if (!lines.empty())
            buffer(lines.data(), lines.size() * sizeof(Vertex), D3D11_BIND_VERTEX_BUFFER, bones, true);
        D3D11_BUFFER_DESC cb{};
        cb.ByteWidth = sizeof(Constants);
        cb.Usage = D3D11_USAGE_DEFAULT;
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        hr(device->CreateBuffer(&cb, nullptr, &constants), "Model constants creation failed");
        D3D11_RASTERIZER_DESC rs{};
        rs.FillMode = D3D11_FILL_SOLID;
        rs.CullMode = D3D11_CULL_NONE;
        rs.DepthClipEnable = TRUE;
        hr(device->CreateRasterizerState(&rs, &raster), "Model raster state failed");
        D3D11_DEPTH_STENCIL_DESC ds{};
        ds.DepthEnable = TRUE;
        ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
        ds.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
        hr(device->CreateDepthStencilState(&ds, &depth), "Model reverse-Z state failed");
        ds.DepthEnable = FALSE;
        ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
        hr(device->CreateDepthStencilState(&ds, &noDepth), "Bone overlay state failed");
    }
    void pose(ID3D11DeviceContext *context, const ModelPreview &model, std::span<const PreviewMatrix> skinning)
    {
        const bool enabled = !skinning.empty();
        if (enabled && skinning.size() != model.bones.size())
            throw Error("Pose palette differs from model skeleton");
        std::vector<PreviewMatrix> converted;
        converted.reserve(skinning.size());
        constexpr unsigned axes[] = {0, 1, 2};
        for (const auto &source : skinning)
        {
            for (float value : source)
                if (!std::isfinite(value))
                    throw Error("Pose matrix is not finite");
            PreviewMatrix target{};
            for (unsigned row = 0; row < 3; ++row)
            {
                for (unsigned col = 0; col < 3; ++col)
                    target[row * 4 + col] = source[axes[row] * 4 + axes[col]];
                target[row * 4 + 3] = source[axes[row] * 4 + 3];
            }
            converted.push_back(target);
        }
        auto lines = boneLines(model, skinning);
        if (lines.size() != boneVertices)
            throw Error("Pose bone topology differs from uploaded model");
        if (enabled)
        {
            if (!palette)
                throw Error("Model has no GPU bone palette");
            context->UpdateSubresource(palette.Get(), 0, nullptr, converted.data(), 0, 0);
        }
        if (bones && !lines.empty())
            context->UpdateSubresource(bones.Get(), 0, nullptr, lines.data(), 0, 0);
        poseEnabled = enabled;
    }
    // Effect-model instances: palette-only upload of an already validated, cached pose
    // (no bone-overlay rebuild). Empty = reference pose.
    void uploadPalette(ID3D11DeviceContext *context, std::span<const PreviewMatrix> skinning)
    {
        if (skinning.empty() || !palette)
        {
            poseEnabled = false;
            return;
        }
        context->UpdateSubresource(palette.Get(), 0, nullptr, skinning.data(), 0, 0);
        poseEnabled = true;
    }
    // Game pixel shader pass for one mesh (ReBuild's native path): the material's original PS with its textures, uber
    // constants and blend state, engine resources from NativeEngineState, VS/GS from NativeVertexStages over this
    // model's vertices. False (no game PS, or its stages still compiling) leaves the editor shader to draw it.
    static bool bindNative(ID3D11DeviceContext *context, const ModelMaterialBinding &binding,
                           const MaterialFrame *frame, bool active)
    {
        if (!frame || !frame->stages || !frame->engine || !frame->layout || !binding.native || binding.depth_only ||
            binding.shadow_only)
            return false;
        if (!frame->stages->bind(context, *binding.native, false, false))
            return false;
        if (!active)
        {
            context->IASetInputLayout(frame->layout);
            const UINT stride = 4, offset = 0;
            context->IASetVertexBuffers(1, 1, &frame->selected, &stride, &offset);
            frame->engine->invalidate();
        }
        binding.bind_blend(context);
        binding.bind_native(context);
        frame->engine->bind(context, *binding.native);
        return true;
    }
    size_t draw(ID3D11DeviceContext *context, const ModelPreview &model, const XMFLOAT4X4 &matrix, uint32_t lod,
                uint32_t skin, const std::map<uint32_t, uint32_t> &bodies, bool showBones,
                const MaterialFrame *frame = nullptr)
    {
        context->IASetInputLayout(layout.Get());
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        const UINT stride = sizeof(Vertex), offset = 0;
        context->IASetVertexBuffers(0, 1, vertices.GetAddressOf(), &stride, &offset);
        context->IASetIndexBuffer(indices.Get(), DXGI_FORMAT_R32_UINT, 0);
        context->VSSetShader(vertex.Get(), nullptr, 0);
        context->PSSetShader(pixel.Get(), nullptr, 0);
        context->GSSetShader(nullptr, nullptr, 0);
        context->RSSetState(shading == SceneShading::Wire ? wire.Get() : raster.Get());
        context->OMSetDepthStencilState(depth.Get(), 0);
        context->OMSetBlendState(nullptr, nullptr, UINT_MAX);
        context->VSSetConstantBuffers(0, 1, constants.GetAddressOf());
        context->PSSetConstantBuffers(0, 1, constants.GetAddressOf());
        ID3D11ShaderResourceView *skinResources[] = {paletteView.Get(), influenceView.Get()};
        context->VSSetShaderResources(8, 2, skinResources);
        size_t triangles = 0;
        // Consecutive game-shader meshes share the game pipeline; the editor pipeline and the PS slots both passes use
        // (b0, b2 lights, t4/s1 environment, blend) are restored once when an editor-shaded mesh follows or the model
        // ends.
        bool inNative = false;
        auto restoreEditor = [&] {
            ID3D11Buffer *none = nullptr;
            const UINT zero = 0;
            context->IASetVertexBuffers(1, 1, &none, &zero, &zero);
            context->IASetInputLayout(layout.Get());
            context->VSSetShader(vertex.Get(), nullptr, 0);
            context->GSSetShader(nullptr, nullptr, 0);
            context->PSSetShader(pixel.Get(), nullptr, 0);
            context->VSSetConstantBuffers(0, 1, constants.GetAddressOf());
            context->VSSetShaderResources(8, 2, skinResources);
            context->PSSetConstantBuffers(0, 1, constants.GetAddressOf());
            context->OMSetBlendState(nullptr, nullptr, UINT_MAX);
            if (frame->lights)
                context->PSSetConstantBuffers(2, 1, &frame->lights);
            context->PSSetShaderResources(4, 1, &frame->environment);
            context->PSSetSamplers(1, 1, &frame->environmentSampler);
            frame->engine->invalidate();
            inNative = false;
        };
        for (const auto &mesh : model.submeshes)
        {
            const auto selected = bodies.find(mesh.bodypart);
            if (!meshVisible || mesh.lod != lod ||
                mesh.bodymodel != (selected == bodies.end() ? 0 : selected->second))
                continue;
            size_t material = mesh.material_slot;
            if (!model.skin_families.empty())
            {
                if (skin >= model.skin_families.size() || material >= model.skin_families[skin].size())
                    throw Error("Model skin reference is outside the declared family");
                material = model.skin_families[skin][material];
            }
            const uint64_t identity = material < model.materials.size() && model.materials[material].guid
                                          ? model.materials[material].guid
                                          : material + 1;
            Constants values{};
            values.matrix = matrix;
            for (unsigned c = 0; c < 3; ++c)
                values.color[c] = .35f + float((identity >> (c * 8)) & 127) / 255;
            values.color[3] = 1;
            values.options[1] = poseEnabled ? 1.f : 0.f;
            if (frame)
            {
                XMStoreFloat4x4(&values.world, XMLoadFloat4x4(&matrix) * XMLoadFloat4x4(&frame->inverseReference));
                values.reference = frame->reference;
            }
            bool native = false;
            if (shading == SceneShading::Textured && material < materials.size() && materials[material])
            {
                const auto &binding = materials[material];
                if (frame)
                    binding.animate(context, frame->time);
                native = bindNative(context, binding, frame, inNative);
                if (!native)
                {
                    if (inNative)
                        restoreEditor();
                    binding.bind(context);
                }
            }
            else
            {
                if (inNative)
                    restoreEditor();
                clear_model_material(context);
            }
            context->UpdateSubresource(constants.Get(), 0, nullptr, &values, 0, 0);
            context->DrawIndexed(mesh.index_count, mesh.first_index, 0);
            triangles += mesh.index_count / 3;
            inNative = native;
        }
        if (inNative)
            restoreEditor();
        if (showBones && bones)
        {
            clear_model_material(context);
            Constants values{};
            values.matrix = matrix;
            values.color[0] = .2f;
            values.color[1] = 1;
            values.color[2] = .25f;
            values.color[3] = 1;
            values.options[0] = 1;
            context->UpdateSubresource(constants.Get(), 0, nullptr, &values, 0, 0);
            context->OMSetDepthStencilState(noDepth.Get(), 0);
            context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
            context->IASetVertexBuffers(0, 1, bones.GetAddressOf(), &stride, &offset);
            context->Draw(boneVertices, 0);
        }
        ID3D11ShaderResourceView *empty[2]{};
        context->VSSetShaderResources(8, 2, empty);
        return triangles;
    }
};
}
namespace rsr
{
class SceneEffectModels;
// Immutable static world: per chunk the submesh/material tables ModelGpu::draw reads (vertex data released after
// upload) and its GPU buffers.
struct SceneWorld
{
    struct Chunk
    {
        ModelPreview model;
        std::unique_ptr<scene_detail::ModelGpu> gpu;
    };
    std::vector<Chunk> chunks;
    std::shared_ptr<const void> owner;
    ID3D11Device *device = nullptr;
    std::size_t triangles = 0;
};
}
namespace rsr::scene_detail
{
struct State
{
    HWND window = nullptr, play = nullptr, restart = nullptr, loop = nullptr, cameraButton = nullptr,
         resetCamera = nullptr, seek = nullptr, bloom = nullptr, lodControl = nullptr, skinControl = nullptr,
         bonesControl = nullptr;
    DWORD thread = GetCurrentThreadId();
    SceneCreateOptions options;
    SceneStatus status;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<IDXGISwapChain> swap;
    ComPtr<ID3D11Texture2D> back;
    ComPtr<ID3D11RenderTargetView> target;
    ComPtr<ID3D11ShaderResourceView> canvas;
    ComPtr<ID3D11InfoQueue> debug;
    unsigned canvasWidth = 1, canvasHeight = 1;
    OrientationGrid grid;
    bool showGrid = false, showAxes = false;
    SceneBoneOverlay boneOverlay;
    EfctPreviewDraw::DepthSurface depth;
    EfctPreviewDraw::Renderer renderer;
    PreviewPostProcess post;
    PreviewLightingOptions lighting;
    struct SceneLightConstants
    {
        float eye[4], direction[4], key[4], ambient[4], environment[4];
    };
    ComPtr<ID3D11Buffer> lightConstants;
    // Game shader pass (ReBuild's native path) and the shared material clock; created once a drawn material has a
    // game PS.
    std::unique_ptr<map::NativeVertexStages> nativeStages;
    std::unique_ptr<map::NativeEngineState> nativeEngine;
    preview_studio::StudioCube studioCube; // reflections while no loaded package holds a cubemap
    ComPtr<ID3D11InputLayout> nativeLayout;
    ComPtr<ID3D11Buffer> nativeSelected;
    std::string nativeError;
    MaterialFrame materialFrame;
    bool nativeCompiling = false;
    void setCompiling(bool value)
    {
        if (value != nativeCompiling)
        {
            nativeCompiling = value;
            compiling_views().fetch_add(value ? 1 : -1);
        }
    }
    const std::chrono::steady_clock::time_point materialEpoch = std::chrono::steady_clock::now();
    void ensureNative();
    static bool hasNative(const std::vector<ModelMaterialBinding> &materials)
    {
        for (const auto &m : materials)
            if (m && m.native && !m.depth_only && !m.shadow_only)
                return true;
        return false;
    }
    GpuTexture gameEnvironment;
    const void *environmentOwner = nullptr;
    uint64_t cachedEnvironment = UINT64_MAX;
    std::string environmentError;
    struct EnvironmentAsset
    {
        const Package *package;
        const Asset *asset;
    };
    std::vector<EnvironmentAsset> environments;
    void updateEnvironment();
    // Borrowed Package spans/library are destroyed before this strong owner.
    std::shared_ptr<const void> owner;
    std::span<const Package> packages;
    std::shared_ptr<EfctMaterialLibrary> library;
    std::unique_ptr<ModelMaterialLibrary> modelLibrary;
    // Packages of actors that are not from the packages above, and their materials.
    std::shared_ptr<const std::vector<Package>> actorPackages;
    std::unique_ptr<ModelMaterialLibrary> actorLibrary;
    std::vector<EfctMaterialBinding> bindings;
    std::shared_ptr<const EfctProgram> program;
    EfctProgramInfo info;
    // Native EFCT runtime draw kinds without sprite/trail layers (efct_native_ops_render.h):
    // Render models instances use this viewer's model path (ModelGpu + ModelMaterialLibrary),
    // loaded by model path from the same RPak set; glow/strip are preview-owned textures for
    // Render light source glows and rope/decal layers whose material does not resolve.
    // Sequences come from the model's declared RSEQ list (model_animation_guids: direct, then ARIG);
    // native sequence indices are assumed to follow that order (unverified).
    struct EffectSequence
    {
        std::uint64_t guid = 0;
        const Package *package = nullptr;
        const Asset *asset = nullptr;
        AnimationInfo info;
    };
    struct EffectModel
    {
        std::shared_ptr<const ModelPreview> model;
        std::unique_ptr<ModelGpu> gpu;
        uint32_t lod = 0;
        std::string error;
        const Package *package = nullptr;
        const Asset *asset = nullptr;
        bool listed = false;
        std::vector<EffectSequence> sequences;
        std::map<std::string, int> named;
        std::map<int, std::shared_ptr<const AnimationClip>> clips;
        std::set<int> failed;
    };
    struct EffectPose
    {
        std::vector<PreviewMatrix> palette;
        std::uint64_t used = 0;
    };
    std::map<std::tuple<std::string, int, long long>, EffectPose> effectPoses;
    std::uint64_t effectPoseFrame = 0;
    static std::string sequenceKey(std::string text)
    {
        text = lower(text);
        std::replace(text.begin(), text.end(), '\\', '/');
        return text;
    }
    void listSequences(EffectModel &entry);
    // Operator-level lookup, resolved once per name at load:
    // activity -> first sequence with that activity (native: weighted random);
    // sequence name -> label/path match. Missing -> -1.
    int resolveSequence(EffectModel &entry, const std::string &activity, const std::string &name);
    const AnimationClip *effectClip(EffectModel &entry, int index);
    // Native cycle: rate>0 -> cycle = frac(time*rate/maxFrame), maxFrame =
    // Studio_MaxFrame = int(numframes-1+0.01) for numframes>1; always wraps.
    // Poses are cached per (model, sequence, 1/8 frame); all particles of a system share time.
    const std::vector<PreviewMatrix> *effectPose(EffectModel &entry, const std::string &name,
                                                 const EfctNativeDraw::Model &item);
    std::map<std::string, EffectModel> effectModels;
    ComPtr<ID3D11ShaderResourceView> efctGlow, efctStrip;
    void ensureEffectTextures();
    EffectModel &effectModel(const std::string &name);
    // set_scene_background_loading: effect models load on a worker and are drawn once they are there.
    bool backgroundLoading = false;
    std::shared_ptr<SceneEffectModels> effectLoader;
    std::shared_ptr<std::atomic<bool>> effectLoading; // of the effectLoader in use
    // The items that can be drawn now; the others are loaded.
    std::vector<EfctNativeDraw::Model> loadedEffectModels(const std::vector<EfctNativeDraw::Model> &items);
    void forgetEffectModels()
    {
        effectModels.clear();
        effectPoses.clear();
        effectLoader.reset();
        effectLoading.reset();
    }
    // Instances at particle transforms (basis forward/left/up, uniform scale) with their skin,
    // native-animated pose and bodypart (attr9 -> submodel 1); Source XYZ is swapped to preview
    // XZY like the particle geometry. Instances sharing a pose share one palette upload.
    size_t drawEffectModels(const std::vector<EfctNativeDraw::Model> &items, const XMMATRIX &viewProjection);
    std::shared_ptr<const ModelPreview> model, companion;
    std::unique_ptr<ModelGpu> modelGpu, companionGpu;
    std::uint32_t companionSkin = 0;
    const void *companionSkinModel = nullptr; // identity only, never dereferenced

    struct Actor
    {
        std::shared_ptr<const ModelPreview> model;
        std::unique_ptr<ModelGpu> gpu;
        PreviewMatrix world{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
        std::uint32_t lod = 0;
        std::size_t bones = 0;
        bool rigid = false, visible = true;
        std::vector<PreviewMatrix> palette;
        /* Source-space bounds of the posed vertices, measured on request and kept until the next pose. */
        std::array<float, 3> posedLow{}, posedHigh{};
        bool posedMeasured = false;
    };
    std::vector<Actor> actors;
    std::shared_ptr<const SceneWorld> world; // kept by release()/fail(): independent of the model snapshot
    std::map<uint32_t, uint32_t> bodies;
    bool showBones = false;
    alpha::CDXDrawData diagnostics;
    XMFLOAT4X4 overlayView{}, overlayProjection{};
    void updateDiagnostics();
    std::array<float, 3> center{};
    std::shared_ptr<const AnimationClip> adsClip, adsBase;
    std::vector<std::shared_ptr<const AnimationClip>> adsGrid;
    std::array<float, 2> adsParameters{};
    float adsWeight = 1;
    unsigned adsSelected = 0;
    alpha::AdsPoseSampler adsSampler;
    AnimationInfo adsSampleInfo;
    const AnimationClip *adsMotionClip = nullptr;
    float adsMotionTolerance = -1;
    int adsMotionBone = -2;
    void refreshAdsMotion();
    alpha::ViewmodelState viewmodel;
    std::array<float, 2> overlayOffset{}, overlaySize{};
    PreviewFreeRoam free;
    float orbitDistance = 25, orbitRoll = 0;
    bool threeQuarter = false;
    std::vector<PreviewMatrix> modelPalette;
    /* The bind pose as drawn: model_reference_root on every bone (bind limbs, mesh stood upright by the root from
     * the model's own sequence data). Empty when the model has no sequence to take its root from. */
    std::vector<PreviewMatrix> restPalette;
    /* Free-roam pose from data (set_scene_camera_pose): roll about the view axis (radians) and the vertical FOV
     * (radians, 0 = the preview default). User look/move, Frame and reset clear both. */
    float poseRoll = 0, poseFov = 0;
    bool dragging = false;
    int toolbarHeight = ToolbarHeight;
    POINT previous{};
    bool keys[256]{};
    std::uint32_t seed = 0;
    std::array<float, 3> particleLighting{1, 1, 1};
    float sizeScale = 1, brightness = 1;
    std::optional<SceneStill> still;
    std::array<float, 4> visualizationTint{1, 1, 1, 1};
    std::vector<EfctControlPoint> controlPoints; // of the shown effect, empty = all at the origin
    float background[4]{.01f, .01f, .01f, 1};
    std::chrono::steady_clock::time_point tick = std::chrono::steady_clock::now(), lastRender = tick;
    SceneEffectEfficiency effectEfficiency;
    SceneEffectVisibility effectVisibility = SceneEffectVisibility::visible;
    std::chrono::steady_clock::time_point canvasHeartbeat = tick, effectEvaluation{};
    void effectActivity(std::chrono::steady_clock::time_point now)
    {
        const bool active = program && effectEfficiency.enabled;
        const bool hidden = effectVisibility == SceneEffectVisibility::hidden ||
                            (options.offscreen ? std::chrono::duration<double>(now - canvasHeartbeat).count() >
                                                     effectEfficiency.idle_seconds
                                               : !IsWindowVisible(window));
        status.effect_sleeping = active && hidden && effectEfficiency.sleep_hidden;
        status.effect_throttled =
            active && !status.effect_sleeping && (hidden || effectVisibility == SceneEffectVisibility::uncertain);
    }
    explicit State(const SceneCreateOptions &value) : options(value) {}
    ~State()
    {
        setCompiling(false);
        KillTimer(window, 1);
        if (GetCapture() == window)
            ReleaseCapture();
        release();
        if (context && !options.offscreen)
        {
            context->ClearState();
            context->Flush();
        }
    }
    void epoch()
    {
        if (status.visibility_epoch == UINT64_MAX)
            throw Error("Scene visibility epoch exhausted");
        ++status.visibility_epoch;
    }
    void controls();
    void captions()
    {
        if (options.offscreen)
            return;
        EnableWindow(play, status.ready && !model);
        EnableWindow(restart, status.ready && !model);
        EnableWindow(loop, !model);
        EnableWindow(seek, !model);
        SetWindowTextW(play, status.playing ? L"Pause" : L"Play");
        SetWindowTextW(cameraButton, status.camera == SceneCameraMode::free_roam ? L"Orbit" : L"Free roam");
        if (status.window > 0)
            SendMessageW(seek, TBM_SETPOS, TRUE, LPARAM(std::clamp(status.time / status.window, 0., 1.) * 10000));
    }
    void layout();
    void modelControls()
    {
        if (options.offscreen)
        {
            resize();
            return;
        }
        for (auto control : {lodControl, skinControl, bonesControl})
            ShowWindow(control, model ? SW_SHOW : SW_HIDE);
        layout();
        resize();
        captions();
    }
    void initialize();
    void resize();
    void release();
    void fail(std::string reason);
    // Interactive framing only: reuse admitted render snapshots, not conservative authored bounds.
    // The coverage/probe pipeline keeps its existing camera and admission behavior.
    // FOV-aware fit of a preview-space box; shared by effect framing and scene actor framing.
    void fitBounds(const std::array<float, 3> &low, const std::array<float, 3> &high, float minimumDistance);
    // Frames every visible scene actor where it is drawn: its vertices through the current palette (world * pose).
    // Bind positions are not used directly, since a skeleton's bind space may differ from its posed space.
    void frameActors();
    void fitEffect(const SceneEffectFraming *known = nullptr);
    bool frameThreeQuarter();
    void cameraReset();
    void updateEye()
    {
        status.forward = free.Forward();
        if (status.camera == SceneCameraMode::orbit)
            for (size_t i = 0; i < 3; ++i)
                status.eye[i] = center[i] - status.forward[i] * orbitDistance;
        else
            status.eye = free.position;
    }
    void setTime(double time)
    {
        if (!std::isfinite(time))
            throw Error("Scene seek time is not finite");
        status.time = std::clamp(time, 0., std::max(0., status.window));
        tick = std::chrono::steady_clock::now();
        epoch();
        captions();
        InvalidateRect(window, nullptr, FALSE);
    }
    void cameraMode(SceneCameraMode mode);
    /* Places the free-roam camera at a Source-space origin looking along Source angles (pitch, yaw, roll in degrees).
       Roll is the signed angle, about the view axis, from the preview's level up vector to the Source up vector of
       those angles (Source AngleVectors), so it holds for any pitch and yaw. fov: Source FOV in degrees (horizontal at
       4:3, the engine convention also used by the first-person projection); 0 keeps the preview default. */
    void cameraPose(const std::array<float, 3> &origin, const std::array<float, 3> &angles, float fov = 0);
    void advance();
    SceneReadback draw(bool capture = false);
};
State &get(HWND window);
/* Hibernation gate: windowed views stop their 16 ms timer while ReBuild is active */
constexpr UINT kHibernateMessage = WM_APP + 0x51;
std::mutex &views_mutex();
std::vector<HWND> &windowed_views();
extern std::atomic<unsigned> parked_timers;
extern thread_local char creationError[320];
void creation_failure(const char *reason, DWORD code = 0) noexcept;
LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM w, LPARAM l);
}
