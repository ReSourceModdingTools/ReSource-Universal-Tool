// Original shared-device, bounded local directional depth pass and PCF receiver.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include "engine/map_viewport_shadow.hpp"
#include "formats/settings.hpp"
#include "engine/shader_compile_cache.hpp"
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <thread>
namespace rsr
{
namespace
{
using map::Vec3;
using Microsoft::WRL::ComPtr;
void need(bool good, const char *why)
{
    if (!good)
        throw std::runtime_error(why);
}
void check(HRESULT hr, const char *why)
{
    if (FAILED(hr))
        throw std::runtime_error(std::string(why) + " (HRESULT " + std::to_string(unsigned(hr)) + ")");
}
struct Constants
{
    std::array<float, 4> x{}, y{}, z{}, options{}, drag{};
};
static_assert(sizeof(Constants) == 80);
bool finite(Vec3 p)
{
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
}
Vec3 sun_axis(Vec3 v)
{
    const auto l = map::length(v);
    if (!(l > 1e-6) || !std::isfinite(l))
        return map::normalized(Vec3{-.45, -.65, 1});
    v = v * (1 / l);
    if (std::abs(v.z) > .999)
        v = map::normalized(Vec3{v.x + .002, v.y + .001, v.z});
    return v;
}
Constants constants(const MapViewportShadowRequest &request)
{
    const auto light = sun_axis(request.light), right = map::normalized(map::cross({0, 0, 1}, light)),
               up = map::cross(light, right);
    const auto extent = request.half_extent;
    Constants c;
    c.x = {float(right.x / extent), float(right.y / extent), float(right.z / extent),
           float(-map::dot(request.center, right) / extent)};
    c.y = {float(up.x / extent), float(up.y / extent), float(up.z / extent),
           float(-map::dot(request.center, up) / extent)};
    c.z = {float(-light.x / (2 * extent)), float(-light.y / (2 * extent)), float(-light.z / (2 * extent)),
           float(.5 + map::dot(request.center, light) / (2 * extent))};
    c.options = {1, 1.f / request.resolution, .00015f, .0015f};
    c.drag = {float(request.drag.x), float(request.drag.y), float(request.drag.z), float(request.pcf_radius)};
    return c;
}
std::uint64_t mix(std::uint64_t seed, std::uint64_t value)
{
    seed ^= value + 0x9e3779b97f4a7c15ull + (seed << 6) + (seed >> 2);
    return seed;
}
Vec3 stable_center(Vec3 center, double extent, unsigned resolution, Vec3 sun)
{
    const auto light = sun_axis(sun), right = map::normalized(map::cross({0, 0, 1}, light)),
               up = map::cross(light, right);
    const auto step = 8 * extent / resolution;
    auto snapped = [&](Vec3 axis) {
        return std::round(map::dot(center, axis) / step) * step;
    };
    return right * snapped(right) + up * snapped(up) + light * snapped(light);
}
// Casters whose world AABB projects to under min_texels shadow texels on both light-space axes cannot change a PCF tap
// meaningfully.
bool tiny(const MapViewportShadowRange &range, const Constants &c, unsigned resolution, double min_texels)
{
    if (!range.has_bounds || min_texels <= 0)
        return false;
    const auto half = (range.maximum - range.minimum) * .5;
    for (unsigned i = 0; i < 2; ++i)
    {
        const auto &axis = i == 0 ? c.x : c.y;
        const double radius = std::abs(axis[0]) * half.x + std::abs(axis[1]) * half.y + std::abs(axis[2]) * half.z;
        if (radius * resolution >= min_texels)
            return false;
    }
    return true;
}
bool outside(const MapViewportShadowRange &range, const Constants &c, Vec3 drag)
{
    if (!range.has_bounds)
        return false;
    const auto lo = map::Vec3{std::min(range.minimum.x, range.minimum.x + drag.x),
                              std::min(range.minimum.y, range.minimum.y + drag.y),
                              std::min(range.minimum.z, range.minimum.z + drag.z)},
               hi = map::Vec3{std::max(range.maximum.x, range.maximum.x + drag.x),
                              std::max(range.maximum.y, range.maximum.y + drag.y),
                              std::max(range.maximum.z, range.maximum.z + drag.z)};
    const auto center = (lo + hi) * .5, half = (hi - lo) * .5;
    for (unsigned i = 0; i < 3; ++i)
    {
        const auto &axis = i == 0 ? c.x : i == 1 ? c.y : c.z;
        const auto p = axis[0] * center.x + axis[1] * center.y + axis[2] * center.z + axis[3];
        const auto radius = std::abs(axis[0]) * half.x + std::abs(axis[1]) * half.y + std::abs(axis[2]) * half.z;
        if (p + radius < (i == 2 ? 0. : -1.) || p - radius > 1)
            return true;
    }
    return false;
}
}
struct MapViewportShadow::Impl
{
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11Texture2D> depth;
    ComPtr<ID3D11DepthStencilView> depth_view;
    ComPtr<ID3D11ShaderResourceView> depth_texture;
    ComPtr<ID3D11VertexShader> vertex;
    ComPtr<ID3D11PixelShader> pixel;
    ComPtr<ID3D11InputLayout> layout;
    ComPtr<ID3D11Buffer> buffer, fallback_material;
    ComPtr<ID3D11DepthStencilState> depth_state;
    ComPtr<ID3D11RasterizerState> raster;
    ComPtr<ID3D11SamplerState> comparison;
    struct Caster
    {
        MapViewportShadowRange range;
        ModelMaterialBinding material;
        bool bound{};
    };
    std::vector<Caster> casters;
    std::uint64_t ranges_key{}, content_key{}, draw_content{};
    const MapViewportShadowRange *ranges_data{};
    std::size_t ranges_size{}, transparent{};
    bool has_ranges{};
    MapViewportShadowStatus status;
    Constants current;
    std::uint64_t cache{}, last_frame{};
    bool has_cache{}, has_frame{}, uploaded_enabled{}, constants_uploaded{};
    MapViewportShadowRequest drawn_request;
    std::chrono::steady_clock::time_point last_render{};
    std::thread::id owner = std::this_thread::get_id();
    void check_thread()
    {
        need(std::this_thread::get_id() == owner, "Studio shadow service must stay on its owning render thread");
    }
    void resize(unsigned resolution)
    {
        ComPtr<ID3D11Texture2D> texture;
        ComPtr<ID3D11DepthStencilView> target;
        ComPtr<ID3D11ShaderResourceView> sampling;
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = desc.Height = resolution;
        desc.MipLevels = desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R32_TYPELESS;
        desc.SampleDesc.Count = 1;
        desc.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
        check(device->CreateTexture2D(&desc, nullptr, &texture), "Allocate bounded studio shadow depth");
        D3D11_DEPTH_STENCIL_VIEW_DESC dv{};
        dv.Format = DXGI_FORMAT_D32_FLOAT;
        dv.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
        check(device->CreateDepthStencilView(texture.Get(), &dv, &target), "Create studio shadow target");
        D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
        sv.Format = DXGI_FORMAT_R32_FLOAT;
        sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        sv.Texture2D.MipLevels = 1;
        check(device->CreateShaderResourceView(texture.Get(), &sv, &sampling), "Create studio shadow sampling view");
        depth = std::move(texture);
        depth_view = std::move(target);
        depth_texture = std::move(sampling);
        status.resolution = resolution;
        has_cache = false;
    }
};
MapViewportShadow::MapViewportShadow(ID3D11Device *device) : impl(std::make_unique<Impl>())
{
    need(device != nullptr, "Studio shadow preview requires a D3D11 device");
    impl->device = device;
    device->GetImmediateContext(&impl->context);
    need(device->GetFeatureLevel() >= D3D_FEATURE_LEVEL_11_0, "Studio shadow preview requires feature level 11");
    UINT support{};
    check(device->CheckFormatSupport(DXGI_FORMAT_R32_FLOAT, &support), "Check shadow sampling support");
    need((support & D3D11_FORMAT_SUPPORT_SHADER_SAMPLE_COMPARISON) != 0,
         "GPU does not support R32 comparison shadow sampling");
    impl->resize(1024);
    constexpr char source[] = R"HLSL(
cbuffer Shadow:register(b5){float4 shadowAxisX;float4 shadowAxisY;float4 shadowAxisZ;float4 shadowOptions;
float4 shadowDrag;};
cbuffer Material:register(b4){float4 baseTint;float4 emissiveTint;float4 materialOptions;};
Texture2D albedoMap:register(t0);Texture2D opacityMap:register(t29);SamplerState materialSampler:register(s0);
// coverage = albedo.a (x opacity multiply r when material flags 8192)
float coverage(float2 uv){float a=albedoMap.Sample(materialSampler,uv).a;
return ((uint)materialOptions.x&8192)?a*opacityMap.Sample(materialSampler,uv).r:a;}
struct Input{float3 position:POSITION;float selected:TEXCOORD0;float2 uv:TEXCOORD2;};
struct Output{float4 position:SV_POSITION;float2 uv:TEXCOORD0;};
Output vs(Input i){Output o;float4 p=float4(i.position+shadowDrag.xyz*i.selected,1);
o.position=float4(dot(p,shadowAxisX),dot(p,shadowAxisY),dot(p,shadowAxisZ),1);o.uv=i.uv;return o;}
void ps(Output i){
if(((uint)materialOptions.x&1)&&materialOptions.y>=0)clip(coverage(i.uv)*baseTint.a-materialOptions.y);
}
)HLSL";
    auto compile = [&](const char *entry, const char *profile) {
        ComPtr<ID3DBlob> blob, error;
        const auto hr =
            rsr::compile_shader_cached(source, sizeof(source) - 1, "ReSource studio shadow", nullptr, nullptr, entry,
                                       profile, D3DCOMPILE_ENABLE_STRICTNESS, 0, &blob, &error);
        if (FAILED(hr))
            throw std::runtime_error(std::string("Studio shadow shader compilation failed: ") +
                                     (error ? std::string(static_cast<const char *>(error->GetBufferPointer()),
                                                          std::min<std::size_t>(2048, error->GetBufferSize()))
                                            : std::to_string(unsigned(hr))));
        return blob;
    };
    auto vs = compile("vs", "vs_4_0"), ps = compile("ps", "ps_4_0");
    check(device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &impl->vertex),
          "Create studio shadow vertex shader");
    check(device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &impl->pixel),
          "Create studio shadow alpha shader");
    const D3D11_INPUT_ELEMENT_DESC elements[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 2, DXGI_FORMAT_R32G32_FLOAT, 0, 40, D3D11_INPUT_PER_VERTEX_DATA, 0}};
    check(device->CreateInputLayout(elements, 3, vs->GetBufferPointer(), vs->GetBufferSize(), &impl->layout),
          "Create studio shadow vertex layout");
    D3D11_BUFFER_DESC cb{};
    cb.ByteWidth = sizeof(Constants);
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    check(device->CreateBuffer(&cb, nullptr, &impl->buffer), "Create studio shadow constants");
    const float fallback[] = {1, 1, 1, 1, 0, 0, 0, 0, 0, -1, 0, 1};
    cb.ByteWidth = sizeof(fallback);
    cb.Usage = D3D11_USAGE_IMMUTABLE;
    D3D11_SUBRESOURCE_DATA data{fallback, 0, 0};
    check(device->CreateBuffer(&cb, &data, &impl->fallback_material), "Create studio shadow fallback material");
    D3D11_DEPTH_STENCIL_DESC ds{};
    ds.DepthEnable = TRUE;
    ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    ds.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
    check(device->CreateDepthStencilState(&ds, &impl->depth_state), "Create studio shadow depth state");
    D3D11_RASTERIZER_DESC raster{};
    raster.FillMode = D3D11_FILL_SOLID;
    raster.CullMode = D3D11_CULL_NONE;
    raster.DepthClipEnable = TRUE;
    raster.DepthBias = 32;
    raster.SlopeScaledDepthBias = 1;
    check(device->CreateRasterizerState(&raster, &impl->raster), "Create studio shadow rasterizer");
    D3D11_SAMPLER_DESC sampler{};
    sampler.Filter = D3D11_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_BORDER;
    for (auto &channel : sampler.BorderColor)
        channel = 1;
    sampler.ComparisonFunc = D3D11_COMPARISON_LESS_EQUAL;
    sampler.MaxLOD = D3D11_FLOAT32_MAX;
    check(device->CreateSamplerState(&sampler, &impl->comparison), "Create studio shadow comparison sampler");
}
MapViewportShadow::~MapViewportShadow() = default;
bool MapViewportShadow::update(std::span<const MapViewportShadowPage> pages,
                               std::span<const MapViewportShadowRange> ranges, const MapViewportShadowRequest &request,
                               std::string &error)
{
    error.clear();
    if (std::this_thread::get_id() != impl->owner)
    {
        error = "Studio shadow service must stay on its owning render thread";
        return false;
    }
    impl->status.ready = false;
    impl->status.cache_hit = impl->status.deferred = false;
    try
    {
        /* each page is bounded by its own buffers (count*stride<=ByteWidth below); casters are 1 draw each, so no range
         * cap */
        need(!pages.empty(), "Studio shadow geometry is missing");
        need(finite(request.center) && finite(request.drag) && std::isfinite(request.half_extent) &&
                 request.half_extent >= 64 && request.half_extent <= 16384,
             "Studio shadow range/center/drag is outside finite bounds");
        need(request.resolution >= 256 && request.resolution <= 4096 && std::has_single_bit(request.resolution) &&
                 request.update_hz <= 120 && request.pcf_radius <= 2 && request.vertex_stride >= 48 &&
                 request.vertex_stride <= 2048 && request.vertex_stride % 4 == 0,
             "Studio shadow quality is outside bounded resolution/rate/filter limits");
        // RSR_SHADOW_ALWAYS=1 re-renders every frame (profiling the full depth pass); RSR_SHADOW_TINY=0 keeps sub-texel
        // casters.
        static const bool always = [] {
            const char *v = rsr::env_setting("RSR_SHADOW_ALWAYS");
            return v && v[0] == '1';
        }();
        static const double tiny_texels = [] {
            const char *v = rsr::env_setting("RSR_SHADOW_TINY");
            return v ? std::atof(v) : 1.5;
        }();
        const bool force = request.force_update || always;
        auto effective = request;
        effective.center = stable_center(request.center, request.half_extent, request.resolution, request.light);
        auto ranges_key = mix(request.geometry_stamp, request.material_stamp);
        for (const auto &page : pages)
        {
            ranges_key = mix(ranges_key, reinterpret_cast<std::uintptr_t>(page.vertices));
            ranges_key = mix(ranges_key, reinterpret_cast<std::uintptr_t>(page.indices));
            ranges_key = mix(ranges_key, page.count);
        }
        ranges_key = mix(ranges_key, request.vertex_stride);
        const bool refresh = !impl->has_ranges || !request.geometry_stamp || impl->ranges_key != ranges_key ||
                             impl->ranges_data != ranges.data() || impl->ranges_size != ranges.size();
        if (refresh)
        {
            for (const auto &page : pages)
            {
                if (!page.count)
                    continue;
                need(page.vertices, "Studio shadow geometry page is missing");
                D3D11_BUFFER_DESC desc{};
                page.vertices->GetDesc(&desc);
                need((desc.BindFlags & D3D11_BIND_VERTEX_BUFFER) &&
                         std::uint64_t(page.indices ? 1u : page.count) * request.vertex_stride <= desc.ByteWidth,
                     "Studio shadow vertex buffer extent/stride mismatch");
                if (page.indices)
                {
                    page.indices->GetDesc(&desc);
                    need((desc.BindFlags & D3D11_BIND_INDEX_BUFFER) &&
                             std::uint64_t(page.count) * sizeof(UINT) <= desc.ByteWidth,
                         "Studio shadow index buffer extent mismatch");
                }
            }
            std::vector<Impl::Caster> casters;
            casters.reserve(ranges.size());
            std::size_t work = 0, transparent = 0;
            auto content = ranges_key;
            for (const auto &range : ranges)
            {
                need(range.page < pages.size(), "Studio shadow range page is invalid");
                const auto count = pages[range.page].count;
                need(range.count && range.first % 3 == 0 && range.count % 3 == 0 && range.first <= count &&
                         range.count <= count - range.first,
                     "Studio shadow primitive range is invalid");
                work += range.count;
                if (range.has_bounds)
                    need(finite(range.minimum) && finite(range.maximum) && range.minimum.x <= range.maximum.x &&
                             range.minimum.y <= range.maximum.y && range.minimum.z <= range.maximum.z,
                         "Studio shadow caster bounds are invalid");
                content = mix(content, range.first);
                content = mix(content, range.count);
                content = mix(content, range.has_bounds);
                if (range.has_bounds)
                    for (double value : {range.minimum.x, range.minimum.y, range.minimum.z, range.maximum.x,
                                         range.maximum.y, range.maximum.z})
                        content = mix(content, std::bit_cast<std::uint64_t>(value));
                if (range.material)
                {
                    content = mix(content, range.material->guid);
                    content = mix(content, reinterpret_cast<std::uintptr_t>(range.material->implementation.get()));
                    content = mix(content, range.material->transparent);
                    if (range.material->transparent)
                    {
                        ++transparent;
                        continue;
                    }
                }
                Impl::Caster caster;
                caster.range = range;
                caster.range.material = nullptr;
                if (range.material)
                {
                    caster.material = *range.material;
                    caster.bound = bool(caster.material);
                }
                casters.push_back(std::move(caster));
            }
            impl->casters = std::move(casters);
            impl->transparent = transparent;
            impl->content_key = content;
            impl->ranges_key = ranges_key;
            impl->ranges_data = ranges.data();
            impl->ranges_size = ranges.size();
            impl->has_ranges = true;
        }
        auto structural = mix(impl->content_key, request.resolution);
        structural = mix(structural, request.pcf_radius);
        for (double value : {request.drag.x, request.drag.y, request.drag.z, request.half_extent})
            structural = mix(structural, std::bit_cast<std::uint64_t>(value));
        auto key = structural;
        for (double value : {effective.center.x, effective.center.y, effective.center.z, request.light.x,
                             request.light.y, request.light.z})
            key = mix(key, std::bit_cast<std::uint64_t>(value));
        if (impl->has_cache && impl->cache == key && !force)
        {
            impl->status.ready = true;
            impl->status.cache_hit = true;
            return true;
        }
        // Camera-only motion: the drawn map stays valid (texel-snapped, same light/content) until its center lags the
        // requested one by an eighth of the extent; only then is the depth pass re-rendered.
        if (impl->has_cache && impl->draw_content == structural && !force &&
            request.light.x == impl->drawn_request.light.x && request.light.y == impl->drawn_request.light.y &&
            request.light.z == impl->drawn_request.light.z &&
            map::length(effective.center - impl->drawn_request.center) < request.half_extent * .125)
        {
            impl->status.ready = true;
            impl->status.cache_hit = true;
            return true;
        }
        need(!impl->has_frame || request.frame_serial > impl->last_frame,
             "Studio shadow update deferred: at most one depth pass per frame");
        const auto now = std::chrono::steady_clock::now();
        if (impl->has_cache && impl->draw_content == structural && !force && request.update_hz &&
            std::chrono::duration<double>(now - impl->last_render).count() < 1. / request.update_hz &&
            map::length(effective.center - impl->drawn_request.center) < request.half_extent * .25)
        {
            impl->status.ready = true;
            impl->status.cache_hit = impl->status.deferred = true;
            return true;
        }
        check(impl->device->GetDeviceRemovedReason(), "Studio shadow GPU availability");
        if (impl->status.resolution != request.resolution)
            impl->resize(request.resolution);
        impl->has_cache = false;
        impl->has_frame = true;
        impl->last_frame = request.frame_serial;
        ID3D11ShaderResourceView *none = nullptr;
        impl->context->PSSetShaderResources(5, 1, &none);
        impl->context->OMSetRenderTargets(0, nullptr, impl->depth_view.Get());
        impl->context->ClearDepthStencilView(impl->depth_view.Get(), D3D11_CLEAR_DEPTH, 1, 0);
        D3D11_VIEWPORT viewport{0, 0, float(request.resolution), float(request.resolution), 0, 1};
        impl->context->RSSetViewports(1, &viewport);
        impl->context->RSSetState(impl->raster.Get());
        impl->context->OMSetDepthStencilState(impl->depth_state.Get(), 0);
        impl->context->OMSetBlendState(nullptr, nullptr, ~0u);
        impl->context->IASetInputLayout(impl->layout.Get());
        impl->context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        // Casters keep the caller's page order; buffers are rebound only when the page changes.
        std::size_t bound_page = pages.size();
        auto bind_page = [&](std::size_t p) {
            if (p == bound_page)
                return;
            bound_page = p;
            const auto &page = pages[p];
            if (page.indices)
                impl->context->IASetIndexBuffer(page.indices, DXGI_FORMAT_R32_UINT, 0);
            UINT stride = request.vertex_stride, offset = 0;
            impl->context->IASetVertexBuffers(0, 1, &page.vertices, &stride, &offset);
        };
        impl->context->VSSetShader(impl->vertex.Get(), nullptr, 0);
        impl->context->PSSetShader(impl->pixel.Get(), nullptr, 0);
        impl->context->GSSetShader(nullptr, nullptr, 0);
        impl->context->HSSetShader(nullptr, nullptr, 0);
        impl->context->DSSetShader(nullptr, nullptr, 0);
        impl->current = constants(effective);
        impl->context->UpdateSubresource(impl->buffer.Get(), 0, nullptr, &impl->current, 0, 0);
        impl->uploaded_enabled = true;
        impl->constants_uploaded = true;
        auto *cb = impl->buffer.Get();
        impl->context->VSSetConstantBuffers(5, 1, &cb);
        impl->context->PSSetConstantBuffers(5, 1, &cb);
        impl->status.draw_calls = impl->status.casters_culled = 0;
        impl->status.transparent_skipped = impl->transparent;
        const void *previous_impl = nullptr;
        std::uint64_t previous_guid{};
        bool binding = false, previous_bound = false;
        for (const auto &caster : impl->casters)
        {
            const auto &range = caster.range;
            if (outside(range, impl->current, request.drag))
            {
                ++impl->status.casters_culled;
                continue;
            }
            const bool dragging = request.drag.x != 0 || request.drag.y != 0 || request.drag.z != 0;
            if (range.has_bounds && !dragging && tiny(range, impl->current, request.resolution, tiny_texels))
            {
                ++impl->status.casters_culled;
                continue;
            }
            const auto *material = caster.material.implementation.get();
            if (!binding || caster.bound != previous_bound || material != previous_impl ||
                caster.material.guid != previous_guid)
            {
                if (caster.bound)
                    caster.material.bind_map(impl->context.Get(), 4);
                else
                {
                    ID3D11ShaderResourceView *empty[4] = {};
                    impl->context->PSSetShaderResources(0, 4, empty);
                    auto *fallback = impl->fallback_material.Get();
                    impl->context->PSSetConstantBuffers(4, 1, &fallback);
                }
                impl->context->OMSetBlendState(nullptr, nullptr, ~0u);
                binding = true;
                previous_bound = caster.bound;
                previous_impl = material;
                previous_guid = caster.material.guid;
            }
            bind_page(range.page);
            if (pages[range.page].indices)
                impl->context->DrawIndexed(range.count, range.first, 0);
            else
                impl->context->Draw(range.count, range.first);
            ++impl->status.draw_calls;
        }
        impl->context->OMSetRenderTargets(0, nullptr, nullptr);
        ID3D11ShaderResourceView *empty[4] = {};
        impl->context->PSSetShaderResources(0, 4, empty);
        impl->cache = key;
        impl->draw_content = structural;
        impl->drawn_request = effective;
        impl->last_render = now;
        impl->has_cache = true;
        ++impl->status.passes;
        impl->status.ready = true;
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        impl->status.ready = false;
        impl->context->OMSetRenderTargets(0, nullptr, nullptr);
        return false;
    }
}
void MapViewportShadow::bind_receiver(bool enabled)
{
    impl->check_thread();
    const bool active = enabled && impl->status.ready;
    if (!impl->constants_uploaded || active != impl->uploaded_enabled)
    {
        auto c = impl->current;
        c.options[0] = active ? 1.f : 0.f;
        impl->context->UpdateSubresource(impl->buffer.Get(), 0, nullptr, &c, 0, 0);
        impl->uploaded_enabled = active;
        impl->constants_uploaded = true;
    }
    auto *cb = impl->buffer.Get();
    impl->context->PSSetConstantBuffers(5, 1, &cb);
    auto *texture = active ? impl->depth_texture.Get() : nullptr;
    impl->context->PSSetShaderResources(5, 1, &texture);
    auto *sampler = impl->comparison.Get();
    impl->context->PSSetSamplers(2, 1, &sampler);
}
const MapViewportShadowStatus &MapViewportShadow::status() const
{
    return impl->status;
}
ID3D11ShaderResourceView *MapViewportShadow::texture() const
{
    return impl->depth_texture.Get();
}
std::string_view MapViewportShadow::receiver_hlsl()
{
    return R"HLSL(
cbuffer StudioShadow:register(b5){float4 shadowAxisX;float4 shadowAxisY;float4 shadowAxisZ;float4 shadowOptions;
float4 shadowDrag;};
Texture2D<float> studioShadowDepth:register(t5);SamplerComparisonState studioShadowSampler:register(s2);
float viewport_shadow(float3 world,float3 normal){
 if(shadowOptions.x<.5)return 1;float4 p=float4(world,1);
 float3 lightPoint=float3(dot(p,shadowAxisX),dot(p,shadowAxisY),dot(p,shadowAxisZ));
 if(any(abs(lightPoint.xy)>=1)||lightPoint.z<=0||lightPoint.z>=1)return 1;
 float2 uv=lightPoint.xy*float2(.5,-.5)+.5;
 float bias=shadowOptions.z+shadowOptions.w*(1-saturate(dot(normalize(normal),normalize(-shadowAxisZ.xyz))));
 float visibility=0;
 float taps=1;
 if(shadowDrag.w<.5)visibility=studioShadowDepth.SampleCmpLevelZero(studioShadowSampler,uv,lightPoint.z-bias);
 else if(shadowDrag.w<1.5){taps=9;
 [unroll]for(int y=-1;y<=1;++y)[unroll]for(int x=-1;x<=1;++x)visibility+=studioShadowDepth.SampleCmpLevelZero(
   studioShadowSampler,uv+float2(x,y)*shadowOptions.y,lightPoint.z-bias);
 }
 else{taps=25;
 [unroll]for(int y=-2;y<=2;++y)[unroll]for(int x=-2;x<=2;++x)visibility+=studioShadowDepth.SampleCmpLevelZero(
   studioShadowSampler,uv+float2(x,y)*shadowOptions.y,lightPoint.z-bias);
 }
 return lerp(1,visibility/taps,saturate((1-max(abs(lightPoint.x),abs(lightPoint.y)))*20));
}
)HLSL";
}
void test_map_viewport_shadow(ID3D11Device *device)
{
    MapViewportShadow shadow(device);
    ComPtr<ID3D11DeviceContext> context;
    device->GetImmediateContext(&context);
    const auto light = map::normalized(Vec3{-.45, -.65, 1}), right = map::normalized(map::cross({0, 0, 1}, light)),
               up = map::cross(light, right);
    std::vector<std::array<float, 12>> vertices;
    for (const auto corner : std::array<std::array<int, 2>, 6>{{{-1, -1}, {1, -1}, {1, 1}, {-1, -1}, {1, 1}, {-1, 1}}})
    {
        auto p = light * 10 + right * (corner[0] * 16.) + up * (corner[1] * 16.);
        std::array<float, 12> v{};
        v[0] = float(p.x);
        v[1] = float(p.y);
        v[2] = float(p.z);
        v[6] = 1;
        vertices.push_back(v);
    }
    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth = UINT(vertices.size() * 48);
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA data{vertices.data(), 0, 0};
    ComPtr<ID3D11Buffer> buffer;
    check(device->CreateBuffer(&desc, &data, &buffer), "Create authored shadow fixture");
    MapViewportShadowRange range{0, 6};
    MapViewportShadowRequest request;
    request.half_extent = 64;
    request.frame_serial = 1;
    std::string error;
    if (!shadow.update(buffer.Get(), 6, {&range, 1}, request, error))
        throw std::runtime_error(error);
    auto read = [&]() {
        ComPtr<ID3D11Resource> resource;
        shadow.texture()->GetResource(&resource);
        ComPtr<ID3D11Texture2D> texture;
        check(resource.As(&texture), "Read studio shadow resource");
        D3D11_TEXTURE2D_DESC td{};
        texture->GetDesc(&td);
        td.Usage = D3D11_USAGE_STAGING;
        td.BindFlags = 0;
        td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> staging;
        check(device->CreateTexture2D(&td, nullptr, &staging), "Create studio shadow readback");
        context->CopyResource(staging.Get(), texture.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        check(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped), "Read studio shadow pixel");
        float value{};
        std::memcpy(&value,
                    static_cast<const std::uint8_t *>(mapped.pData) + 512 * mapped.RowPitch + 512 * sizeof(float),
                    sizeof(value));
        context->Unmap(staging.Get(), 0);
        return value;
    };
    auto first = read();
    need(first > .41f && first < .44f, "GPU directional depth pass missed authored caster");
    const auto passes = shadow.status().passes;
    need(shadow.update(buffer.Get(), 6, {&range, 1}, request, error) && shadow.status().cache_hit &&
             shadow.status().passes == passes,
         "Unchanged studio shadow did not reuse cached GPU map");
    request.drag = light * 16;
    request.frame_serial = 2;
    need(shadow.update(buffer.Get(), 6, {&range, 1}, request, error) && read() < first - .1f,
         "Studio shadow failed selected-object GPU drag");
    const auto moved = read();
    request.drag = light * 20;
    need(!shadow.update(buffer.Get(), 6, {&range, 1}, request, error) && !shadow.status().ready && read() == moved,
         "Multiple shadow passes in one frame were not guarded");
    request.frame_serial = 3;
    if (!shadow.update(buffer.Get(), 6, {&range, 1}, request, error))
        throw std::runtime_error(error);
    ModelMaterialBinding transparent;
    transparent.transparent = true;
    range.material = &transparent;
    request.frame_serial = 4;
    need(shadow.update(buffer.Get(), 6, {&range, 1}, request, error) && shadow.status().transparent_skipped == 1 &&
             shadow.status().draw_calls == 0 && read() == 1,
         "Transparent surface cast an opaque studio shadow");
    range.count = 7;
    request.frame_serial = 5;
    need(!shadow.update(buffer.Get(), 6, {&range, 1}, request, error) && !shadow.status().ready,
         "Malformed studio shadow draw range accepted");
    shadow.bind_receiver(false);
}

