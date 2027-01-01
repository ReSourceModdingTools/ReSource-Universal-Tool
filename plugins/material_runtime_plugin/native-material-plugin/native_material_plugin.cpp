#include <bcrypt.h>

#include "game/client/icliententitylist.h"
#include "pluginsystem/ipluginsystem.h"
#include "vpc/interfaces.h"
#include "vscript/languages/squirrel_re/vsquirrel_bridge.h"

#include "native_material_host.h"
#include "material_catalog.h"
#include "script_material_sdk.h"
#include "script_material_values.h"
#include "material_contracts.h"

#ifdef RESOURCE_ORDINARY_OBSERVER
#include "ordinary_native_probe.h"
#include "projected_decal_native.h"
#include "cloak_look.h"
#include "live_materials.h"
#include "plugin_report.h"
#include <cstdio>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <numbers>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace
{
using namespace resource::materials;
std::map<std::pair<std::uint64_t, std::uint64_t>, std::uint64_t> selectedModels;

bool SelectModelAlias(std::uint64_t session, const MaterialKey &key, std::string_view model)
{
    if (!session)
        return false;
    for (const auto &alias : models::Catalog())
    {
        if (alias.name != model || alias.material != key.material)
            continue;
        const std::pair<std::uint64_t, std::uint64_t> slot{(std::uint64_t(key.entitySerial) << 32) | key.entityIndex,
                                                           key.material};
        selectedModels.insert_or_assign(slot, alias.model);
        return true;
    }
    return false;
}

constexpr std::array<unsigned char, 32> AuditedImage{0x40, 0xe5, 0xbc, 0x72, 0x1c, 0xd5, 0x03, 0x41, 0xdf, 0xce, 0x0e,
                                                     0x7d, 0x32, 0x41, 0x9f, 0x21, 0xd7, 0x22, 0xd5, 0x6a, 0xc2, 0xf4,
                                                     0x6f, 0x00, 0xc8, 0x3e, 0x08, 0xf4, 0xc1, 0xd3, 0x95, 0x5f};
constexpr std::uintptr_t EntityTableRva = 0x1F33F58;
constexpr std::uintptr_t EntityListOffset = 0x280050;
constexpr std::size_t EntitySlotBytes = 32;

struct PublishedOwner
{
    host::OwnerIdentity identity;
    const IClientEntity *clientEntity;
};
using Owners = std::map<const void *, PublishedOwner>;

IPluginSystem *plugins{};
std::size_t readyMaterials = 0, allMaterials = 0;
std::thread::id clientThread{};
std::uint64_t lastSession{};
std::uint32_t lastOwnerGeneration{};
std::atomic<std::uint64_t> activeSession{};
std::atomic<std::uintptr_t> entityTable{};
std::optional<ScriptValues> scriptValues;
std::map<std::string, std::uint64_t, std::less<>> routes;
SnapshotPublisher publisher;
Owners owners;
std::atomic<std::shared_ptr<const Owners>> publishedOwners;

#ifdef RESOURCE_ORDINARY_OBSERVER
std::atomic<bool> observing{};
std::atomic<bool> hasDrawOwners{};
std::atomic<bool> hasSonarOwners{};
std::atomic<bool> hasMonitorOwners{};
constexpr std::size_t EventCount = static_cast<std::size_t>(native::Event::CameraFeedMissing) + 1;
std::array<std::atomic<std::uint64_t>, EventCount> counts{};
std::array<std::atomic<std::uint64_t>, EventCount> sonarCounts{};
std::array<std::atomic<std::uint64_t>, EventCount> monitorCounts{};

bool ObserverImageVerified(HMODULE image) noexcept
{
    return image && image == GetModuleHandleW(nullptr);
}

bool ObserverResolve(const void *renderable, const void *modelHeader, std::uint64_t model, DrawLease &result) noexcept
{
    host::OwnerIdentity owner{};
    if (!host::ResolveOrdinaryOwner(renderable, modelHeader, model, owner))
        return false;
    result = {owner.session, owner.generation, owner.entityIndex, owner.entitySerial, owner.renderable, owner.model};
    return true;
}

void ObserverEvent(native::Event event, const DrawLease &lease, bool, bool) noexcept
{
    const auto index = static_cast<std::size_t>(event);
    if (index < counts.size())
        counts[index].fetch_add(1, std::memory_order_relaxed);
    if (index < sonarCounts.size() && lease.model == native::SonarModel)
        sonarCounts[index].fetch_add(1, std::memory_order_relaxed);
    if (index < monitorCounts.size() && lease.model == native::CameraMonitorModel)
        monitorCounts[index].fetch_add(1, std::memory_order_relaxed);
}

std::uint64_t TrackedModel(const void *renderable) noexcept
{
    const auto snapshot = publishedOwners.load();
    if (!snapshot)
        return 0;
    const auto owner = snapshot->find(renderable);
    if (owner == snapshot->end() || owner->second.identity.session != host::CurrentSession())
        return 0;
    return owner->second.identity.model;
}

bool StartObservation()
{
    if (!plugins || !host::CurrentSession() || !entityTable.load())
        return false;
    const auto refresh = [] {
        return (!hasSonarOwners.load(std::memory_order_acquire) ||
                native::RefreshFastObservationShaderSet(native::SonarModel)) &&
               (!hasMonitorOwners.load(std::memory_order_acquire) ||
                native::RefreshFastObservationShaderSet(native::CameraMonitorModel));
    };
    if (observing.load())
        return refresh();
    const native::Config config{ObserverImageVerified,
                                ObserverResolve,
                                []() noexcept { return host::AcquireSnapshot(); },
                                []() noexcept { return host::CurrentSession(); },
                                ObserverEvent,
                                nullptr,
                                false,
                                TrackedModel,
                                []() noexcept { return hasDrawOwners.load(std::memory_order_acquire); },
                                []() noexcept { return hasSonarOwners.load(std::memory_order_acquire); },
                                []() noexcept {
                                    return hasMonitorOwners.load(std::memory_order_acquire);
                                }};
    const auto started = native::StartOrdinaryObservation(config);
    observing.store(started);
    return started && refresh();
}

void ObservationStatus(char *output, std::size_t size)
{
    const auto sonarTimes = native::SonarObserverMicroseconds();
    const auto raster = native::MonitorRasterization();
    std::snprintf(
        output, size,
        "observer=%d entity_table=%d session=%llu owners=%zu model=%llu queued=%llu replay=%llu rejected=%llu "
        "material=%llu draw=%llu bind_rejected=%llu bound=%llu sonar_entry=%llu sonar_studio=%llu "
        "sonar_owner_rejected=%llu sonar_model=%llu sonar_replay=%llu sonar_material=%llu sonar_draw=%llu "
        "sonar_fast_owned=%llu sonar_fast_rows=%llu sonar_fast_color=%llu sonar_pack_us=%llu sonar_bind_us=%llu "
        "monitor_entry=%llu monitor_studio=%llu monitor_header_rejected=%llu "
        "monitor_fast_setup=%llu monitor_fast_rows=%llu "
        "monitor_draw_site=0x%x monitor_feed=%llu monitor_no_feed=%llu "
        "monitor_queries=%llu monitor_samples=%llu monitor_rt=%ux%u:%u monitor_inputs=%u "
        "monitor_mask=%u monitor_copy=%u monitor_magenta=%u monitor_bounds=%u,%u,%u,%u titan_fg_noise_draws=%llu",
        observing.load(), entityTable.load() != 0, static_cast<unsigned long long>(host::CurrentSession()),
        owners.size(), static_cast<unsigned long long>(counts[0].load()),
        static_cast<unsigned long long>(counts[1].load()), static_cast<unsigned long long>(counts[2].load()),
        static_cast<unsigned long long>(counts[3].load()), static_cast<unsigned long long>(counts[4].load()),
        static_cast<unsigned long long>(counts[5].load()), static_cast<unsigned long long>(counts[6].load()),
        static_cast<unsigned long long>(counts[7].load()), static_cast<unsigned long long>(sonarCounts[8].load()),
        static_cast<unsigned long long>(sonarCounts[9].load()), static_cast<unsigned long long>(sonarCounts[10].load()),
        static_cast<unsigned long long>(sonarCounts[0].load()), static_cast<unsigned long long>(sonarCounts[2].load()),
        static_cast<unsigned long long>(sonarCounts[4].load()), static_cast<unsigned long long>(sonarCounts[5].load()),
        static_cast<unsigned long long>(sonarCounts[11].load()),
        static_cast<unsigned long long>(sonarCounts[12].load()),
        static_cast<unsigned long long>(sonarCounts[13].load()), static_cast<unsigned long long>(sonarTimes[0]),
        static_cast<unsigned long long>(sonarTimes[1]), static_cast<unsigned long long>(monitorCounts[8].load()),
        static_cast<unsigned long long>(monitorCounts[9].load()),
        static_cast<unsigned long long>(monitorCounts[10].load()),
        static_cast<unsigned long long>(
            monitorCounts[static_cast<std::size_t>(native::Event::FastDrawSelected)].load()),
        static_cast<unsigned long long>(monitorCounts[static_cast<std::size_t>(native::Event::FastRowsPacked)].load()),
        native::MonitorLastDrawSite(),
        static_cast<unsigned long long>(monitorCounts[static_cast<std::size_t>(native::Event::CameraFeedReady)].load()),
        static_cast<unsigned long long>(
            monitorCounts[static_cast<std::size_t>(native::Event::CameraFeedMissing)].load()),
        static_cast<unsigned long long>(raster.queries), static_cast<unsigned long long>(raster.samples),
        raster.targetWidth, raster.targetHeight, raster.targetFormat, raster.textureInputs, raster.colorWriteMask,
        raster.colorReadback, raster.magentaPixels, static_cast<unsigned>(raster.magentaBounds & 65535),
        static_cast<unsigned>((raster.magentaBounds >> 16) & 65535),
        static_cast<unsigned>((raster.magentaBounds >> 32) & 65535), static_cast<unsigned>(raster.magentaBounds >> 48),
        static_cast<unsigned long long>(native::TitanForegroundNoiseDraws()));
}
#endif

bool Reject(const std::string &message)
{
    resource::materials::Say(true, message);
    return false;
}

// The SHA-256 of the running executable, all 0 when it could not be read.
std::array<unsigned char, 32> foundImage{};

std::string HexOf(const std::array<unsigned char, 32> &bytes)
{
    std::string text;
    for (const unsigned char byte : bytes)
    {
        char pair[3];
        std::snprintf(pair, sizeof(pair), "%02x", byte);
        text += pair;
    }
    return text;
}

bool IsAuditedImage()
{
    std::array<wchar_t, 32768> path{};
    const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (length == 0 || length >= path.size())
        return false;
    const HANDLE file = CreateFileW(path.data(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    auto closeFile = std::unique_ptr<void, decltype(&CloseHandle)>(file, CloseHandle);
    BCRYPT_HASH_HANDLE hash{};
    if (!BCRYPT_SUCCESS(BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE, &hash, nullptr, 0, nullptr, 0, 0)))
        return false;
    auto closeHash = std::unique_ptr<void, decltype(&BCryptDestroyHash)>(hash, BCryptDestroyHash);
    std::vector<unsigned char> chunk(128 * 1024);
    DWORD bytes = 0;
    do
    {
        if (!ReadFile(file, chunk.data(), static_cast<DWORD>(chunk.size()), &bytes, nullptr) ||
            (bytes && !BCRYPT_SUCCESS(BCryptHashData(hash, chunk.data(), bytes, 0))))
            return false;
    } while (bytes);
    return BCRYPT_SUCCESS(BCryptFinishHash(hash, foundImage.data(), static_cast<ULONG>(foundImage.size()), 0)) &&
           foundImage == AuditedImage;
}

bool ClientThread()
{
    return clientThread == std::this_thread::get_id();
}

ScriptValues *ActiveValues(std::uint64_t &session)
{
    if (!ClientThread())
        return nullptr;
    session = activeSession.load();
    return session && scriptValues ? &*scriptValues : nullptr;
}

bool ResolveMaterial(std::string_view route, std::uint64_t &material)
{
    if (!ClientThread())
        return false;
    const auto item = routes.find(route);
    if (item == routes.end())
        return false;
    material = item->second;
    return true;
}

void Publish(std::uint64_t session)
{
    if (!ClientThread() || activeSession.load() != session || !scriptValues)
        return;
    try
    {
        publisher.Publish(*scriptValues, session);
    }
    catch (...)
    {
        publisher.Clear();
    }
}

void PublishOwners()
{
    try
    {
        publishedOwners.store(std::make_shared<const Owners>(owners));
#ifdef RESOURCE_ORDINARY_OBSERVER
        hasDrawOwners.store(!owners.empty(), std::memory_order_release);
        hasSonarOwners.store(std::any_of(owners.begin(), owners.end(),
                                         [](const auto &entry) { return entry.second.identity.model == native::SonarModel; }),
                             std::memory_order_release);
        hasMonitorOwners.store(
            std::any_of(owners.begin(), owners.end(),
                        [](const auto &entry) { return entry.second.identity.model == native::CameraMonitorModel; }),
            std::memory_order_release);
#endif
    }
    catch (...)
    {
        publishedOwners.store({});
#ifdef RESOURCE_ORDINARY_OBSERVER
        hasDrawOwners.store(false, std::memory_order_release);
        hasSonarOwners.store(false, std::memory_order_release);
        hasMonitorOwners.store(false, std::memory_order_release);
#endif
    }
}

void OnScriptWrite(std::uint64_t session, const MaterialKey &key, IClientEntity &entity)
{
    Publish(session);
    const auto *contract = contracts::ByMaterial(key.material);
    auto model = contract ? contract->model : 0;
    if (const auto alias =
            selectedModels.find({(std::uint64_t(key.entitySerial) << 32) | key.entityIndex, key.material});
        alias != selectedModels.end())
        model = alias->second;
    if (!model || !ClientThread())
        return;
    try
    {
        const auto snapshot = publisher.Acquire();
        const auto values = snapshot ? snapshot->Find(session, key) : std::nullopt;
        const auto *renderable = entity.GetClientRenderable();
        if (!renderable)
            return;
        const auto current = owners.find(renderable);
        if (!values || values->empty())
        {
            if (current == owners.end() || current->second.identity.model != model)
                return;
            owners.erase(current);
        }
        else
        {
            if (current != owners.end() && current->second.clientEntity == &entity &&
                current->second.identity.model == model && current->second.identity.entityIndex == key.entityIndex &&
                current->second.identity.entitySerial == key.entitySerial)
                return;
            if (lastOwnerGeneration == UINT32_MAX)
                return;
            const host::OwnerIdentity owner{
                session, ++lastOwnerGeneration, key.entityIndex, key.entitySerial, renderable, model};
            owners.insert_or_assign(renderable, PublishedOwner{owner, &entity});
        }
        PublishOwners();
    }
    catch (...)
    {
        publishedOwners.store({});
    }
}

bool ReadKnownMemory(const void *address, void *buffer, SIZE_T size) noexcept
{
    SIZE_T copied{};
    return address && ReadProcessMemory(GetCurrentProcess(), address, buffer, size, &copied) && copied == size;
}

// Render leases point into this process's live renderer and entity tables.
// Keep fault containment without ReadProcessMemory on every render pass.
bool ReadRenderMemory(const void *address, void *buffer, std::size_t size) noexcept
{
    if (!address)
        return false;
    __try
    {
        std::memcpy(buffer, address, size);
        return true;
    }
    __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH)
    {
        return false;
    }
}

const void *ResolveStockWeapon(std::uintptr_t image, IClientEntity &entity)
{
    // Shared by the verified LSTARHeatFraction and WeaponChargeFraction binds.
    constexpr std::uintptr_t ResolveWeaponRva = 0x73cc10;
    const auto resolve = reinterpret_cast<const void *(*)(C_BaseEntity *)>(image + ResolveWeaponRva);
    auto *const base = entity.GetBaseEntity();
    return base ? resolve(base) : nullptr;
}

std::optional<std::array<float, 3>> ReadAuthoredDefault(std::uint64_t material, Property property)
{
    if (material != native::DemoMaterial || property != Property::Opacity)
        return std::nullopt;
    // The L-STAR VMT omits $alpha. The port compiler seeds global alpha at 1.
    return std::array{1.0f, 0.0f, 0.0f};
}

std::optional<std::array<float, 3>> ReadEngineValue(const MaterialKey &key, Property property, IClientEntity &entity)
{
    if (key.material != native::DemoMaterial || property != Property::Opacity || !ClientThread())
        return std::nullopt;
    // Stock S3 LSTARHeatFraction resolves the base entity to a weapon before
    // reading its heat phase. The loader admits only the audited game image.
    constexpr std::uintptr_t ReadHeatPhaseRva = 0xa60c70;
    constexpr std::uintptr_t ClientGlobalsRva = 0x171f448;
    const auto image = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    const void *globals = nullptr;
    float clock = 0.0f;
    if (!ReadKnownMemory(reinterpret_cast<const void *>(image + ClientGlobalsRva), &globals, sizeof(globals)) ||
        !globals || !ReadKnownMemory(static_cast<const char *>(globals) + 0x28, &clock, sizeof(clock)) ||
        !std::isfinite(clock))
        return std::nullopt;

    const auto readPhase = reinterpret_cast<float (*)(const void *)>(image + ReadHeatPhaseRva);
    const void *weapon = ResolveStockWeapon(image, entity);
    if (!weapon)
        return std::nullopt;
    const float phase = readPhase(weapon);
    return std::array{phase, 0.0f, 0.0f};
}

std::optional<std::array<float, 3>> ReadCatalogEngine(std::string_view id, Property property, IClientEntity &entity)
{
    if (property != Property::Opacity || !ClientThread())
        return std::nullopt;
    const auto image = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    if (catalog::HasProxy(id, "lstarheatfraction"))
        return ReadEngineValue({native::DemoMaterial}, property, entity);
    if (catalog::HasProxy(id, "weaponchargefraction"))
    {
        constexpr std::uintptr_t WeaponVtableRva = 0x14baf68;
        constexpr std::uintptr_t ReadClampedChargeRva = 0xa50aa0;
        const auto *weapon = static_cast<const char *>(ResolveStockWeapon(image, entity));
        if (!weapon)
            return std::array{0.0f, 0.0f, 0.0f};
        std::uintptr_t vtable = 0;
        float primary = 0.0f;
        float secondary = 0.0f;
        std::uint8_t secondaryActive = 0;
        if (!ReadKnownMemory(weapon, &vtable, sizeof(vtable)) || vtable != image + WeaponVtableRva ||
            !ReadKnownMemory(weapon + 0x1d34, &primary, sizeof(primary)) ||
            !ReadKnownMemory(weapon + 0x1de8, &secondary, sizeof(secondary)) ||
            !ReadKnownMemory(weapon + 0x1df5, &secondaryActive, sizeof(secondaryActive)) || !std::isfinite(primary) ||
            !std::isfinite(secondary) || (primary == 0.0f && !(secondary > 0.0f && secondaryActive)))
            return std::nullopt;
        const auto clamped = reinterpret_cast<float (*)(const void *)>(image + ReadClampedChargeRva);
        const float fraction = clamped(weapon);
        return std::array{(1.0f - std::cos(std::numbers::pi_v<float> * fraction)) * 0.5f, 0.0f, 0.0f};
    }
    if (!catalog::HasProxy(id, "holosight"))
        return std::nullopt;

    // The native HoloSight bind uses the local view player, regardless of
    // which entity owns the reticle. Match the full handle and serial.
    constexpr std::uintptr_t LocalViewHandleRva = 0x172e9cc;
    constexpr std::uintptr_t ReadZoomRva = 0x865d90;
    constexpr std::uintptr_t PlayerVtableRva = 0x13e18b8;
    const auto table = entityTable.load();
    std::uint32_t handle = UINT32_MAX;
    struct Slot
    {
        const void *object;
        std::uint32_t serial;
    } slot{};
    if (!table ||
        !ReadKnownMemory(reinterpret_cast<const void *>(image + LocalViewHandleRva), &handle, sizeof(handle)) ||
        handle == UINT32_MAX ||
        !ReadKnownMemory(reinterpret_cast<const void *>(table + (handle & 0xffffu) * EntitySlotBytes), &slot,
                         sizeof(slot)) ||
        !slot.object || slot.serial != (handle >> 16))
        return std::nullopt;
    std::uintptr_t vtable = 0;
    if (!ReadKnownMemory(slot.object, &vtable, sizeof(vtable)) || vtable != image + PlayerVtableRva)
        return std::nullopt;
    const auto zoom = reinterpret_cast<float (*)(const void *)>(image + ReadZoomRva);
    return std::array{zoom(slot.object), 0.0f, 0.0f};
}

// A renderable can change its model while its values stay. Values go only to a draw of the model they were set for:
// the engine's own asset table says which header that model has. A model that is not in the table under this GUID, or
// whose header belongs to another copy of it, is known by the checksum and name of its contract.
bool IsModelHeader(const void *address, std::uint64_t model) noexcept
{
    struct Header
    {
        std::uint32_t magic, version, checksum, nameOffset;
        char name[models::HeaderNameBytes];
    } header{};
    if (!ReadRenderMemory(address, &header, sizeof(header)) || header.magic != 0x54534449 || header.version != 54)
        return false;
#ifdef RESOURCE_ORDINARY_OBSERVER
    // An mdl_ asset starts with the pointer to its studio header.
    const void *loaded{};
    if (ReadRenderMemory(native::LoadedAsset(model), &loaded, sizeof(loaded)) && loaded == address)
        return true;
#endif
    const auto *contract = contracts::ByModel(model);
    return contract && contract->checksum && !contract->name.empty() && header.checksum == contract->checksum &&
           std::memcmp(header.name, contract->name.c_str(), contract->name.size() + 1) == 0;
}

bool IsCanonicalRoute(std::string_view route)
{
    if (route.size() > 240 || !route.starts_with("material/") || !route.ends_with(".rpak") ||
        route.find("//") != route.npos || route.find("..") != route.npos)
        return false;
    return std::all_of(route.begin(), route.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '/' || c == '-' || c == '.';
    });
}

