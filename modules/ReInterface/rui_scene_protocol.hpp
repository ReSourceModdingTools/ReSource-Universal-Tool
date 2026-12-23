#pragma once
#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <string>
#include <array>
#include <memory>
#include <cstdint>

namespace resource::rui_scene
{
using Microsoft::WRL::ComPtr;

inline constexpr unsigned target_count = 10;
inline constexpr unsigned target_planes = 4;
inline constexpr unsigned scene_channel = target_count * target_planes;
inline constexpr unsigned world_channel = scene_channel + 1;
inline constexpr unsigned target_channel(unsigned slot, unsigned plane)
{
    return slot * target_planes + plane;
}

struct WorldState
{
    std::uint32_t version = 1;
    std::uint32_t depthEnabled{}, depthWrite{}, depthFunction{}, depthFormat{}, depthViewFlags{};
    std::uint32_t stencilEnabled{}, stencilRef{}, depthClip{}, scissorEnabled{};
};

inline std::wstring name(DWORD pid, unsigned channel = scene_channel)
{
    const auto suffix = std::to_wstring(pid);
    if (channel < scene_channel)
        return L"Local\\ReSource.Rui.Target." + suffix + L"." + std::to_wstring(channel / target_planes) + L"." +
               std::to_wstring(channel % target_planes);
    if (channel == world_channel)
        return L"Local\\ReSource.Rui.World." + suffix;
    return L"Local\\ReSource.Rui.Scene." + suffix;
}

inline bool supported(DXGI_FORMAT format)
{
    return format == DXGI_FORMAT_R8G8B8A8_UNORM || format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ||
           format == DXGI_FORMAT_B8G8R8A8_UNORM || format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB ||
           format == DXGI_FORMAT_B8G8R8X8_UNORM || format == DXGI_FORMAT_B8G8R8X8_UNORM_SRGB ||
           format == DXGI_FORMAT_R16G16B16A16_FLOAT || format == DXGI_FORMAT_R10G10B10A2_UNORM ||
           format == DXGI_FORMAT_R11G11B10_FLOAT || format == DXGI_FORMAT_R8G8_UNORM ||
           format == DXGI_FORMAT_R16G16_FLOAT || format == DXGI_FORMAT_R16_FLOAT || format == DXGI_FORMAT_R32_FLOAT ||
           format == DXGI_FORMAT_R8_UNORM;
}

} // namespace resource::rui_scene
