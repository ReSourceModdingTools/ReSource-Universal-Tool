#pragma once
#include <d3d11.h>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <sstream>
#include "engine/map_graphics_device.hpp"
#include <iomanip>
#include <string>
#pragma comment(lib, "dxgi.lib")
// Hardware GPU only: shared vendor-neutral high-performance adapter selection, no software fallback.
inline const char *RsxEfctD3DDriverName()
{
    return "hardware";
}
inline std::string RsxEfctAdapterName(const wchar_t *name)
{
    std::string out;
    for (; *name; ++name)
        out += char(*name < 128 ? *name : '?');
    return out;
}
inline HRESULT RsxEfctCreateD3DDevice(ID3D11Device **device, ID3D11DeviceContext **context,
                                      D3D_FEATURE_LEVEL *level = nullptr, UINT flags = 0)
{
    auto gpu = rsr::create_map_hardware_device(flags);
    if (level)
        *level = gpu.device->GetFeatureLevel();
    *device = gpu.device.Detach();
    if (context)
        *context = gpu.context.Detach();
    return S_OK;
}
inline std::string RsxEfctDescribeD3DDevice(ID3D11Device *device)
{
    using Microsoft::WRL::ComPtr;
    ComPtr<IDXGIDevice> dxgi;
    auto hr = device->QueryInterface(IID_PPV_ARGS(&dxgi));
    if (FAILED(hr))
        throw std::runtime_error("D3D adapter identity unavailable");
    ComPtr<IDXGIAdapter> adapter;
    if (FAILED(dxgi->GetAdapter(&adapter)))
        throw std::runtime_error("D3D adapter unavailable");
    DXGI_ADAPTER_DESC desc{};
    if (FAILED(adapter->GetDesc(&desc)))
        throw std::runtime_error("D3D adapter description unavailable");
    LARGE_INTEGER driver{};
    hr = adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &driver);
    if (FAILED(hr))
        throw std::runtime_error("D3D driver identity unavailable");
    std::ostringstream out;
    out << "backend=" << RsxEfctD3DDriverName() << " adapter=" << RsxEfctAdapterName(desc.Description) << " vendor=0x"
        << std::hex << desc.VendorId << " device=0x" << desc.DeviceId << " LUID=" << std::setw(8) << std::setfill('0')
        << uint32_t(desc.AdapterLuid.HighPart) << ":" << std::setw(8) << desc.AdapterLuid.LowPart << std::dec
        << " driver=" << HIWORD(driver.HighPart) << "." << LOWORD(driver.HighPart) << "." << HIWORD(driver.LowPart)
        << "." << LOWORD(driver.LowPart);
    return out.str();
}
