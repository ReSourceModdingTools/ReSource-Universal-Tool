#include "engine/map_graphics_device.hpp"
#include "foundation/core.hpp"
#include "foundation/job_log.hpp"
#include "foundation/load_trace.hpp"
#include <d3d11_4.h>
#include <algorithm>
#include <deque>
#include <iterator>
#include <mutex>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
namespace rsr
{
MapGraphicsDevice create_map_hardware_device(unsigned flags)
{
    using Microsoft::WRL::ComPtr;
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))
        throw Error("Cannot enumerate hardware graphics adapters");
    ComPtr<IDXGIFactory6> modern;
    factory.As(&modern);
    struct Candidate
    {
        ComPtr<IDXGIAdapter1> adapter;
        DXGI_ADAPTER_DESC1 description;
    };
    std::vector<Candidate> candidates;
    for (unsigned i = 0; i < 64; ++i)
    {
        ComPtr<IDXGIAdapter1> adapter;
        HRESULT hr =
            modern ? modern->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter))
                   : factory->EnumAdapters1(i, &adapter);
        if (hr == DXGI_ERROR_NOT_FOUND)
            break;
        if (FAILED(hr))
            throw Error("Hardware adapter enumeration failed");
        DXGI_ADAPTER_DESC1 desc{};
        if (FAILED(adapter->GetDesc1(&desc)))
            continue;
        if (!(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE))
            candidates.push_back({std::move(adapter), desc});
    }
    std::stable_sort(candidates.begin(), candidates.end(), [](const auto &a, const auto &b) {
        return a.description.DedicatedVideoMemory > b.description.DedicatedVideoMemory;
    });
    constexpr D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    for (const auto &candidate : candidates)
    {
        MapGraphicsDevice result;
        D3D_FEATURE_LEVEL feature{};
        auto hr = D3D11CreateDevice(candidate.adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, flags, levels, 2,
                                    D3D11_SDK_VERSION, &result.device, &feature, &result.context);
        if (hr == E_INVALIDARG)
            hr = D3D11CreateDevice(candidate.adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, flags, levels + 1, 1,
                                   D3D11_SDK_VERSION, &result.device, &feature, &result.context);
        if (SUCCEEDED(hr) && feature >= D3D_FEATURE_LEVEL_11_0)
        {
            result.adapter = candidate.adapter;
            result.description = candidate.description;
            char name[512]{};
            WideCharToMultiByte(CP_UTF8, 0, result.description.Description, -1, name, sizeof name, nullptr, nullptr);
            load_trace(std::string("graphics: ") + name +
                       " dedicated MiB=" + std::to_string(result.description.DedicatedVideoMemory >> 20));
            return result;
        }
    }
    throw Error("No suitable Direct3D11 hardware GPU is available");
}
namespace
{
struct DevicePool
{
    std::mutex lock;
    std::vector<MapComputeDeviceLease> idle;
};
// Intentionally never destroyed: leased devices may be released during process teardown.
DevicePool &device_pool()
{
    static auto *pool = new DevicePool;
    return *pool;
}
}
MapComputeDeviceLease::MapComputeDeviceLease(MapComputeDeviceLease &&other) noexcept
    : gpu(std::move(other.gpu)), flags(other.flags)
{
    other.gpu = {};
}
MapComputeDeviceLease &MapComputeDeviceLease::operator=(MapComputeDeviceLease &&other) noexcept
{
    if (this != &other)
    {
        MapComputeDeviceLease old(std::move(*this)); // returns the previous device to the pool
        gpu = std::move(other.gpu);
        flags = other.flags;
        other.gpu = {};
    }
    return *this;
}
MapComputeDeviceLease::~MapComputeDeviceLease()
{
    if (!gpu.device || !gpu.context || FAILED(gpu.device->GetDeviceRemovedReason()))
        return;
    gpu.context->ClearState();
    gpu.context->Flush(); // lets the runtime run deferred destruction of the job's resources
    auto &pool = device_pool();
    MapComputeDeviceLease idle;
    idle.gpu = std::move(gpu);
    idle.flags = flags;
    gpu = {};
    try
    {
        std::lock_guard guard(pool.lock);
        pool.idle.push_back(std::move(idle));
    }
    catch (...)
    {
        // Allocation failure: the device is released instead of pooled.
    }
}
MapComputeDeviceLease lease_map_compute_device(unsigned flags)
{
    auto &pool = device_pool();
    for (;;)
    {
        MapComputeDeviceLease lease;
        {
            std::lock_guard guard(pool.lock);
            auto found = std::find_if(pool.idle.rbegin(), pool.idle.rend(),
                                      [&](const MapComputeDeviceLease &entry) { return entry.flags == flags; });
            if (found == pool.idle.rend())
                break;
            lease = std::move(*found);
            pool.idle.erase(std::next(found).base());
        }
        if (SUCCEEDED(lease.gpu.device->GetDeviceRemovedReason()))
            return lease;
        lease.gpu = {}; // removed while idle (driver update/TDR): drop it and keep looking
    }
    MapComputeDeviceLease lease;
    lease.gpu = create_map_hardware_device(flags);
    lease.flags = flags;
    return lease;
}
struct MapGpuCompletion::Impl
{
    Microsoft::WRL::ComPtr<ID3D11Device> device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext4> context4;
    Microsoft::WRL::ComPtr<ID3D11Fence> fence;
    HANDLE event{};
    unsigned long long issued{}, flushed{}, completed{};
    std::deque<std::pair<unsigned long long, Microsoft::WRL::ComPtr<ID3D11Query>>> pending;
    std::vector<Microsoft::WRL::ComPtr<ID3D11Query>> spare;
    void removed() const
    {
        const HRESULT reason = device->GetDeviceRemovedReason();
        if (FAILED(reason))
            throw std::runtime_error("GPU device removed (HRESULT " + std::to_string(unsigned(reason)) + ")");
    }
};
MapGpuCompletion::MapGpuCompletion(ID3D11Device *device, ID3D11DeviceContext *context) : impl(std::make_unique<Impl>())
{
    impl->device = device;
    impl->context = context;
    Microsoft::WRL::ComPtr<ID3D11Device5> device5;
    if (SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&device5))) &&
        SUCCEEDED(context->QueryInterface(IID_PPV_ARGS(&impl->context4))) &&
        SUCCEEDED(device5->CreateFence(0, D3D11_FENCE_FLAG_NONE, IID_PPV_ARGS(&impl->fence))))
        impl->event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!impl->event)
    {
        impl->fence.Reset();
        impl->context4.Reset();
    }
}
MapGpuCompletion::~MapGpuCompletion()
{
    if (impl && impl->event)
        CloseHandle(impl->event);
}
unsigned long long MapGpuCompletion::mark()
{
    auto &s = *impl;
    const unsigned long long marker = s.issued + 1;
    // Every marker is an event query: retiring it through GetData is what tells the runtime that earlier
    // copies finished, so callers can Map(D3D11_MAP_FLAG_DO_NOT_WAIT) after wait(). A completed ID3D11Fence
    // alone does not update that tracking. The fence (signalled after the query) only provides the wakeup.
    Microsoft::WRL::ComPtr<ID3D11Query> query;
    if (!s.spare.empty())
    {
        query = std::move(s.spare.back());
        s.spare.pop_back();
    }
    else
    {
        D3D11_QUERY_DESC desc{};
        desc.Query = D3D11_QUERY_EVENT;
        if (FAILED(s.device->CreateQuery(&desc, &query)))
            throw std::runtime_error("Create GPU completion query failed");
    }
    s.context->End(query.Get());
    s.pending.emplace_back(marker, std::move(query));
    if (s.fence && FAILED(s.context4->Signal(s.fence.Get(), marker)))
        throw std::runtime_error("GPU completion fence signal failed");
    s.issued = marker;
    return marker;
}
void MapGpuCompletion::wait(unsigned long long marker, const std::function<void()> &poll)
{
    auto &s = *impl;
    if (marker > s.issued)
        throw std::runtime_error("GPU completion marker was never issued");
    if (marker <= s.completed)
        return;
    if (s.flushed < s.issued)
    {
        s.context->Flush();
        s.flushed = s.issued;
    }
    if (s.fence)
    {
        bool armed = false;
        for (;;)
        {
            const unsigned long long value = s.fence->GetCompletedValue();
            s.removed(); // a removed device reports UINT64_MAX as completed
            if (value >= marker)
                break; // the GPU passed the query too; retire it below so the runtime sees the completion
            if (poll)
                poll();
            if (!armed)
            {
                if (FAILED(s.fence->SetEventOnCompletion(marker, s.event)))
                    throw std::runtime_error("GPU completion fence event failed");
                armed = true;
            }
            // Wakes on completion; the timeout only bounds cancel/deadline/removal latency.
            WaitForSingleObject(s.event, 1);
        }
    }
    for (;;)
    {
        while (!s.pending.empty())
        {
            BOOL done = FALSE;
            const HRESULT ready =
                s.context->GetData(s.pending.front().second.Get(), &done, sizeof(done), D3D11_ASYNC_GETDATA_DONOTFLUSH);
            if (ready == S_OK && done)
            {
                s.completed = s.pending.front().first;
                s.spare.push_back(std::move(s.pending.front().second));
                s.pending.pop_front();
                continue;
            }
            if (FAILED(ready))
                throw std::runtime_error("GPU completion/device failure");
            break;
        }
        if (s.completed >= marker)
        {
            rsr::job_log::beat();
            return;
        }
        s.removed();
        if (poll)
            poll();
        if (s.fence)
            SwitchToThread(); // fence already reached: the query result is only a runtime round trip away
        else
            Sleep(1);
    }
}
}
