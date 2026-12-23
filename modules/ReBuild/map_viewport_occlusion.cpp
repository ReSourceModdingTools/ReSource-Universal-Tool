// Original conservative GPU-only depth hierarchy for editor visibility.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include "modules/ReBuild/map_viewport_occlusion.hpp"
#include "engine/shader_compile_cache.hpp"
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <thread>
#include <vector>
namespace rsr
{
namespace
{
using Microsoft::WRL::ComPtr;
void check(HRESULT hr, const char *message)
{
    if (FAILED(hr))
        throw std::runtime_error(std::string(message) + " (HRESULT " + std::to_string(unsigned(hr)) + ")");
}
void need(bool good, const char *message)
{
    if (!good)
        throw std::runtime_error(message);
}
constexpr char shader[] = R"HLSL(
cbuffer Sizes:register(b0){uint sourceWidth;uint sourceHeight;uint targetWidth;uint targetHeight;uint samples;
    uint reverseInput;uint2 padding;};
Texture2D<float> sourceDepth:register(t0);Texture2DMS<float> sourceMS:register(t1);
    RWTexture2D<float> target:register(u0);
float safeDepth(float z){return isfinite(z)?saturate(z):1;}
float inputDepth(float z){return isfinite(z)?saturate(reverseInput?1-z:z):1;}
[numthreads(8,8,1)]void copyDepth(uint3 id:SV_DispatchThreadID){if(id.x>=targetWidth||id.y>=targetHeight)return;
    target[id.xy]=inputDepth(sourceDepth.Load(int3(id.xy,0)));}
[numthreads(8,8,1)]void copyMS(uint3 id:SV_DispatchThreadID){if(id.x>=targetWidth||id.y>=targetHeight)return;float z=0;
    for(uint s=0;s<samples;++s)z=max(z,inputDepth(sourceMS.Load(id.xy,s)));target[id.xy]=z;}
[numthreads(8,8,1)]void reduceDepth(uint3 id:SV_DispatchThreadID){if(id.x>=targetWidth||id.y>=targetHeight)return;
 // Ratio coverage also includes the trailing row/column for odd-sized levels.
 uint2 lo=id.xy*uint2(sourceWidth,sourceHeight)/uint2(targetWidth,targetHeight);
 uint2 hi=((id.xy+1)*uint2(sourceWidth,sourceHeight)+uint2(targetWidth,targetHeight)-1)/uint2(targetWidth,targetHeight);
 float z=0;for(uint y=lo.y;y<hi.y;++y)for(uint x=lo.x;x<hi.x;++x)z=max(z,safeDepth(sourceDepth.Load(int3(x,y,0))));
     target[id.xy]=z;
}
)HLSL";
}
struct MapViewportOcclusion::Impl
{
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11Buffer> constants;
    ComPtr<ID3D11ComputeShader> copy, copy_ms, reduce;
    ComPtr<ID3D11Texture2D> pyramid;
    ComPtr<ID3D11ShaderResourceView> all;
    std::vector<ComPtr<ID3D11ShaderResourceView>> views;
    std::vector<ComPtr<ID3D11UnorderedAccessView>> targets;
    unsigned w{}, h{}, levels{};
    std::thread::id owner = std::this_thread::get_id();
    // CPU readback of one coarse level: staging copy per build, mapped without waiting by readback().
    // A small ring keeps one copy per recent build together with the camera it was rendered from, so a moving camera
    // can still test against the newest completed copy (reprojected by OcclusionCpuView) instead of none.
    struct Slot
    {
        ComPtr<ID3D11Texture2D> staging;
        std::uint64_t generation{};
        bool pending{};
        float view[24]{};
        std::vector<float> cpu;
        std::uint64_t cpu_generation{};
    };
    static constexpr unsigned ring = 3;
    Slot slots[ring];
    unsigned next_slot{};
    ComPtr<ID3D11Texture2D> staging;
    unsigned read_level{}, read_w{}, read_h{};
    std::uint64_t generation{}, cpu_generation{}, min_generation{};
    void clear_bindings()
    {
        ID3D11ShaderResourceView *none[2] = {};
        ID3D11UnorderedAccessView *output = nullptr;
        context->CSSetShaderResources(0, 2, none);
        context->CSSetUnorderedAccessViews(0, 1, &output, nullptr);
        context->CSSetShader(nullptr, nullptr, 0);
    }
    void allocate(unsigned width, unsigned height)
    {
        unsigned count = 1;
        for (auto size = std::max(width, height); size > 1; size /= 2)
            ++count;
        ComPtr<ID3D11Texture2D> texture;
        ComPtr<ID3D11ShaderResourceView> whole;
        std::vector<ComPtr<ID3D11ShaderResourceView>> inputs(count);
        std::vector<ComPtr<ID3D11UnorderedAccessView>> outputs(count);
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = width;
        desc.Height = height;
        desc.MipLevels = count;
        desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R32_FLOAT;
        desc.SampleDesc.Count = 1;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        check(device->CreateTexture2D(&desc, nullptr, &texture), "Allocate editor depth hierarchy");
        check(device->CreateShaderResourceView(texture.Get(), nullptr, &whole), "Create editor depth hierarchy view");
        for (unsigned i = 0; i < count; ++i)
        {
            D3D11_SHADER_RESOURCE_VIEW_DESC view{};
            view.Format = desc.Format;
            view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            view.Texture2D.MostDetailedMip = i;
            view.Texture2D.MipLevels = 1;
            check(device->CreateShaderResourceView(texture.Get(), &view, &inputs[i]), "Create hierarchy input level");
            D3D11_UNORDERED_ACCESS_VIEW_DESC target{};
            target.Format = desc.Format;
            target.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
            target.Texture2D.MipSlice = i;
            check(device->CreateUnorderedAccessView(texture.Get(), &target, &outputs[i]),
                  "Create hierarchy output level");
        }
        {
            unsigned level = 0;
            while (level + 1 < count && std::max(1u, width >> level) > 320)
                ++level;
            D3D11_TEXTURE2D_DESC copy{};
            copy.Width = std::max(1u, width >> level);
            copy.Height = std::max(1u, height >> level);
            copy.MipLevels = 1;
            copy.ArraySize = 1;
            copy.Format = desc.Format;
            copy.SampleDesc.Count = 1;
            copy.Usage = D3D11_USAGE_STAGING;
            copy.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            staging.Reset();
            check(device->CreateTexture2D(&copy, nullptr, &staging), "Allocate depth hierarchy readback");
            for (auto &slot : slots)
            {
                slot = Slot{};
                check(device->CreateTexture2D(&copy, nullptr, &slot.staging), "Allocate depth hierarchy readback");
            }
            read_level = level;
            read_w = copy.Width;
            read_h = copy.Height;
            cpu_generation = 0;
        }
        pyramid = std::move(texture);
        all = std::move(whole);
        views = std::move(inputs);
        targets = std::move(outputs);
        w = width;
        h = height;
        levels = count;
    }
};
MapViewportOcclusion::MapViewportOcclusion(ID3D11Device *device) : impl(std::make_unique<Impl>())
{
    need(device && device->GetFeatureLevel() >= D3D_FEATURE_LEVEL_11_0,
         "Editor depth hierarchy requires D3D11 feature level11");
    impl->device = device;
    device->GetImmediateContext(&impl->context);
    auto compile = [&](const char *entry, ComPtr<ID3D11ComputeShader> &result) {
        ComPtr<ID3DBlob> blob, error;
        const auto hr =
            rsr::compile_shader_cached(shader, sizeof(shader) - 1, "ReSource depth hierarchy", nullptr, nullptr, entry,
                                       "cs_5_0", D3DCOMPILE_ENABLE_STRICTNESS, 0, &blob, &error);
        if (FAILED(hr))
            throw std::runtime_error(error ? std::string(static_cast<const char *>(error->GetBufferPointer()),
                                                         std::min<std::size_t>(2048, error->GetBufferSize()))
                                           : "Depth hierarchy shader compilation failed");
        check(device->CreateComputeShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &result),
              "Create hierarchy compute shader");
    };
    compile("copyDepth", impl->copy);
    compile("copyMS", impl->copy_ms);
    compile("reduceDepth", impl->reduce);
    D3D11_BUFFER_DESC cb{};
    cb.ByteWidth = 32;
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    check(device->CreateBuffer(&cb, nullptr, &impl->constants), "Create hierarchy dimensions");
}
MapViewportOcclusion::~MapViewportOcclusion() = default;
bool MapViewportOcclusion::build(ID3D11ShaderResourceView *depth, std::string &error, bool reversed_z,
                                 const float *view24)
{
    error.clear();
    try
    {
        need(std::this_thread::get_id() == impl->owner, "Editor depth hierarchy must stay on its render thread");
        need(depth, "Missing editor depth input");
        D3D11_SHADER_RESOURCE_VIEW_DESC view{};
        depth->GetDesc(&view);
        need(view.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2D ||
                 view.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2DMS,
             "Hierarchy requires a single 2D depth view");
        ComPtr<ID3D11Resource> resource;
        depth->GetResource(&resource);
        ComPtr<ID3D11Texture2D> texture;
        check(resource.As(&texture), "Read depth input dimensions");
        D3D11_TEXTURE2D_DESC desc{};
        texture->GetDesc(&desc);
        need(desc.ArraySize == 1 && desc.Width && desc.Height && desc.Width <= 8192 && desc.Height <= 8192 &&
                 std::uint64_t(desc.Width) * desc.Height <= 16777216 && desc.SampleDesc.Count <= 32,
             "Depth hierarchy dimensions/sample budget exceeded");
        need(view.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2DMS || view.Texture2D.MostDetailedMip == 0,
             "Depth hierarchy input must start at mip0");
        check(impl->device->GetDeviceRemovedReason(), "Editor depth hierarchy GPU availability");
        impl->clear_bindings();
        if (desc.Width != impl->w || desc.Height != impl->h)
            impl->allocate(desc.Width, desc.Height);
        auto *cb = impl->constants.Get();
        impl->context->CSSetConstantBuffers(0, 1, &cb);
        unsigned sw = desc.Width, sh = desc.Height;
        for (unsigned i = 0; i < impl->levels; ++i)
        {
            const auto tw = std::max(1u, desc.Width >> i), th = std::max(1u, desc.Height >> i);
            const std::array<unsigned, 8> sizes{sw, sh, tw, th, desc.SampleDesc.Count, reversed_z ? 1u : 0u, 0, 0};
            impl->context->UpdateSubresource(cb, 0, nullptr, sizes.data(), 0, 0);
            ID3D11ShaderResourceView *input[2] = {};
            if (i)
                input[0] = impl->views[i - 1].Get();
            else
                input[view.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2DMS ? 1 : 0] = depth;
            auto *target = impl->targets[i].Get();
            impl->context->CSSetShaderResources(0, 2, input);
            impl->context->CSSetUnorderedAccessViews(0, 1, &target, nullptr);
            impl->context->CSSetShader(i                           ? impl->reduce.Get()
                                       : desc.SampleDesc.Count > 1 ? impl->copy_ms.Get()
                                                                   : impl->copy.Get(),
                                       nullptr, 0);
            impl->context->Dispatch((tw + 7) / 8, (th + 7) / 8, 1);
            impl->clear_bindings();
            sw = tw;
            sh = th;
        }
        ++impl->generation;
        if (impl->staging)
        {
            auto &slot = impl->slots[impl->next_slot];
            impl->next_slot = (impl->next_slot + 1) % Impl::ring;
            impl->context->CopySubresourceRegion(slot.staging.Get(), 0, 0, 0, 0, impl->pyramid.Get(), impl->read_level,
                                                 nullptr);
            slot.pending = true;
            slot.generation = impl->generation;
            slot.cpu_generation = 0;
            if (view24)
                std::memcpy(slot.view, view24, sizeof(slot.view));
            else
                std::memset(slot.view, 0, sizeof(slot.view));
        }
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        if (std::this_thread::get_id() == impl->owner)
        {
            impl->clear_bindings();
            reset();
        }
        return false;
    }
}
void MapViewportOcclusion::discard_cpu()
{
    impl->min_generation = impl->generation + 1;
}
void MapViewportOcclusion::reset()
{
    if (std::this_thread::get_id() != impl->owner)
        return;
    impl->staging.Reset();
    for (auto &slot : impl->slots)
        slot = Impl::Slot{};
    impl->min_generation = impl->generation + 2;
    impl->cpu_generation = 0;
    ++impl->generation;
    impl->all.Reset();
    impl->pyramid.Reset();
    impl->views.clear();
    impl->targets.clear();
    impl->w = impl->h = impl->levels = 0;
}
ID3D11ShaderResourceView *MapViewportOcclusion::texture() const
{
    return impl->all.Get();
}
unsigned MapViewportOcclusion::width() const
{
    return impl->w;
}
unsigned MapViewportOcclusion::height() const
{
    return impl->h;
}
unsigned MapViewportOcclusion::mips() const
{
    return impl->levels;
}
std::uint64_t MapViewportOcclusion::readback(const float *&data, unsigned &width, unsigned &height, float *view24)
{
    data = nullptr;
    width = height = 0;
    if (std::this_thread::get_id() != impl->owner || !impl->staging)
        return 0;
    Impl::Slot *best = nullptr;
    for (auto &slot : impl->slots)
    {
        if (!slot.staging)
            continue;
        if (slot.pending)
        {
            slot.cpu.resize(std::size_t(impl->read_w) *
                            impl->read_h); /* before Map: a throwing resize must not leave the staging texture mapped */
            D3D11_MAPPED_SUBRESOURCE mapped{};
            const HRESULT hr =
                impl->context->Map(slot.staging.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
            if (hr == DXGI_ERROR_WAS_STILL_DRAWING)
                continue;
            if (FAILED(hr))
            {
                slot.pending = false;
                continue;
            }
            for (unsigned y = 0; y < impl->read_h; ++y)
                std::memcpy(slot.cpu.data() + std::size_t(y) * impl->read_w,
                            static_cast<const char *>(mapped.pData) + std::size_t(y) * mapped.RowPitch,
                            impl->read_w * sizeof(float));
            impl->context->Unmap(slot.staging.Get(), 0);
            slot.pending = false;
            slot.cpu_generation = slot.generation;
        }
        if (slot.cpu_generation && slot.cpu_generation >= impl->min_generation &&
            (!best || slot.cpu_generation > best->cpu_generation))
            best = &slot;
    }
    if (!best)
        return 0;
    // Without a view to reproject with, only the latest build (the caller's exact camera) is trusted.
    if (!view24 && best->cpu_generation != impl->generation)
        return 0;
    if (view24)
        std::memcpy(view24, best->view, sizeof(best->view));
    data = best->cpu.data();
    width = impl->read_w;
    height = impl->read_h;
    return best->cpu_generation;
}
bool OcclusionCpuView::hidden(const float center[3], double radius) const
{
    if (!depth || !width || !height || !(radius >= 0) || !(pad >= 0))
        return false;
    radius += pad;
    const double ex = double(center[0]) - view[0], ey = double(center[1]) - view[1], ez = double(center[2]) - view[2];
    const double z = ex * view[12] + ey * view[13] + ez * view[14];
    const double near_z = z - radius;
    if (!(near_z > std::max(1.0, double(view[3]) * 4)))
        return false; // touches the near plane
    // Screen footprint of the sphere's bounding cube (8 corners, all in front of the camera).
    double lo_u = 1e30, lo_v = 1e30, hi_u = -1e30, hi_v = -1e30;
    for (unsigned c = 0; c < 8; ++c)
    {
        const double px = ex + ((c & 1) ? radius : -radius), py = ey + ((c & 2) ? radius : -radius),
                     pz = ez + ((c & 4) ? radius : -radius);
        const double cz = px * view[12] + py * view[13] + pz * view[14];
        if (cz <= 1e-3)
            return false;
        const double u = (px * view[4] + py * view[5] + pz * view[6]) * view[16] / cz * .5 + .5,
                     v = -(px * view[8] + py * view[9] + pz * view[10]) * view[17] / cz * .5 + .5;
        lo_u = std::min(lo_u, u);
        hi_u = std::max(hi_u, u);
        lo_v = std::min(lo_v, v);
        hi_v = std::max(hi_v, v);
    }
    // Any part of the footprint outside the readback viewport is unknown depth (reprojected edges): treat as visible.
    if (lo_u < 0 || lo_v < 0 || hi_u > 1 || hi_v > 1)
        return false;
    // One texel of padding on every side absorbs rasterization and reduction rounding.
    const int x0 = std::max(0, int(std::floor(lo_u * width)) - 1),
              x1 = std::min(int(width) - 1, int(std::floor(hi_u * width)) + 1),
              y0 = std::max(0, int(std::floor(lo_v * height)) - 1),
              y1 = std::min(int(height) - 1, int(std::floor(hi_v * height)) + 1);
    if ((x1 - x0 + 1) * (y1 - y0 + 1) > 4096)
        return false;
    // Reversed-Z device depth of the sphere's nearest point; the hierarchy stores 1-device depth and keeps the
    // furthest.
    const double object = double(view[18]) + double(view[19]) / near_z;
    float furthest = 0;
    for (int y = y0; y <= y1; ++y)
    {
        const float *row = depth + std::size_t(y) * width;
        for (int x = x0; x <= x1; ++x)
            furthest = std::max(furthest, row[x]);
    }
    if (!(furthest < 1.f))
        return false;
    const double occluder = 1.0 - double(furthest); // smallest reversed depth over the footprint (furthest surface)
    // Hidden only with a relative depth margin (0.2%) plus an absolute guard for float storage near 1.
    return object < occluder * (1 - 2e-3) - 4e-7;
}
}
