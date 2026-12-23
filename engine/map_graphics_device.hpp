#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <d3d11.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <functional>
#include <memory>
namespace rsr
{
struct MapGraphicsDevice
{
    Microsoft::WRL::ComPtr<ID3D11Device> device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
    Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
    DXGI_ADAPTER_DESC1 description{};
};
// Hardware only, vendor-neutral high-performance adapter selection.
MapGraphicsDevice create_map_hardware_device(unsigned flags = 0);
// Compute device on loan from a process-wide pool keyed by creation flags. Repeated GPU jobs (preview
// lighting, bake visibility passes) skip adapter enumeration and device creation. On release the
// context state is cleared and flushed before the device returns to the pool; removed devices are
// dropped. One lease is used by one thread at a time, like any D3D11 immediate context.
struct MapComputeDeviceLease
{
    MapGraphicsDevice gpu;
    unsigned flags{};
    MapComputeDeviceLease() = default;
    MapComputeDeviceLease(MapComputeDeviceLease &&other) noexcept;
    MapComputeDeviceLease &operator=(MapComputeDeviceLease &&other) noexcept;
    MapComputeDeviceLease(const MapComputeDeviceLease &) = delete;
    MapComputeDeviceLease &operator=(const MapComputeDeviceLease &) = delete;
    ~MapComputeDeviceLease();
};
MapComputeDeviceLease lease_map_compute_device(unsigned flags = 0);
// In-order completion markers on an immediate context. Each marker is an event query, retired through
// GetData so resources written before it can be mapped with D3D11_MAP_FLAG_DO_NOT_WAIT after wait().
// When the runtime and driver support ID3D11Fence, an OS event on a fence signalled after the query wakes
// the wait as soon as the GPU reaches the marker; otherwise the queries are polled every 1 ms. mark() queues a marker after all previously submitted work without flushing;
// wait() flushes once and blocks until the marker completes, calling poll() (which may throw for
// cancel/deadline) between waits. Throws on device removal.
class MapGpuCompletion
{
  public:
    MapGpuCompletion(ID3D11Device *device, ID3D11DeviceContext *context);
    ~MapGpuCompletion();
    MapGpuCompletion(const MapGpuCompletion &) = delete;
    MapGpuCompletion &operator=(const MapGpuCompletion &) = delete;
    unsigned long long mark();
    void wait(unsigned long long marker, const std::function<void()> &poll);

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
}
