#pragma once

#include "ordinary_draw_adapter.h"

#include <Windows.h>

namespace resource::materials::native
{

// Materials with a value source or a draw path of their own. All others are rows of the contract list.
inline constexpr std::uint64_t DemoMaterial = 0x65738136b567997a;
inline constexpr std::uint64_t SonarMaterial = 0x6eab486de4e5dc11;
inline constexpr std::uint64_t SonarModel = 0xb768d6177368d7da;
inline constexpr std::uint64_t CameraMonitorMaterial = 0x7ae3d6730e8ed128;
inline constexpr std::uint64_t CameraMonitorModel = 0xb1f0a7fd8d1f0a4b;

enum class Event
{
    ModelApproved,
    CommandRegistered,
    CommandReplayed,
    CommandRejected,
    MaterialSelected,
    DrawObserved,
    BindRejected,
    DrawBound,
    TrackedModelEntry,
    TrackedStudioEntry,
    TrackedHeaderRejected,
    FastReplayOwned,
    FastRowsPacked,
    FastDrawSelected,
    CameraFeedReady,
    CameraFeedMissing,
};

struct Config
{
    bool (*imageVerified)(HMODULE image) noexcept {};
    bool (*resolveOwner)(const void *renderable, const void *modelHeader, std::uint64_t expectedModel,
                         DrawLease &result) noexcept {};
    std::shared_ptr<const Snapshot> (*acquireSnapshot)() noexcept {};
    std::uint64_t (*session)() noexcept {};
    void (*onEvent)(Event event, const DrawLease &actor, bool b13, bool t127) noexcept {};
    ID3D11PixelShader *approvedColorShader{};
    bool bindEnabled{};
    std::uint64_t (*trackedModel)(const void *renderable) noexcept {};
    bool (*hasDrawOwners)() noexcept {};
    bool (*hasSonarOwners)() noexcept {};
    bool (*hasMonitorOwners)() noexcept {};
};

// Call explicitly on an initialized development build. The loader module has
// process lifetime because stock queues can contain its executor address.
bool StartOrdinaryObservation(const Config &config) noexcept;
bool RefreshFastObservationShaderSet(std::uint64_t model) noexcept;
std::array<std::uint64_t, 2> SonarObserverMicroseconds() noexcept;
std::uint32_t MonitorLastDrawSite() noexcept;
struct MonitorRasterStatus
{
    std::uint64_t queries{};
    std::uint64_t samples{};
    std::uint32_t targetWidth{};
    std::uint32_t targetHeight{};
    std::uint32_t targetFormat{};
    std::uint32_t textureInputs{};
    std::uint32_t colorWriteMask{};
    std::uint32_t colorReadback{};
    std::uint32_t magentaPixels{};
    std::uint64_t magentaBounds{};
};
MonitorRasterStatus MonitorRasterization() noexcept;
std::uint64_t TitanForegroundNoiseDraws() noexcept;
// The engine's asset with this GUID, or nullptr when it is not loaded.
const void *LoadedAsset(std::uint64_t guid) noexcept;
// Resolve the specifically packaged shader assets and require a prior clean
// ordinary draw with those pointers in the current controlled session.
bool EnableOrdinaryBinding(std::uint64_t material = 0) noexcept;

} // namespace resource::materials::native
