#pragma once
// D3D11 helpers of the map compute jobs: a leased hardware device, its size limits and bounded input buffers.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include "engine/map_graphics_device.hpp"
#include "formats/map_document.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace rsr::map::gpu
{
using Microsoft::WRL::ComPtr;
inline void need(bool good, const char *why)
{
    if (!good)
        throw std::runtime_error(why);
}
inline void check(HRESULT result, const char *why)
{
    if (FAILED(result))
        throw std::runtime_error(std::string(why) + " (HRESULT " + std::to_string(static_cast<unsigned long>(result)) +
                                 ")");
}
// A coordinate the float bounds of the compute shaders hold for.
inline bool finite(Vec3 p)
{
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z) && std::abs(p.x) <= 1e7 &&
           std::abs(p.y) <= 1e7 && std::abs(p.z) <= 1e7;
}
struct Device
{
    MapComputeDeviceLease lease; // pooled device; returns (state cleared) after every resource below is released
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    DXGI_ADAPTER_DESC1 desc{};
};
inline Device make_device()
{
    Device result;
    result.lease = lease_map_compute_device(D3D11_CREATE_DEVICE_SINGLETHREADED);
    result.device = result.lease.gpu.device;
    result.context = result.lease.gpu.context;
    result.desc = result.lease.gpu.description;
    return result;
}
// D3D11 maximum size of one resource: min(max(128 MiB, 0.25 x dedicated VRAM), 2048 MiB)
// (D3D11_REQ_RESOURCE_SIZE_IN_MEGABYTES_EXPRESSION_A/B/C_TERM), also bounded by UINT ByteWidth.
inline std::size_t resource_limit(const Device &device)
{
    const double mib = (std::min)((std::max)(double(D3D11_REQ_RESOURCE_SIZE_IN_MEGABYTES_EXPRESSION_A_TERM),
                                             double(D3D11_REQ_RESOURCE_SIZE_IN_MEGABYTES_EXPRESSION_B_TERM) *
                                                 double(device.desc.DedicatedVideoMemory) / (1024. * 1024.)),
                                  double(D3D11_REQ_RESOURCE_SIZE_IN_MEGABYTES_EXPRESSION_C_TERM));
    return std::size_t((std::min<double>)(mib * 1024. * 1024., double((std::numeric_limits<UINT>::max)())));
}
// Memory the adapter can place resources in: dedicated video plus shared system memory.
inline std::size_t adapter_memory(const Device &device)
{
    const std::uint64_t total = std::uint64_t(device.desc.DedicatedVideoMemory) + device.desc.DedicatedSystemMemory +
                                device.desc.SharedSystemMemory;
    return total ? std::size_t((std::min<std::uint64_t>)(total, (std::numeric_limits<std::size_t>::max)()))
                 : (std::numeric_limits<std::size_t>::max)();
}
// An immutable structured buffer of values (1 zero row when there are none). bytes: what the job holds so far.
template <class T>
ComPtr<ID3D11ShaderResourceView> input_buffer(Device &device, const std::vector<T> &values, std::size_t &bytes)
{
    const std::size_t count = (std::max<std::size_t>)(1, values.size()), total = adapter_memory(device);
    need(count <= resource_limit(device) / sizeof(T),
         "GPU input buffer exceeds the D3D11 resource size limit of this adapter");
    need(bytes <= total && count * sizeof(T) <= total - bytes, "GPU input buffers exceed this adapter's memory");
    bytes += count * sizeof(T);
    T empty{};
    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth = UINT(count * sizeof(T));
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    desc.StructureByteStride = sizeof(T);
    D3D11_SUBRESOURCE_DATA data{};
    data.pSysMem = values.empty() ? &empty : values.data();
    ComPtr<ID3D11Buffer> buffer;
    check(device.device->CreateBuffer(&desc, &data, &buffer), "Create bounded GPU input");
    D3D11_SHADER_RESOURCE_VIEW_DESC view{};
    view.Format = DXGI_FORMAT_UNKNOWN;
    view.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
    view.Buffer.NumElements = UINT(count);
    ComPtr<ID3D11ShaderResourceView> result;
    check(device.device->CreateShaderResourceView(buffer.Get(), &view, &result), "Create GPU input view");
    return result;
}
// Elements a typed buffer view can address.
inline constexpr std::size_t typed_elements = std::size_t(1) << D3D11_REQ_BUFFER_RESOURCE_TEXEL_COUNT_2_TO_EXP;
}
