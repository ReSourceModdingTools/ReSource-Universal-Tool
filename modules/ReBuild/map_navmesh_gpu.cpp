// Original vendor-neutral GPU classification. Geometry preparation matches the
// actual retained Z-up Recast fork, not generic Y-up Recast conventions.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "engine/shader_compile_cache.hpp"
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include "modules/ReBuild/map_navmesh_gpu.hpp"
#include "engine/map_graphics_device.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <stdexcept>
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")
namespace rsr::map
{
namespace
{
using Microsoft::WRL::ComPtr;
void need(bool good, const char *why)
{
    if (!good)
        throw std::runtime_error(why);
}
void check(HRESULT value, const char *why)
{
    if (FAILED(value))
        throw std::runtime_error(std::string(why) + " (HRESULT " + std::to_string(static_cast<unsigned long>(value)) +
                                 ")");
}
struct F4
{
    float x, y, z, w;
};
struct Triangle
{
    F4 a, b, c;
};
struct Constants
{
    std::uint32_t count;
    float threshold;
    std::uint32_t pad0{}, pad1{};
};
static_assert(sizeof(Triangle) == 48 && sizeof(Constants) == 16);
const char shader[] = R"HLSL(
struct Triangle{float4 a,b,c;};
StructuredBuffer<Triangle> triangles:register(t0);
RWStructuredBuffer<uint> classes:register(u0);
cbuffer Limits:register(b0){uint count;float threshold;uint pad0,pad1;}
[numthreads(64,1,1)]void main(uint3 dispatch:SV_DispatchThreadID){
 uint i=dispatch.x;if(i>=count)return;
 precise float3 ab=triangles[i].b.xyz-triangles[i].a.xyz;
 precise float3 ac=triangles[i].c.xyz-triangles[i].a.xyz;
 precise float3 n=cross(ab,ac);precise float square=dot(n,n);
 if(!isfinite(square)||square<=1e-20){classes[i]=2;return;}
 precise float z=n.z/sqrt(square);
 // Differences from CPU sqrt/FMA and threshold rounding are isolated from
 // final decisions; the retained native CPU handles every uncertain result.
 if(!isfinite(z)||abs(z-threshold)<=0.0001){classes[i]=2;return;}
 classes[i]=z>threshold?1:0;
}
)HLSL";
struct Cache
{
    std::timed_mutex mutex;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11ComputeShader> compute;
    std::string name;
};
Cache &cache()
{
    static Cache value;
    return value;
}
std::string utf8(const wchar_t *text)
{
    auto count = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (count <= 1)
        return {};
    std::string out(std::size_t(count), 0);
    WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), count, nullptr, nullptr);
    out.pop_back();
    return out;
}
void initialize(Cache &c)
{
    if (c.device && c.context && c.compute && SUCCEEDED(c.device->GetDeviceRemovedReason()))
        return;
    c.compute.Reset();
    c.context.Reset();
    c.device.Reset();
    c.name.clear();
    ComPtr<IDXGIFactory1> factory;
    check(CreateDXGIFactory1(IID_PPV_ARGS(&factory)), "Enumerate navigation GPU adapters");
    ComPtr<IDXGIFactory6> modern;
    factory.As(&modern);
    const D3D_FEATURE_LEVEL levels[]{D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    for (UINT index = 0; index < 64; ++index)
    {
        ComPtr<IDXGIAdapter1> adapter;
        auto hr = modern ? modern->EnumAdapterByGpuPreference(index, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
                                                              IID_PPV_ARGS(&adapter))
                         : factory->EnumAdapters1(index, &adapter);
        if (hr == DXGI_ERROR_NOT_FOUND)
            break;
        check(hr, "Read navigation GPU adapter");
        DXGI_ADAPTER_DESC1 desc{};
        check(adapter->GetDesc1(&desc), "Read navigation GPU capabilities");
        if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)
            continue;
        D3D_FEATURE_LEVEL got{};
        hr = D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, levels, 2, D3D11_SDK_VERSION,
                               &c.device, &got, &c.context);
        if (hr == E_INVALIDARG)
            hr = D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, levels + 1, 1, D3D11_SDK_VERSION,
                                   &c.device, &got, &c.context);
        if (SUCCEEDED(hr) && got >= D3D_FEATURE_LEVEL_11_0)
        {
            c.name = "D3D11 GPU walkability: " + utf8(desc.Description);
            if (c.name.size() > 128)
            {
                c.name.resize(128);
                while (!c.name.empty() && (static_cast<unsigned char>(c.name.back()) & 0xc0) == 0x80)
                    c.name.pop_back();
                if (!c.name.empty() && static_cast<unsigned char>(c.name.back()) >= 0xc0)
                    c.name.pop_back();
            }
            break;
        }
        c.context.Reset();
        c.device.Reset();
    }
    need(c.device != nullptr, "No hardware D3D11 feature-level11 adapter; CPU classification required");
    ComPtr<ID3DBlob> bytecode, errors;
    auto hr = rsr::compile_shader_cached(
        shader, sizeof(shader) - 1, "ReSource navigation slope classification", nullptr, nullptr, "main", "cs_5_0",
        D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_IEEE_STRICTNESS, 0, &bytecode, &errors);
    check(hr, "Compile navigation GPU classifier");
    check(c.device->CreateComputeShader(bytecode->GetBufferPointer(), bytecode->GetBufferSize(), nullptr, &c.compute),
          "Create navigation GPU classifier");
}
}
bool run_map_navmesh_gpu_prepass(std::span<const CompileTriangle> source, float slope,
                                 std::vector<std::uint8_t> &output, std::string &backend, std::string &error,
                                 const std::atomic_bool *cancel)
{
    error.clear();
    try
    {
        need(!source.empty(), "GPU navigation input is empty");
        need(std::isfinite(slope) && slope >= 1 && slope <= 60, "GPU navigation slope must be 1..60 degrees");
        auto alive = [&]() {
            need(!cancel || !cancel->load(std::memory_order_relaxed), "GPU navigation classification cancelled");
        };
        alive();
        auto &c = cache();
        std::unique_lock<std::timed_mutex> lock(c.mutex, std::defer_lock);
        while (!lock.try_lock_for(std::chrono::milliseconds(2)))
            alive();
        alive();
        initialize(c);
        alive();
        // D3D11 guarantees buffers up to D3D11_REQ_RESOURCE_SIZE_IN_MEGABYTES_EXPRESSION_A_TERM MiB on every device.
        need(source.size() * (sizeof(Triangle) + sizeof(std::uint32_t) * 2) <
                 std::size_t(D3D11_REQ_RESOURCE_SIZE_IN_MEGABYTES_EXPRESSION_A_TERM) * 1024 * 1024,
             "GPU navigation buffers exceed the D3D11 resource size; CPU classification required");
        std::vector<Triangle> triangles;
        triangles.reserve(source.size());
        for (std::size_t i = 0; i < source.size(); ++i)
        {
            if ((i & 1023) == 0)
                alive();
            const auto &t = source[i];
            std::array<Vec3, 3> points;
            Vec3 normal{};
            for (unsigned j = 0; j < 3; ++j)
            {
                points[j] = t.vertices[j].position;
                normal = normal + t.vertices[j].normal;
                for (double value : {points[j].x, points[j].y, points[j].z, t.vertices[j].normal.x,
                                     t.vertices[j].normal.y, t.vertices[j].normal.z})
                    need(std::isfinite(value), "GPU navigation input coordinate/normal invalid");
            }
            auto winding = cross(points[1] - points[0], points[2] - points[0]);
            need(length(winding) > 1e-8, "Degenerate navigation source triangle");
            if (dot(winding, normal) < 0)
                std::swap(points[1], points[2]);
            auto cast = [](Vec3 p) {
                return F4{float(p.x), float(p.y), float(p.z), 0};
            };
            triangles.push_back({cast(points[0]), cast(points[1]), cast(points[2])});
        }
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth = UINT(triangles.size() * sizeof(Triangle));
        desc.Usage = D3D11_USAGE_IMMUTABLE;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        desc.StructureByteStride = sizeof(Triangle);
        D3D11_SUBRESOURCE_DATA initial{triangles.data(), 0, 0};
        ComPtr<ID3D11Buffer> input;
        check(c.device->CreateBuffer(&desc, &initial, &input), "Create navigation GPU input");
        D3D11_SHADER_RESOURCE_VIEW_DESC view{};
        view.Format = DXGI_FORMAT_UNKNOWN;
        view.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
        view.Buffer.NumElements = UINT(triangles.size());
        ComPtr<ID3D11ShaderResourceView> srv;
        check(c.device->CreateShaderResourceView(input.Get(), &view, &srv), "Create navigation GPU input view");
        desc = {};
        desc.ByteWidth = UINT(source.size() * 4);
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        desc.StructureByteStride = 4;
        ComPtr<ID3D11Buffer> result;
        check(c.device->CreateBuffer(&desc, nullptr, &result), "Create navigation GPU result");
        D3D11_UNORDERED_ACCESS_VIEW_DESC target{};
        target.Format = DXGI_FORMAT_UNKNOWN;
        target.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        target.Buffer.NumElements = UINT(source.size());
        ComPtr<ID3D11UnorderedAccessView> uav;
        check(c.device->CreateUnorderedAccessView(result.Get(), &target, &uav), "Create navigation GPU result view");
        desc.BindFlags = 0;
        desc.MiscFlags = 0;
        desc.StructureByteStride = 0;
        desc.Usage = D3D11_USAGE_STAGING;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Buffer> staging;
        check(c.device->CreateBuffer(&desc, nullptr, &staging), "Create navigation GPU readback");
        Constants constants{UINT(source.size()), std::cos(slope / 180.0f * 3.14159265358979323846f)};
        desc = {};
        desc.ByteWidth = sizeof(Constants);
        desc.Usage = D3D11_USAGE_IMMUTABLE;
        desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        initial = {&constants, 0, 0};
        ComPtr<ID3D11Buffer> limits;
        check(c.device->CreateBuffer(&desc, &initial, &limits), "Create navigation GPU limits");
        auto groups = UINT((source.size() + 63) / 64);
        need(groups && groups <= D3D11_CS_DISPATCH_MAX_THREAD_GROUPS_PER_DIMENSION,
             "Navigation GPU dispatch dimension exceeded");
        alive();
        ID3D11ShaderResourceView *sources[]{srv.Get()};
        ID3D11UnorderedAccessView *targets[]{uav.Get()};
        ID3D11Buffer *buffers[]{limits.Get()};
        c.context->CSSetShader(c.compute.Get(), nullptr, 0);
        c.context->CSSetShaderResources(0, 1, sources);
        c.context->CSSetUnorderedAccessViews(0, 1, targets, nullptr);
        c.context->CSSetConstantBuffers(0, 1, buffers);
        c.context->Dispatch(groups, 1, 1);
        ID3D11UnorderedAccessView *no_target[]{nullptr};
        ID3D11ShaderResourceView *no_source[]{nullptr};
        ID3D11Buffer *no_buffer[]{nullptr};
        c.context->CSSetUnorderedAccessViews(0, 1, no_target, nullptr);
        c.context->CSSetShaderResources(0, 1, no_source);
        c.context->CSSetConstantBuffers(0, 1, no_buffer);
        c.context->CSSetShader(nullptr, nullptr, 0);
        c.context->CopyResource(staging.Get(), result.Get());
        {
            MapGpuCompletion completion(c.device.Get(), c.context.Get());
            completion.wait(completion.mark(), [&] { alive(); });
        }
        std::vector<std::uint8_t> classes(source.size());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        check(c.context->Map(staging.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped),
              "Read navigation GPU result");
        auto *values = static_cast<const std::uint32_t *>(mapped.pData);
        bool valid = true;
        for (std::size_t i = 0; i < classes.size(); ++i)
        {
            valid &= values[i] <= 2;
            classes[i] = std::uint8_t(values[i]);
        }
        c.context->Unmap(staging.Get(), 0);
        need(valid, "Navigation GPU returned invalid classification");
        alive();
        output = std::move(classes);
        backend = c.name;
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bsp::CandidateNavmeshCallback make_gpu_candidate_navmesh_callback(NavMeshOptions options)
{
    return [options](const CompileResult &scene, std::string_view map, bsp::CandidateNavmeshOutput &output,
                     std::string &error, const std::atomic_bool *cancel) {
        auto job = options;
        job.cancel = cancel;
        job.walkability_prepass = [cancel](std::span<const CompileTriangle> triangles, float slope,
                                           std::vector<std::uint8_t> &classes, std::string &backend, std::string &why) {
            return run_map_navmesh_gpu_prepass(triangles, slope, classes, backend, why, cancel);
        };
        auto callback = make_candidate_navmesh_callback(job);
        return callback(scene, map, output, error, cancel);
    };
}
}
