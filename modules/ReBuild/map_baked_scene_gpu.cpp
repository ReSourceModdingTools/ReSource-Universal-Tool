// Original shared-hardware baked irradiance renderer. No CPU scene rasterizer.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include "modules/ReBuild/map_baked_scene_gpu.hpp"
#include "modules/ReBuild/map_lightmap_format.hpp"
#include "engine/shader_compile_cache.hpp"
#include "engine/map_asset_preview.hpp"
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <thread>
namespace rsr::map
{
namespace
{
using Microsoft::WRL::ComPtr;
void need(bool good, const char *why)
{
    if (!good)
        throw Error(why);
}
void check(HRESULT hr, const char *text)
{
    if (FAILED(hr))
        throw Error(text);
}
struct Constants
{
    float eye[4], right[4], up[4], forward[4], projection[4], display[4];
};
bool finite(Vec3 p)
{
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z) &&
           std::max({std::abs(p.x), std::abs(p.y), std::abs(p.z)}) <= 1e8;
}
constexpr char shader[] = R"HLSL(
cbuffer Camera:register(b0){float4 eye;float4 right;float4 up;float4 forward;float4 projection;float4 display;};
cbuffer Material:register(b4){float4 baseTint;float4 emissionTint;float4 materialOptions;};
Texture2D albedoMap:register(t0);Texture2D emissionMap:register(t2);SamplerState materialSampler:register(s0);
Texture2D opacityMap:register(t29); // opacity multiply, material flags 8192
Texture2D<float4> irradiance:register(t6);SamplerState atlasSampler:register(s3);
struct I{float3 position:POSITION;float3 normal:NORMAL;float2 uv:TEXCOORD0;float2 lightmap:TEXCOORD1;};
struct O{float4 position:SV_POSITION;float2 uv:TEXCOORD0;float2 lightmap:TEXCOORD1;};
O vs(I v){O o;float3 p=v.position-eye.xyz;float z=dot(p,forward.xyz);
o.position=float4(dot(p,right.xyz)*projection.x,dot(p,up.xyz)*projection.y,z*projection.z+projection.w,z);o.uv=v.uv;
o.lightmap=v.lightmap;return o;}
float3 srgb(float3 value){value=max(value,0);return lerp(1.055*pow(value,1/2.4)-.055,12.92*value,value<=.0031308);}
float4 ps(O v):SV_Target{
 float3 energy=irradiance.Sample(atlasSampler,v.lightmap).rgb;
 uint flags=(uint)materialOptions.x;float4 albedo=float4(.5,.5,.5,1);
 if(display.z<.5&&(flags&1)){albedo=albedoMap.Sample(materialSampler,v.uv)*baseTint;
 if(flags&8192)albedo.a*=opacityMap.Sample(materialSampler,v.uv).r;
 if(materialOptions.y>=0)clip(albedo.a-materialOptions.y);}
 // No studio key/fill, point lights, cubemap or normal-driven light is added:
 // the sampled native bake is the illumination source, exactly once.
 float3 color=display.z>.5?energy:albedo.rgb*energy;
 if(display.z<.5){if(flags&32){float mask=(flags&64)?emissionMap.Sample(materialSampler,v.uv).r:albedo.a;
 color=lerp(color,albedo.rgb*emissionTint.rgb,saturate(mask));}
 if(flags&4)color+=emissionMap.Sample(materialSampler,v.uv).rgb*emissionTint.rgb;}
 color*=exp2(display.x);if(display.y>.5)color=color/(1+color);return float4(srgb(saturate(color)),1);
}
)HLSL";
}
struct MapBakedSceneCanvas::Impl
{
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    std::thread::id owner = std::this_thread::get_id();
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11InputLayout> layout;
    ComPtr<ID3D11Buffer> constants, fallback, vertices;
    ComPtr<ID3D11RasterizerState> raster;
    ComPtr<ID3D11DepthStencilState> depth_state;
    ComPtr<ID3D11SamplerState> sampler;
    std::vector<ComPtr<ID3D11ShaderResourceView>> pages;
    std::shared_ptr<const BakedSceneSnapshot> scene;
    ComPtr<ID3D11Texture2D> output, multisampled, depth;
    ComPtr<ID3D11RenderTargetView> target, msaa_target;
    ComPtr<ID3D11DepthStencilView> depth_view;
    ComPtr<ID3D11ShaderResourceView> image;
    unsigned width{}, height{}, samples{1};
    BakedSceneGpuStatus status;
    void thread() const
    {
        need(owner == std::this_thread::get_id(), "Baked scene renderer must stay on its owning UI/device thread");
    }
    explicit Impl(ID3D11Device *input) : device(input)
    {
        need(input != nullptr, "Baked scene preview requires a hardware D3D11 device");
        need(input->GetFeatureLevel() >= D3D_FEATURE_LEVEL_11_0, "Baked scene preview requires feature level11");
        input->GetImmediateContext(&context);
        ComPtr<ID3DBlob> vb, pb, error;
        auto compile = [&](const char *entry, const char *profile, ComPtr<ID3DBlob> &code) {
            const auto hr =
                rsr::compile_shader_cached(shader, sizeof(shader) - 1, "ReSource baked scene", nullptr, nullptr, entry,
                                           profile, D3DCOMPILE_ENABLE_STRICTNESS, 0, &code, &error);
            if (FAILED(hr))
            {
                std::string text = "Baked scene shader compilation failed";
                if (error)
                    text.append(static_cast<const char *>(error->GetBufferPointer()),
                                std::min<std::size_t>(2048, error->GetBufferSize()));
                throw Error(text);
            }
        };
        compile("vs", "vs_4_0", vb);
        compile("ps", "ps_4_0", pb);
        check(input->CreateVertexShader(vb->GetBufferPointer(), vb->GetBufferSize(), nullptr, &vs),
              "Create baked scene vertex shader");
        check(input->CreatePixelShader(pb->GetBufferPointer(), pb->GetBufferSize(), nullptr, &ps),
              "Create baked scene pixel shader");
        D3D11_INPUT_ELEMENT_DESC attributes[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 1, DXGI_FORMAT_R32G32_FLOAT, 0, 32, D3D11_INPUT_PER_VERTEX_DATA, 0}};
        check(input->CreateInputLayout(attributes, 4, vb->GetBufferPointer(), vb->GetBufferSize(), &layout),
              "Create baked scene input layout");
        D3D11_BUFFER_DESC cb{};
        cb.ByteWidth = sizeof(Constants);
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        check(input->CreateBuffer(&cb, nullptr, &constants), "Create baked scene constants");
        const float fallback_data[] = {1, 1, 1, 1, 0, 0, 0, 0, 0, -1, 0, 1};
        cb.ByteWidth = sizeof(fallback_data);
        cb.Usage = D3D11_USAGE_IMMUTABLE;
        D3D11_SUBRESOURCE_DATA data{fallback_data, 0, 0};
        check(input->CreateBuffer(&cb, &data, &fallback), "Create baked scene fallback material");
        D3D11_RASTERIZER_DESC rs{};
        rs.FillMode = D3D11_FILL_SOLID;
        rs.CullMode = D3D11_CULL_NONE;
        rs.DepthClipEnable = TRUE;
        rs.MultisampleEnable = TRUE;
        check(input->CreateRasterizerState(&rs, &raster), "Create baked scene raster state");
        D3D11_DEPTH_STENCIL_DESC ds{};
        ds.DepthEnable = TRUE;
        ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
        ds.DepthFunc = D3D11_COMPARISON_LESS;
        check(input->CreateDepthStencilState(&ds, &depth_state), "Create baked scene depth state");
        D3D11_SAMPLER_DESC ss{};
        ss.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
        ss.AddressU = ss.AddressV = ss.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        ss.MaxLOD = 0;
        check(input->CreateSamplerState(&ss, &sampler), "Create baked scene atlas sampler");
    }
    void resize(unsigned w, unsigned h)
    {
        if (width == w && height == h)
            return;
        need(w && h && w <= D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION && h <= D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION,
             "Baked scene viewport exceeds the D3D11 texture dimension");
        D3D11_TEXTURE2D_DESC td{};
        td.Width = w;
        td.Height = h;
        td.MipLevels = td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        ComPtr<ID3D11Texture2D> color, msaa, z;
        ComPtr<ID3D11RenderTargetView> color_target, multi_target;
        ComPtr<ID3D11ShaderResourceView> color_view;
        ComPtr<ID3D11DepthStencilView> z_view;
        check(device->CreateTexture2D(&td, nullptr, &color), "Create baked preview color");
        check(device->CreateRenderTargetView(color.Get(), nullptr, &color_target), "Create baked preview target");
        check(device->CreateShaderResourceView(color.Get(), nullptr, &color_view), "Create baked preview image");
        unsigned chosen = 1;
        for (unsigned count : {4u, 2u, 1u})
        {
            if (std::uint64_t(w) * h * count * 8 >
                std::uint64_t(D3D11_REQ_RESOURCE_SIZE_IN_MEGABYTES_EXPRESSION_A_TERM) * 1024 * 1024)
                continue; /* per-resource size every D3D11 device guarantees */
            UINT cq{}, dq{};
            if (count > 1 &&
                (FAILED(device->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM, count, &cq)) ||
                 FAILED(device->CheckMultisampleQualityLevels(DXGI_FORMAT_D24_UNORM_S8_UINT, count, &dq)) || !cq ||
                 !dq))
                continue;
            auto desc = td;
            desc.SampleDesc.Count = count;
            desc.BindFlags = D3D11_BIND_RENDER_TARGET;
            if (count > 1)
            {
                if (FAILED(device->CreateTexture2D(&desc, nullptr, &msaa)) ||
                    FAILED(device->CreateRenderTargetView(msaa.Get(), nullptr, &multi_target)))
                    continue;
            }
            desc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
            desc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
            if (FAILED(device->CreateTexture2D(&desc, nullptr, &z)) ||
                FAILED(device->CreateDepthStencilView(z.Get(), nullptr, &z_view)))
            {
                if (count == 1)
                    throw Error("Create baked preview depth buffer");
                continue;
            }
            chosen = count;
            break;
        }
        need(z_view != nullptr, "Baked preview depth allocation unavailable");
        output = std::move(color);
        target = std::move(color_target);
        image = std::move(color_view);
        multisampled = chosen > 1 ? std::move(msaa) : nullptr;
        msaa_target = chosen > 1 ? std::move(multi_target) : nullptr;
        depth = std::move(z);
        depth_view = std::move(z_view);
        samples = chosen;
        width = w;
        height = h;
    }
};
MapBakedSceneCanvas::MapBakedSceneCanvas(ID3D11Device *device) : impl(std::make_unique<Impl>(device)) {}
MapBakedSceneCanvas::~MapBakedSceneCanvas() = default;
const BakedSceneGpuStatus &MapBakedSceneCanvas::status() const
{
    return impl->status;
}
void MapBakedSceneCanvas::set_scene(std::shared_ptr<const BakedSceneSnapshot> scene)
{
    auto &s = *impl;
    s.thread();
    need(scene && scene->lighting.structural_ready && !scene->vertices.empty() &&
             scene->vertices.size() * sizeof(scene->vertices[0]) <=
                 std::size_t(D3D11_REQ_RESOURCE_SIZE_IN_MEGABYTES_EXPRESSION_A_TERM) * 1024 * 1024,
         "Invalid baked GPU scene admission");
    if (s.scene == scene)
        return;
    std::size_t expected = 0;
    for (const auto &range : scene->ranges)
    {
        need(range.first == expected && range.count && range.count % 3 == 0 &&
                 range.count <= scene->vertices.size() - expected && range.page < scene->lighting.pages.size() &&
                 range.material < scene->materials.requirements.size(),
             "Baked GPU source ranges are not a complete ordered profile");
        expected += range.count;
    }
    need(expected == scene->vertices.size(), "Baked GPU source leaves unused vertices");
    for (const auto &vertex : scene->vertices)
    {
        for (float value : vertex.position)
            need(std::isfinite(value) && std::abs(value) <= 1e7, "Invalid baked GPU position");
        for (float value : vertex.normal)
            need(std::isfinite(value) && std::abs(value) <= 1e7, "Invalid baked GPU normal");
        for (float value : vertex.uv)
            need(std::isfinite(value) && std::abs(value) <= 1e7, "Invalid baked GPU material UV");
        for (float value : vertex.lightmap_uv)
            need(std::isfinite(value) && value >= 0 && value <= 1, "Invalid baked GPU secondary UV");
    }
    ComPtr<ID3D11Buffer> geometry;
    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth = UINT(scene->vertices.size() * sizeof(BakedSceneVertex));
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA data{scene->vertices.data(), 0, 0};
    check(s.device->CreateBuffer(&desc, &data, &geometry), "Upload baked scene vertices");
    std::vector<ComPtr<ID3D11ShaderResourceView>> pages;
    pages.reserve(scene->lighting.pages.size());
    // A page is 1 texture; its extent is bounded by the format (lightmap_format), the upload by the device.
    const auto page_extent = lightmap_format().max_page_dimension;
    for (const auto &page : scene->lighting.pages)
    {
        const auto count = std::size_t(page.width) * page.height;
        need(page.width && page.height && page.width <= page_extent && page.height <= page_extent &&
                 count == page.linear.size(),
             "Baked GPU lightmap page extent invalid");
        std::vector<std::array<float, 4>> rgba;
        rgba.reserve(count);
        for (const auto &pixel : page.linear)
        {
            for (float value : pixel)
                need(std::isfinite(value) && value >= 0, "Invalid baked GPU HDR irradiance");
            rgba.push_back({pixel[0], pixel[1], pixel[2], 1});
        }
        D3D11_TEXTURE2D_DESC td{};
        td.Width = page.width;
        td.Height = page.height;
        td.MipLevels = td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_IMMUTABLE;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA pixels{rgba.data(), UINT(page.width) * 16, 0};
        ComPtr<ID3D11Texture2D> texture;
        ComPtr<ID3D11ShaderResourceView> view;
        check(s.device->CreateTexture2D(&td, &pixels, &texture), "Upload baked HDR atlas");
        check(s.device->CreateShaderResourceView(texture.Get(), nullptr, &view), "Create baked HDR atlas view");
        pages.push_back(std::move(view));
    }
    s.vertices = std::move(geometry);
    s.pages = std::move(pages);
    s.scene = std::move(scene);
}
ID3D11ShaderResourceView *MapBakedSceneCanvas::render(unsigned w, unsigned h, const BakedSceneView &view)
{
    auto &s = *impl;
    s.thread();
    need(s.scene != nullptr, "Load a baked scene before rendering");
    need(finite(view.eye) && finite(view.right) && finite(view.up) && finite(view.forward) &&
             std::abs(length(view.right) - 1) < .001 && std::abs(length(view.up) - 1) < .001 &&
             std::abs(length(view.forward) - 1) < .001 && std::abs(dot(view.right, view.up)) < .001 &&
             std::abs(dot(view.right, view.forward)) < .001 && std::abs(dot(view.up, view.forward)) < .001 &&
             std::isfinite(view.exposure) && std::abs(view.exposure) <= 8,
         "Invalid baked camera/display parameters");
    check(s.device->GetDeviceRemovedReason(), "Baked preview graphics device unavailable");
    ID3D11ShaderResourceView *empty[7]{};
    s.context->PSSetShaderResources(0, 7, empty);
    s.context->OMSetRenderTargets(0, nullptr, nullptr);
    s.resize(w, h);
    auto *rt = s.samples > 1 ? s.msaa_target.Get() : s.target.Get();
    const float bg[] = {.055f, .071f, .086f, 1};
    s.context->OMSetRenderTargets(1, &rt, s.depth_view.Get());
    s.context->ClearRenderTargetView(rt, bg);
    s.context->ClearDepthStencilView(s.depth_view.Get(), D3D11_CLEAR_DEPTH, 1, 0);
    s.context->OMSetBlendState(nullptr, nullptr, ~0u);
    s.context->OMSetDepthStencilState(s.depth_state.Get(), 0);
    D3D11_VIEWPORT viewport{0, 0, float(w), float(h), 0, 1};
    s.context->RSSetViewports(1, &viewport);
    s.context->RSSetState(s.raster.Get());
    s.context->IASetInputLayout(s.layout.Get());
    s.context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    UINT stride = sizeof(BakedSceneVertex), offset = 0;
    auto *vertices = s.vertices.Get();
    s.context->IASetVertexBuffers(0, 1, &vertices, &stride, &offset);
    s.context->VSSetShader(s.vs.Get(), nullptr, 0);
    s.context->PSSetShader(s.ps.Get(), nullptr, 0);
    s.context->GSSetShader(nullptr, nullptr, 0);
    s.context->HSSetShader(nullptr, nullptr, 0);
    s.context->DSSetShader(nullptr, nullptr, 0);
    const auto &eye = view.eye;
    const auto &right = view.right;
    const auto &up = view.up;
    const auto &forward = view.forward;
    const float z = 131072.f / (131072.f - 1);
    Constants constants{{float(eye.x), float(eye.y), float(eye.z), 0},
                        {float(right.x), float(right.y), float(right.z), 0},
                        {float(up.x), float(up.y), float(up.z), 0},
                        {float(forward.x), float(forward.y), float(forward.z), 0},
                        {1.7320508f * float(h) / w, 1.7320508f, z, -z},
                        {view.exposure, view.tonemap ? 1.f : 0.f, view.irradiance_only ? 1.f : 0.f, 0}};
    s.context->UpdateSubresource(s.constants.Get(), 0, nullptr, &constants, 0, 0);
    auto *cb = s.constants.Get();
    s.context->VSSetConstantBuffers(0, 1, &cb);
    s.context->PSSetConstantBuffers(0, 1, &cb);
    auto *sampler = s.sampler.Get();
    s.context->PSSetSamplers(3, 1, &sampler);
    s.status = {};
    unsigned requests = 0;
    for (const auto &range : s.scene->ranges)
    {
        const auto &requirement = s.scene->materials.requirements[range.material];
        const auto *material = map_assets_get_material_guid(requirement.guid);
        if (!view.irradiance_only && !material && requests < 8)
        {
            const auto status = map_assets_status(requirement.asset_path, MapAssetKind::Material);
            if (!status.requested && !status.pending && map_assets_request_material_guid(requirement.guid))
                ++requests;
            material = map_assets_get_material_guid(requirement.guid);
        }
        if (!view.irradiance_only && material && *material && material->texture_view())
        {
            material->bind_map(s.context.Get(), 4);
            ++s.status.textured_ranges;
        }
        else
        {
            ID3D11ShaderResourceView *none[4]{};
            s.context->PSSetShaderResources(0, 4, none);
            auto *fallback = s.fallback.Get();
            s.context->PSSetConstantBuffers(4, 1, &fallback);
            if (!view.irradiance_only)
                ++s.status.missing_albedo_ranges;
        }
        s.context->OMSetBlendState(nullptr, nullptr, ~0u);
        auto *page = s.pages[range.page].Get();
        s.context->PSSetShaderResources(6, 1, &page);
        s.context->Draw(range.count, range.first);
        ++s.status.material_ranges;
    }
    s.context->OMSetRenderTargets(0, nullptr, nullptr);
    s.context->PSSetShaderResources(0, 7, empty);
    if (s.samples > 1)
        s.context->ResolveSubresource(s.output.Get(), 0, s.multisampled.Get(), 0, DXGI_FORMAT_R8G8B8A8_UNORM);
    return s.image.Get();
}
}