void ClearSession()
{
    native::ClearCloakLooks();
    selectedModels.clear();
    activeSession.store(0);
    publisher.Clear();
    owners.clear();
    PublishOwners();
    routes.clear();
    scriptValues.reset();
}

void StartContractSession()
{
    if (lastSession == UINT64_MAX || !ResourceMaterial_BeginSession(lastSession + 1))
        return;
    std::size_t ready = 0, total = 0;
    for (const auto &contract : contracts::All())
    {
        if (contract.route.empty())
            continue;
        ++total;
        if (ResourceMaterial_AllowMaterial(lastSession, contract.route.c_str(), contract.material, contract.writeMask))
            ++ready;
        else
            models::Report(contract.route + " takes no script values: its route, material or properties do not fit");
    }
    readyMaterials = ready;
    allMaterials = total;
    Say(ready != total, std::to_string(ready) + " of " + std::to_string(total) + " materials take script values");
#ifdef RESOURCE_ORDINARY_OBSERVER
    // Install detours at client VM registration, before the first in-game test.
    // If the immediate context is unavailable, the existing script path retries.
    StartObservation();
#endif
}
} // namespace

namespace resource::materials::host
{
std::shared_ptr<const Snapshot> AcquireSnapshot()
{
    return publisher.Acquire();
}

std::uint64_t CurrentSession()
{
    return activeSession.load();
}

bool ResolveOrdinaryOwner(const void *renderable, const void *modelHeader, std::uint64_t expectedModel,
                          OwnerIdentity &result) noexcept
{
    const auto table = entityTable.load();
    const auto session = CurrentSession();
    if (!table || !session || !renderable)
        return false;
    const auto currentOwners = publishedOwners.load();
    if (!currentOwners)
        return false;
    const auto item = currentOwners->find(renderable);
    if (item == currentOwners->end() || item->second.identity.session != session ||
        item->second.identity.model != expectedModel || !IsModelHeader(modelHeader, expectedModel))
        return false;
    const auto &owner = item->second;
    struct LiveSlot
    {
        const void *clientEntity;
        std::uint32_t serial;
    } first{}, second{};
    const auto address = reinterpret_cast<const void *>(table + owner.identity.entityIndex * EntitySlotBytes);
    if (!ReadRenderMemory(address, &first, sizeof(first)) || !ReadRenderMemory(address, &second, sizeof(second)) ||
        first.clientEntity != owner.clientEntity || second.clientEntity != first.clientEntity ||
        first.serial != owner.identity.entitySerial || second.serial != first.serial || session != CurrentSession())
        return false;
    result = owner.identity;
    return true;
}
} // namespace resource::materials::host

