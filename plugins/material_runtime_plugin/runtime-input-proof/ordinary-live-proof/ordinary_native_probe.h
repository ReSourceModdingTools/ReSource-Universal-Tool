#pragma once

#include "ordinary_draw_adapter.h"

#include <Windows.h>

namespace resource::materials::native
{

inline constexpr std::uint64_t DemoMaterial = 0x65738136b567997a;
inline constexpr std::uint64_t DemoModel = 0x47eaece0cadf0168;
inline constexpr std::uint64_t DamageArrowMaterial = 0xcea5f870d56c92ab;
inline constexpr std::uint64_t DamageArrowModel = 0x4242fa16986b4e6b;
inline constexpr std::uint64_t SonarMaterial = 0x6eab486de4e5dc11;
inline constexpr std::uint64_t SonarModel = 0xb768d6177368d7da;
inline constexpr std::uint64_t BeaconMaterial = 0x114a60d88d437a8b;
inline constexpr std::uint64_t BeaconModel = 0x6851032795557998;
inline constexpr std::uint64_t CompassMaterial = 0xc153824425b53d90;
inline constexpr std::uint64_t CompassModel = 0x02ddb385aa8e3185;
inline constexpr std::uint64_t WedgeMaterial = 0xa71b9a472697251b;
inline constexpr std::uint64_t WedgeModel = 0x9ad1672b242c8dc5;
inline constexpr std::uint64_t DefenderChargeMaterial = 0xccec2519d17d5965;
inline constexpr std::uint64_t DefenderChargeModel = 0x86547965374cba35;
inline constexpr std::uint64_t RailgunChargeMaterial = 0x5c96994b179bb9b2;
inline constexpr std::uint64_t RailgunChargeModel = 0xd480e11de51d1429;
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
// Resolve the specifically packaged shader assets and require a prior clean
// ordinary draw with those pointers in the current controlled session.
bool EnableOrdinaryBinding(std::uint64_t material = 0) noexcept;

} // namespace resource::materials::native