// ---- MapSunCascades ---------------------------------------------------------------------------------
namespace
{
constexpr char cascade_source[] = R"HLSL(
cbuffer Cascade:register(b5){float4 rowX;float4 rowY;float4 rowZ;float4 unusedRow;};
cbuffer Material:register(b4){float4 baseTint;float4 emissiveTint;float4 materialOptions;};
Texture2D albedoMap:register(t0);Texture2D opacityMap:register(t29);SamplerState materialSampler:register(s0);
// coverage = albedo.a (x opacity multiply r when material flags 8192)
float coverage(float2 uv){float a=albedoMap.Sample(materialSampler,uv).a;
return ((uint)materialOptions.x&8192)?a*opacityMap.Sample(materialSampler,uv).r:a;}
struct WorldIn{float3 position:POSITION;float2 uv:TEXCOORD2;};
struct InstIn{float3 position:POSITION;float2 uv:TEXCOORD2;float4 row0:TEXCOORD4;float4 row1:TEXCOORD5;
float4 row2:TEXCOORD6;};
struct Out{float4 position:SV_POSITION;float2 uv:TEXCOORD0;};
Out project(float3 w,float2 uv){Out o;float4 p=float4(w,1);o.position=float4(dot(p,rowX),dot(p,rowY),dot(p,rowZ),1);
o.uv=uv;return o;}
Out vsw(WorldIn i){return project(i.position,i.uv);}
Out vsi(InstIn i){float4 p=float4(i.position,1);return project(float3(dot(i.row0,p),dot(i.row1,p),dot(i.row2,p)),i.uv);}
float4 vsclear(uint id:SV_VertexID):SV_POSITION{float2 t=float2((id<<1)&2,id&2);return float4(t*2-1,1,1);}
void psclip(Out i){clip(coverage(i.uv)*baseTint.a-materialOptions.y);}
)HLSL";
struct CascadeRows
{
    float x[4], y[4], z[4], unused[4];
};
}
struct MapSunCascades::Impl
{
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11Texture2D> atlas;
    ComPtr<ID3D11DepthStencilView> dsv;
    ComPtr<ID3D11ShaderResourceView> srv;
    unsigned resolution{};
    ComPtr<ID3D11VertexShader> vs_world, vs_instanced, vs_clear;
    ComPtr<ID3D11PixelShader> ps_clip;
    ComPtr<ID3D11InputLayout> world_layout, instanced_layout;
    unsigned world_stride{}, instanced_stride{};
    ComPtr<ID3DBlob> world_code, instanced_code;
    ComPtr<ID3D11Buffer> rows;
    ComPtr<ID3D11DepthStencilState> depth_write, depth_clear;
    ComPtr<ID3D11RasterizerState> raster;
    /* prop caster states [FrontCounterClockwise][none,back,front]; retail_ccw: the current cascade shows retail model
    winding (clockwise about the outward normal) counterclockwise, true when its light basis has a positive determinant
    (clip x,y,depth grow along axis_x,axis_y and away from the sun) */
    ComPtr<ID3D11RasterizerState> culled[2][3];
    bool retail_ccw{};
    struct Slot
    {
        bool drawn{};
        double cx{}, cy{};
        double moved{}; // farthest its casters may have moved since it was drawn
        std::uint64_t stamp{};
        map::Vec3 sun{};
    };
    Slot slots[3];
    SunCascadeStats stats;
    void ensure_atlas(unsigned r)
    {
        if (atlas && resolution == r)
            return;
        atlas.Reset();
        dsv.Reset();
        srv.Reset();
        for (auto &s : slots)
            s.drawn = false;
        D3D11_TEXTURE2D_DESC d{};
        d.Width = 3 * r;
        d.Height = r;
        d.MipLevels = d.ArraySize = 1;
        d.Format = DXGI_FORMAT_R32_TYPELESS;
        d.SampleDesc.Count = 1;
        d.Usage = D3D11_USAGE_DEFAULT;
        d.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
        check(device->CreateTexture2D(&d, nullptr, &atlas), "Create sun cascade atlas");
        D3D11_DEPTH_STENCIL_VIEW_DESC dv{};
        dv.Format = DXGI_FORMAT_D32_FLOAT;
        dv.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
        check(device->CreateDepthStencilView(atlas.Get(), &dv, &dsv), "Create sun cascade DSV");
        D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
        sv.Format = DXGI_FORMAT_R32_FLOAT;
        sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        sv.Texture2D.MipLevels = 1;
        check(device->CreateShaderResourceView(atlas.Get(), &sv, &srv), "Create sun cascade SRV");
        resolution = r;
    }
    void layouts(unsigned stride, bool instanced)
    {
        auto &layout = instanced ? instanced_layout : world_layout;
        auto &have = instanced ? instanced_stride : world_stride;
        if (layout && have == stride)
            return;
        layout.Reset();
        std::vector<D3D11_INPUT_ELEMENT_DESC> e = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 2, DXGI_FORMAT_R32G32_FLOAT, 0, 40, D3D11_INPUT_PER_VERTEX_DATA, 0}};
        if (instanced)
            for (unsigned k = 0; k < 3; ++k)
                e.push_back(
                    {"TEXCOORD", 4 + k, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 16 * k, D3D11_INPUT_PER_INSTANCE_DATA, 1});
        auto *code = instanced ? instanced_code.Get() : world_code.Get();
        check(device->CreateInputLayout(e.data(), UINT(e.size()), code->GetBufferPointer(), code->GetBufferSize(),
                                        &layout),
              "Create sun cascade layout");
        have = stride;
    }
};
MapSunCascades::MapSunCascades(ID3D11Device *device) : impl(std::make_unique<Impl>())
{
    need(device != nullptr, "Sun cascades require a D3D11 device");
    impl->device = device;
    device->GetImmediateContext(&impl->context);
    auto compile = [&](const char *entry, const char *profile) {
        ComPtr<ID3DBlob> blob, error;
        const auto hr = rsr::compile_shader_cached(
            cascade_source, sizeof(cascade_source) - 1, "ReSource sun cascades", nullptr, nullptr, entry, profile,
            D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &error);
        if (FAILED(hr))
            throw std::runtime_error(std::string("Sun cascade shader ") + entry + ": " +
                                     (error ? static_cast<const char *>(error->GetBufferPointer()) : "compile failed"));
        return blob;
    };
    impl->world_code = compile("vsw", "vs_5_0");
    impl->instanced_code = compile("vsi", "vs_5_0");
    auto clear = compile("vsclear", "vs_5_0");
    auto ps = compile("psclip", "ps_5_0");
    check(device->CreateVertexShader(impl->world_code->GetBufferPointer(), impl->world_code->GetBufferSize(), nullptr,
                                     &impl->vs_world),
          "Create cascade VS");
    check(device->CreateVertexShader(impl->instanced_code->GetBufferPointer(), impl->instanced_code->GetBufferSize(),
                                     nullptr, &impl->vs_instanced),
          "Create cascade instanced VS");
    check(device->CreateVertexShader(clear->GetBufferPointer(), clear->GetBufferSize(), nullptr, &impl->vs_clear),
          "Create cascade clear VS");
    check(device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &impl->ps_clip),
          "Create cascade PS");
    D3D11_BUFFER_DESC cb{};
    cb.ByteWidth = sizeof(CascadeRows);
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cb.Usage = D3D11_USAGE_DEFAULT;
    check(device->CreateBuffer(&cb, nullptr, &impl->rows), "Create cascade constants");
    D3D11_DEPTH_STENCIL_DESC ds{};
    ds.DepthEnable = TRUE;
    ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    ds.DepthFunc = D3D11_COMPARISON_LESS;
    check(device->CreateDepthStencilState(&ds, &impl->depth_write), "Create cascade depth state");
    ds.DepthFunc = D3D11_COMPARISON_ALWAYS;
    check(device->CreateDepthStencilState(&ds, &impl->depth_clear), "Create cascade clear state");
    // Two-sided casters (foliage cards, open meshes); casters beyond the shared depth range clamp instead of clipping.
    // Bias in D32F units of the cascade depth range (1 unit = 2^-24 of 131072 world units ~ 0.008): constant ~0.5 units
    // plus slope scaling against acne on steep receivers.
    static const float slope = [] {
        const char *v = rsr::env_setting("RSR_CSM_SLOPE_BIAS");
        return v ? float(std::atof(v)) : 2.f;
    }();
    static const int constant = [] {
        const char *v = rsr::env_setting("RSR_CSM_DEPTH_BIAS");
        return v ? std::atoi(v) : 64;
    }();
    D3D11_RASTERIZER_DESC rs{};
    rs.FillMode = D3D11_FILL_SOLID;
    rs.CullMode = D3D11_CULL_NONE;
    rs.DepthClipEnable = FALSE;
    rs.DepthBias = constant;
    rs.SlopeScaledDepthBias = slope;
    rs.DepthBiasClamp = 0;
    check(device->CreateRasterizerState(&rs, &impl->raster), "Create cascade raster");
    for (int f = 0; f < 2; ++f)
        for (int m = 0; m < 3; ++m)
        {
            auto twin = rs;
            twin.FrontCounterClockwise = f != 0;
            twin.CullMode = m == 1 ? D3D11_CULL_BACK : m == 2 ? D3D11_CULL_FRONT : D3D11_CULL_NONE;
            check(device->CreateRasterizerState(&twin, &impl->culled[f][m]), "Create cascade caster cull state");
        }
}
MapSunCascades::~MapSunCascades() = default;
void MapSunCascades::reset()
{
    for (auto &s : impl->slots)
        s.drawn = false;
}
const SunCascadeStats &MapSunCascades::stats() const
{
    return impl->stats;
}
std::vector<SunCascade> MapSunCascades::plan(const SunCascadeRequest &request, map::NativeSunShadows &out)
{
    out = map::NativeSunShadows{};
    std::vector<SunCascade> todo;
    /* the atlas holds the 3 cascades side by side, so a cascade is at most a third of the device's 2D texture width */
    const unsigned r = std::clamp(request.resolution, 1u, unsigned(D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION / 3));
    impl->ensure_atlas(r);
    const auto z = map::normalized(map::Vec3{0, 0, 0} - sun_axis(request.to_sun));
    const auto x = map::normalized(map::cross({0, 0, 1}, z));
    const auto y = map::cross(z, x);
    const double ex = map::dot(request.eye, x), ey = map::dot(request.eye, y);
    // Shared depth range along the sun axis: the casters' bounding sphere (any sun elevation), so every caster lands in
    // [0,1].
    if (!std::isfinite(request.caster_radius) || !(request.caster_radius > 0) || !finite(request.caster_center))
        return todo;
    const double depth_half = request.caster_radius, depth_low = map::dot(request.caster_center, z) - depth_half;
    SunCascade cascades[3];
    for (unsigned k = 0; k < 3; ++k)
    {
        auto &s = impl->slots[k];
        const double h = request.half_extent[k], texel = 2 * h / r;
        const bool sun_moved = !(s.sun == request.to_sun);
        double step = 0;
        for (const auto &m : request.movers)
            if (std::abs(map::dot(m.center, x) - s.cx) <= h + m.radius &&
                std::abs(map::dot(m.center, y) - s.cy) <= h + m.radius)
                step = std::max(step, m.step);
        s.moved += step;
        // Recentre (texel-snapped) only when the eye leaves the inner quarter: camera turns and small moves reuse the
        // cascade.
        if (!s.drawn || sun_moved || std::abs(ex - s.cx) > h * .25 || std::abs(ey - s.cy) > h * .25 ||
            s.stamp != request.caster_stamp || s.moved > texel)
        {
            if (!s.drawn || sun_moved || std::abs(ex - s.cx) > h * .25 || std::abs(ey - s.cy) > h * .25)
            {
                s.cx = std::round(ex / texel) * texel;
                s.cy = std::round(ey / texel) * texel;
            }
            s.stamp = request.caster_stamp;
            s.moved = 0;
            s.sun = request.to_sun;
            s.drawn = true;
            auto &c = cascades[k];
            c.index = k;
            todo.push_back(c);
        }
        auto &c = cascades[k];
        c.index = k;
        c.axis_x = x;
        c.axis_y = y;
        c.axis_z = z;
        c.center_x = s.cx;
        c.center_y = s.cy;
        c.half_extent = h;
        const double zr = 2 * depth_half;
        for (int i = 0; i < 3; ++i)
        {
            const double ax = i == 0   ? x.x
                              : i == 1 ? x.y
                                       : x.z,
                         ay = i == 0   ? y.x
                              : i == 1 ? y.y
                                       : y.z,
                         az = i == 0   ? z.x
                              : i == 1 ? z.y
                                       : z.z;
            c.world_to_clip[0][i] = float(ax / h);
            c.world_to_clip[1][i] = float(ay / h);
            c.world_to_clip[2][i] = float(az / zr);
        }
        c.world_to_clip[0][3] = float(-s.cx / h);
        c.world_to_clip[1][3] = float(-s.cy / h);
        c.world_to_clip[2][3] = float(-depth_low / zr);
    }
    for (auto &t : todo)
        t = cascades[t.index];
    // CSMConstants_t (retail PS asm7/15526500880821791473:554-640): rel = const + p.x*ForX + p.y*ForY + p.z*ForZ, p
    // camera-relative; rel.xy = cascade-0 normalized coords, rel.z = shared depth. Cascades 1/2:
    // rel.xy*normCoordsScale12+normCoordsBias12. Atlas: cascade k at u in [k/3,(k+1)/3]. Blend weight
    // saturate(|n|*scale+bias): 1 inside |n|<=0.9, 0 from |n|>=0.98 (PCF taps stay inside the rect). Static shadow and
    // cascade 3 are off (zero scale, logic 0).
    auto &f = out.csm;
    const double h0 = request.half_extent[0], zr = 2 * depth_half;
    const auto &s0 = impl->slots[0];
    f[0] = float((ex - s0.cx) / h0);
    f[1] = float((ey - s0.cy) / h0);
    f[2] = float((map::dot(request.eye, z) - depth_low) / zr);
    const std::uint32_t enable = 1;
    std::memcpy(&f[3], &enable, 4);
    const map::Vec3 axes[3] = {x, y, z};
    for (int i = 0; i < 3; ++i)
    {
        const double a[3] = {i == 0   ? x.x
                             : i == 1 ? x.y
                                      : x.z,
                             i == 0   ? y.x
                             : i == 1 ? y.y
                                      : y.z,
                             i == 0   ? z.x
                             : i == 1 ? z.y
                                      : z.z};
        float *col = &f[4 + 4 * i];
        col[0] = float(a[0] / h0);
        col[1] = float(a[1] / h0);
        col[2] = float(a[2] / zr);
    }
    (void)axes;
    const std::int32_t logic3 = 0;
    std::memcpy(&f[7], &logic3, 4);
    f[11] = -12.5f;
    f[15] = 12.25f;
    for (unsigned k = 1; k < 3; ++k)
    {
        const auto &s = impl->slots[k];
        const double h = request.half_extent[k];
        const unsigned o = (k - 1) * 2;
        f[16 + o] = float(h0 / h);
        f[17 + o] = float(h0 / h);
        f[20 + o] = float((s0.cx - s.cx) / h);
        f[21 + o] = float((s0.cy - s.cy) / h);
    }
    const float third = 1.f / 3;
    f[24] = third * .5f;
    f[25] = -.5f;
    f[26] = third * .5f;
    f[27] = .5f;
    for (unsigned k = 1; k < 3; ++k)
    {
        const unsigned o = (k - 1) * 2;
        f[28 + o] = third * .5f;
        f[29 + o] = -.5f;
        f[32 + o] = third * (float(k) + .5f);
        f[33 + o] = .5f;
    }
    f[64] = 0;
    f[65] = 0;
    f[66] = 2;
    f[67] = 2;
    bool ready = true;
    for (const auto &s : impl->slots)
        ready &= s.drawn;
    if (ready)
        out.atlas = impl->srv.Get();
    return todo;
}
void MapSunCascades::begin(const SunCascade &c)
{
    auto *ctx = impl->context.Get();
    ID3D11ShaderResourceView *none = nullptr;
    ctx->PSSetShaderResources(43, 1, &none);
    const float r = float(impl->resolution);
    D3D11_VIEWPORT v{r * float(c.index), 0, r, r, 0, 1};
    ctx->RSSetViewports(1, &v);
    ctx->OMSetRenderTargets(0, nullptr, impl->dsv.Get());
    ctx->RSSetState(impl->raster.Get());
    // Clear exactly this cascade's rect (the viewport bounds the far-depth triangle).
    ctx->IASetInputLayout(nullptr);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(impl->vs_clear.Get(), nullptr, 0);
    ctx->PSSetShader(nullptr, nullptr, 0);
    ctx->GSSetShader(nullptr, nullptr, 0);
    ctx->HSSetShader(nullptr, nullptr, 0);
    ctx->DSSetShader(nullptr, nullptr, 0);
    ctx->OMSetDepthStencilState(impl->depth_clear.Get(), 0);
    ctx->OMSetBlendState(nullptr, nullptr, ~0u);
    ctx->Draw(3, 0);
    ctx->OMSetDepthStencilState(impl->depth_write.Get(), 0);
    CascadeRows rows{};
    std::memcpy(rows.x, c.world_to_clip[0], 16);
    std::memcpy(rows.y, c.world_to_clip[1], 16);
    std::memcpy(rows.z, c.world_to_clip[2], 16);
    ctx->UpdateSubresource(impl->rows.Get(), 0, nullptr, &rows, 0, 0);
    auto *cb = impl->rows.Get();
    ctx->VSSetConstantBuffers(5, 1, &cb);
    ++impl->stats.renders[c.index % 3];
    const auto &w = c.world_to_clip;
    impl->retail_ccw = double(w[0][0]) * (double(w[1][1]) * w[2][2] - double(w[1][2]) * w[2][1]) -
                           double(w[0][1]) * (double(w[1][0]) * w[2][2] - double(w[1][2]) * w[2][0]) +
                           double(w[0][2]) * (double(w[1][0]) * w[2][1] - double(w[1][1]) * w[2][0]) >
                       0;
}
void MapSunCascades::set_cull(D3D11_CULL_MODE mode, bool mirrored)
{
    impl->context->RSSetState(impl->culled[impl->retail_ccw != mirrored][mode == D3D11_CULL_BACK    ? 1
                                                                         : mode == D3D11_CULL_FRONT ? 2
                                                                                                    : 0]
                                  .Get());
}
void MapSunCascades::bind_material(const ModelMaterialBinding *material)
{
    auto *ctx = impl->context.Get();
    if (material && *material && material->alpha_tested)
    {
        material->bind_map(ctx, 4);
        ctx->PSSetShader(impl->ps_clip.Get(), nullptr, 0);
    }
    else
        ctx->PSSetShader(nullptr, nullptr, 0); // opaque: depth only, early-Z
}
void MapSunCascades::draw_world(std::span<const MapViewportShadowPage> pages, unsigned stride,
                                std::span<const MapViewportShadowRange> ranges, const SunCascade &c)
{
    auto *ctx = impl->context.Get();
    impl->layouts(stride, false);
    ctx->IASetInputLayout(impl->world_layout.Get());
    ctx->VSSetShader(impl->vs_world.Get(), nullptr, 0);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    std::size_t bound_page = pages.size();
    const ModelMaterialBinding *last = nullptr;
    bool first = true;
    for (const auto &range : ranges)
    {
        if (range.has_bounds)
        {
            const auto centre = (range.minimum + range.maximum) * .5;
            const double radius = map::length(range.maximum - range.minimum) * .5;
            if (!c.overlaps(centre, radius))
                continue;
        }
        if (range.material && (range.material->transparent || range.material->decal || range.material->additive))
            continue;
        const bool alpha = range.material && *range.material && range.material->alpha_tested;
        if (first || alpha || range.material != last)
        {
            bind_material(alpha ? range.material : nullptr);
            last = range.material;
            first = false;
        }
        if (range.page >= pages.size() || !pages[range.page].vertices)
            continue;
        const auto &page = pages[range.page];
        if (range.page != bound_page)
        {
            bound_page = range.page;
            if (page.indices)
                ctx->IASetIndexBuffer(page.indices, DXGI_FORMAT_R32_UINT, 0);
            UINT offset = 0;
            ctx->IASetVertexBuffers(0, 1, &page.vertices, &stride, &offset);
        }
        if (page.indices)
            ctx->DrawIndexed(range.count, range.first, 0);
        else
            ctx->Draw(range.count, range.first);
    }
}
void MapSunCascades::bind_instanced(unsigned stride)
{
    auto *ctx = impl->context.Get();
    impl->layouts(stride, true);
    ctx->IASetInputLayout(impl->instanced_layout.Get());
    ctx->VSSetShader(impl->vs_instanced.Get(), nullptr, 0);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
}
void MapSunCascades::end()
{
    auto *ctx = impl->context.Get();
    ctx->OMSetRenderTargets(0, nullptr, nullptr);
    ID3D11ShaderResourceView *empty[1] = {};
    ctx->PSSetShaderResources(0, 1, empty);
    // Debug: RSR_CSM_DUMP=<file.pgm> writes the atlas (depth normalised over the drawn range) after the 20th render
    // pass.
    static const char *dump = rsr::env_setting("RSR_CSM_DUMP");
    static unsigned calls = 0;
    if (!dump || ++calls != 20)
        return;
    D3D11_TEXTURE2D_DESC d{};
    impl->atlas->GetDesc(&d);
    d.Usage = D3D11_USAGE_STAGING;
    d.BindFlags = 0;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    if (FAILED(impl->device->CreateTexture2D(&d, nullptr, &staging)))
        return;
    ctx->CopyResource(staging.Get(), impl->atlas.Get());
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m)))
        return;
    float lo = 1, hi = 0;
    for (UINT y = 0; y < d.Height; ++y)
    {
        const float *row =
            reinterpret_cast<const float *>(static_cast<const char *>(m.pData) + std::size_t(y) * m.RowPitch);
        for (UINT x = 0; x < d.Width; ++x)
            if (row[x] < 1)
            {
                lo = std::min(lo, row[x]);
                hi = std::max(hi, row[x]);
            }
    }
    const UINT W = d.Width / 4, H = d.Height / 4;
    std::vector<unsigned char> img(std::size_t(W) * H);
    for (UINT y = 0; y < H; ++y)
    {
        const float *row =
            reinterpret_cast<const float *>(static_cast<const char *>(m.pData) + std::size_t(y * 4) * m.RowPitch);
        for (UINT x = 0; x < W; ++x)
        {
            const float v = row[x * 4];
            img[std::size_t(y) * W + x] =
                v >= 1 ? 255 : (unsigned char)(std::clamp((v - lo) / std::max(1e-9f, hi - lo), 0.f, 1.f) * 230);
        }
    }
    ctx->Unmap(staging.Get(), 0);
    if (FILE *f = std::fopen(dump, "wb"))
    {
        std::fprintf(f, "P5\n%u %u\n255\n", W, H);
        std::fwrite(img.data(), 1, img.size(), f);
        std::fclose(f);
    }
    std::fprintf(stderr, "csm dump: depth %.6f..%.6f\n", lo, hi);
}
}