extern "C" __declspec(dllexport) bool PluginInstance_OnLoad(const char *, const char *sdkModule)
{
    try
    {
        if (plugins)
            return Reject("The plugin is already loaded");
        plugin_output::start("ResourceMaterial");
        plugin_output::value("materials_ready", [] { return std::to_string(readyMaterials); });
        plugin_output::value("materials_total", [] { return std::to_string(allMaterials); });
        plugin_output::value("session", [] { return std::to_string(activeSession.load()); });
        plugin_output::value("entities_with_values", [] { return std::to_string(owners.size()); });
        if (!sdkModule || !IsAuditedImage())
            return Reject("This r5apex.exe is not the build the plugin was made for. Expected SHA-256 " +
                          HexOf(AuditedImage) + ", found " + HexOf(foundImage));
        const HMODULE module = GetModuleHandleA(sdkModule);
        if (!module)
            return Reject("SDK module is unavailable.\n");
        using GetFactorySystemFn = IFactorySystem *(*)();
        const auto address = GetProcAddress(module, "GetFactorySystem");
        static_assert(sizeof(GetFactorySystemFn) == sizeof(address));
        GetFactorySystemFn getFactory{};
        std::memcpy(&getFactory, &address, sizeof(address));
        auto *const factory = getFactory ? getFactory() : nullptr;
        const char *const version = factory ? factory->GetVersion() : nullptr;
        if (!version || std::strcmp(version, FACTORY_INTERFACE_VERSION) != 0)
            return Reject("SDK factory ABI mismatch.\n");
        auto *const system = static_cast<IPluginSystem *>(factory->GetFactory(INTERFACEVERSION_PLUGINSYSTEM));
        auto *const entityList =
            static_cast<IClientEntityList *>(factory->GetFactory(VCLIENTENTITYLIST_INTERFACE_VERSION));
        auto *const squirrel =
            static_cast<CSquirrelVMBridge *>(factory->GetFactory(SQUIRRELVM_BRIDGE_INTERFACE_VERSION));
        if (!system || !entityList || !squirrel)
            return Reject("Required client factory interface is unavailable.\n");

        // The SDK can unload a plugin while an existing Squirrel VM still
        // retains its native function addresses. Keep these addresses valid.
        HMODULE pinned{};
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                                reinterpret_cast<LPCWSTR>(&PluginInstance_OnLoad), &pinned))
            return Reject("Failed to pin native bindings.\n");
        sdk::Host hostCallbacks{ActiveValues, ResolveMaterial, OnScriptWrite, StartContractSession};
        hostCallbacks.selectModel = SelectModelAlias;
        hostCallbacks.setCloakLook = [](std::uint32_t entityHandle, bool on) {
            return ClientThread() && native::SetCloakLook(entityHandle, on);
        };
        hostCallbacks.enableLiveMaterials = [](bool on) { native::EnableLiveMaterials(on); };
        hostCallbacks.readDefault = ReadAuthoredDefault;
        hostCallbacks.readEngine = ReadEngineValue;
        hostCallbacks.readCatalogEngine = ReadCatalogEngine;
#ifdef RESOURCE_ORDINARY_OBSERVER
        hostCallbacks.startObservation = StartObservation;
        hostCallbacks.observationStatus = ObservationStatus;
        hostCallbacks.enableBinding = [] {
            return native::EnableOrdinaryBinding();
        };
        hostCallbacks.enableBindingFor = native::EnableOrdinaryBinding;
        hostCallbacks.projectWorldDecal = [](std::string_view route, const native::ProjectionVector &position,
                                             const native::ProjectionVector &normal, float scale, float fadeDelay,
                                             float fadeDuration) {
            if (!ClientThread() || !host::CurrentSession())
                return "client_session";
            return native::ProjectWorldDecal(route, position, normal, scale, fadeDelay, fadeDuration);
        };
#endif
        if (!sdk::Install(*system, *entityList, *squirrel, hostCallbacks))
            return Reject("Script registration failed.\n");
        const auto game = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
        const auto table = game + EntityTableRva;
        if (reinterpret_cast<std::uintptr_t>(entityList) == table + EntityListOffset)
            entityTable.store(table);
        plugins = system;
        native::StartLiveMaterials(); // before the packages of the mods load; without it the rest still works
        return true;
    }
    catch (...)
    {
        return Reject("Initialization failed.\n");
    }
}

extern "C" __declspec(dllexport) bool PluginInstance_OnUnload()
{
    if (!plugins)
        return false;
    sdk::Remove(*plugins);
    ClearSession();
    native::RemoveCloakLook();
    native::StopLiveMaterials();
    entityTable.store(0);
    plugins = nullptr;
    clientThread = {};
    plugin_output::stop();
    return true;
}

extern "C" __declspec(dllexport) bool ResourceMaterial_BeginSession(std::uint64_t session)
{
    if (!plugins || session <= lastSession || (clientThread != std::thread::id{} && !ClientThread()))
        return false;
    clientThread = std::this_thread::get_id();
    ClearSession();
    scriptValues.emplace();
    if (!scriptValues->BeginSession(session))
        return false;
    lastSession = session;
    activeSession.store(session);
    Publish(session);
    return true;
}

extern "C" __declspec(dllexport) bool ResourceMaterial_AllowMaterial(std::uint64_t session, const char *route,
                                                                     std::uint64_t material, std::uint32_t properties)
{
    if (!ClientThread() || !session || session != activeSession.load() || !scriptValues || !route)
        return false;
    const std::string_view name(route, strnlen(route, 241));
    if (!IsCanonicalRoute(name))
        return false;
    try
    {
        const auto [entry, inserted] = routes.try_emplace(std::string(name), material);
        if (entry->second != material)
            return false;
        if (!scriptValues->AllowMaterial(session, material, properties))
        {
            if (inserted)
                routes.erase(entry);
            return false;
        }
        return true;
    }
    catch (...)
    {
        ClearSession();
        return false;
    }
}

extern "C" __declspec(dllexport) bool ResourceMaterial_ForgetEntity(std::uint64_t session, std::uint32_t index,
                                                                    std::uint32_t serial)
{
    if (!ClientThread() || !session || session != activeSession.load() || !scriptValues ||
        !scriptValues->ForgetEntity(session, index, serial))
        return false;
    Publish(session);
    // A forgotten entity's model selections would otherwise hold alias slots for the rest of the session.
    const auto entity = (std::uint64_t(serial) << 32) | index;
    std::erase_if(selectedModels, [entity](const auto &entry) { return entry.first.first == entity; });
    std::erase_if(owners, [index, serial](const auto &entry) {
        return entry.second.identity.entityIndex == index && entry.second.identity.entitySerial == serial;
    });
    PublishOwners();
    return true;
}

extern "C" __declspec(dllexport) bool ResourceMaterial_EndSession(std::uint64_t session)
{
    if (!ClientThread() || !session || session != activeSession.load())
        return false;
    ClearSession();
    return true;
}
