// ReSource S3 startup plugin. No injection, disk patching, renderer or movement changes.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <cstdint>
#include <cstring>
#include <array>
#include <vector>
#include <string>
#include <stdexcept>
#include <algorithm>
#include <cstdio>
#include "../../foundation/plugin_output.hpp"
#include "../../foundation/game_code.hpp"
#include "../network_slots/network_slots.hpp"
#include "../r5reloaded/fixes.hpp"
#include "fix_owner.hpp"
#include "tracker_storage.hpp"
#include "tracker_migration.hpp"
#include "material_allocator.hpp"
#include "material_index_mapping.hpp"
#include "atlas_metadata.hpp"
#include "partial_map_cleanup.hpp"
#include "weapon_mod_names.hpp"
#include "server_sound_registry.hpp"
#include "sound_bank_slots.hpp"
#include "bounds_job_hold.hpp"
#include "bullet_map_limit.hpp"
#include "think_result_store.hpp"
#include "dependents_index.hpp"
#include "weapon_types.hpp"
#include "key_callbacks.hpp"
#include "particle_effect_names.hpp"
#include "hud_elements.hpp"
namespace
{
#include "profile.inl"
using namespace resource::assettracker;
Storage storage;
MaterialAllocatorExtension materialAllocator;
MaterialIndexMapping materialMapping;
AtlasMetadataLifetime atlasMetadata;
PartialMapCubemapCleanup partialMapCleanup;
WeaponModNameStorage weaponModNames;
ServerSoundRegistry serverSounds;
SoundBankSlots soundBanks;
BulletMapLimit bulletLimit;
ThinkResultStore thinkResult;
BoundsJobHold boundsJobs;
DependentsIndex dependentsIndex;
WeaponTypes weaponTypes;
KeyCallbacks keyCallbacks;
ParticleEffectNames particleEffectNames;
HudElements hudElements;
std::uintptr_t host = 0, sdkHost = 0;
std::vector<Site> sdkSites;
bool prepared = false;
std::size_t patchedPlaces = 0;
std::string status = "Not prepared";
void require(bool ok, const char *why)
{
    if (!ok)
        throw std::runtime_error(why);
}
std::vector<unsigned char> unhex(const char *s)
{
    auto digit = [](char c) -> int {
        if (c >= '0' && c <= '9')
            return c - '0';
        if (c >= 'a' && c <= 'f')
            return c - 'a' + 10;
        if (c >= 'A' && c <= 'F')
            return c - 'A' + 10;
        return -1;
    };
    std::vector<unsigned char> out;
    out.reserve(std::strlen(s) / 2);
    for (size_t i = 0; s[i]; i += 2)
    {
        // An odd-length string would read past the terminator on the next step.
        int high = digit(s[i]), low = s[i + 1] ? digit(s[i + 1]) : -1;
        require(high >= 0 && low >= 0, "Invalid reviewed patch hex");
        out.push_back(static_cast<unsigned char>(high * 16 + low));
    }
    return out;
}
// Full path of a module, or empty when it cannot be resolved.
std::wstring modulePath(HMODULE module)
{
    std::wstring path(MAX_PATH, L'\0');
    for (;;)
    {
        DWORD n = GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size()));
        if (!n)
            return {};
        if (n < path.size())
            return path.substr(0, n);
        if (path.size() >= 32768)
            return {};
        path.resize(path.size() * 2);
    }
}
// File next to the host executable under platform\, or empty when the host path is unknown.
std::wstring platformFile(HMODULE module, const wchar_t *name)
{
    std::wstring full = modulePath(module);
    auto slash = full.find_last_of(L"\\/");
    if (slash == std::wstring::npos)
        return {};
    full.resize(slash + 1);
    return full + L"platform\\" + name;
}
void logStatus(const std::string &value, plugin_output::Level level = plugin_output::Level::log)
{
    status = value;
    std::string line = "ReSource Asset Tracker: " + status + "\n";
    plugin_output::say(level, value);
    std::wstring full = platformFile(GetModuleHandleW(nullptr), L"resource_asset_tracker.log");
    if (full.empty())
        return;
    HANDLE file = CreateFileW(full.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                              OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE)
    {
        DWORD written;
        WriteFile(file, line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
        CloseHandle(file);
    }
}
bool isUninitialized()
{
    auto &pool = *reinterpret_cast<const NativeFixedArray *>(host + kMetadata);
    auto &hash = *reinterpret_cast<const NativeHash *>(host + kHashState);
    return !pool.buffer && !pool.capacity && !pool.used && !hash.items && !hash.capacity && !hash.count;
}
constexpr std::uintptr_t kFifo = 0x27ed7be0, kJobs = 0x27ed7bde, kPendingUnload = 0x27ed7bc0,
                         kLoadedCount = 0x27ed7c6c, kRequestedCount = 0x27ed7c6e,
                         kMainHelperOwned = 0x27208b0c;
struct PakGuard
{
    bool held = false;
    void *fifo() const { return reinterpret_cast<void *>(host + kFifo); }
    bool owns() const { return reinterpret_cast<bool (*)(void *)>(host + 0x45c070)(fifo()); }
    void acquire()
    {
        auto take = reinterpret_cast<bool (*)(void *)>(host + 0x45c0a0);
        using Help = bool (*)(void *, void *, std::int64_t, std::int64_t);
        using SleepHelp = std::int64_t (*)(void *, void *, std::int64_t, std::int64_t, volatile std::int64_t *, char);
        void *callback = reinterpret_cast<void *>(host + 0x45c070);
        if (!take(fifo()) && !reinterpret_cast<Help>(host + 0x45bac0)(callback, fifo(), -1, 0))
            reinterpret_cast<SleepHelp>(host + 0x45a1d0)(callback, fifo(), -1, 0, nullptr, 1);
        held = owns();
        require(held, "Native FIFO helper returned without current-thread ownership");
    }
    void release()
    {
        if (!held)
            return;
        auto give = reinterpret_cast<void (*)(void *)>(host + 0x45c1e0);
        // Match SDK cmodel_bsp.cpp: helpers may leave one extra main-thread depth.
        auto *extra = reinterpret_cast<bool *>(host + kMainHelperOwned);
        if (*extra)
        {
            *extra = false;
            give(fifo());
        }
        give(fifo());
        held = false;
    }
    ~PakGuard() { release(); }
};
bool jobsQuiescent()
{
    return *reinterpret_cast<volatile std::int16_t *>(host + kJobs) == 0 &&
           !*reinterpret_cast<volatile std::uint64_t *>(host + kPendingUnload) &&
           *reinterpret_cast<volatile std::int16_t *>(host + kLoadedCount) ==
               *reinterpret_cast<volatile std::int16_t *>(host + kRequestedCount);
}
void logPool(const char *label)
{
    auto &p = *reinterpret_cast<const NativeFixedArray *>(host + kMetadata);
    auto &h = *reinterpret_cast<const NativeHash *>(host + kHashState);
    char text[512];
    std::snprintf(
        text, sizeof(text),
        "%s: capacity=%u head=%u tail=%u used=%u hashCount=%u jobs=%d pendingUnload=%llu "
        "loadedPaks=%d requestedPaks=%d",
        label, p.capacity, p.head, p.highWater, p.used, h.count,
        int(*reinterpret_cast<volatile std::int16_t *>(host + kJobs)),
        static_cast<unsigned long long>(*reinterpret_cast<volatile std::uint64_t *>(host + kPendingUnload)),
        int(*reinterpret_cast<volatile std::int16_t *>(host + kLoadedCount)),
        int(*reinterpret_cast<volatile std::int16_t *>(host + kRequestedCount)));
    logStatus(text);
}
void drainAndLock(PakGuard &lock)
{
    const auto start = GetTickCount64();
    for (;;)
    {
        if (jobsQuiescent())
        {
            lock.acquire();
            if (jobsQuiescent())
                return;
            lock.release();
        }
        if (GetTickCount64() - start > 5000)
        {
            logPool("Startup migration could not reach quiescent FIFO state");
            throw std::runtime_error("Tracker migration timed out before any native code or metadata write");
        }
        // Never help asset jobs while retaining migration's FIFO ownership.
        reinterpret_cast<void *(*)(bool)>(host + 0x3420b0)(false);
        SwitchToThread();
    }
}
std::int32_t checked32(std::int64_t value)
{
    require(value >= INT32_MIN && value <= INT32_MAX,
            "Relocated tracker address does not fit native signed32 operand");
    return static_cast<std::int32_t>(value);
}
struct Write
{
    std::uintptr_t address;
    std::vector<unsigned char> before, after;
};
std::vector<Write> makeReplacement()
{
    std::vector<Write> result;
    auto global = static_cast<std::int64_t>(host + kGlobals),
         trackers = static_cast<std::int64_t>(reinterpret_cast<std::uintptr_t>(storage.trackers));
    auto append = [&](std::uintptr_t base, const auto &sites) {
        for (auto &site : sites)
        {
            auto bytes = unhex(site.before);
            auto before = bytes;
            require(site.size == 4 && site.offset + 4 <= bytes.size(), "Invalid reviewed patch operand");
            std::int32_t value = 0;
            switch (site.kind)
            {
            case Kind::TrackerOffset:
                value = checked32(trackers - global + site.value);
                break;
            case Kind::TrackerModuleOffset:
                value = checked32(trackers - static_cast<std::int64_t>(host) + site.value);
                break;
            case Kind::TrackerFolded:
                value = storage.foldedTrackerBias;
                break;
            case Kind::TrackerRip:
                value = checked32(trackers - static_cast<std::int64_t>(base + site.rva + bytes.size()));
                break;
            case Kind::HashItemsRip:
                value = checked32(static_cast<std::int64_t>(reinterpret_cast<std::uintptr_t>(storage.hashItems)) -
                                  static_cast<std::int64_t>(base + site.rva + bytes.size()));
                break;
            case Kind::MaterialRip:
                value =
                    checked32(static_cast<std::int64_t>(reinterpret_cast<std::uintptr_t>(storage.materialPointers)) -
                              static_cast<std::int64_t>(base + site.rva + bytes.size()));
                break;
            case Kind::MaterialModuleOffset:
                value =
                    checked32(static_cast<std::int64_t>(reinterpret_cast<std::uintptr_t>(storage.materialPointers)) -
                              static_cast<std::int64_t>(host));
                break;
            case Kind::FeedbackModuleOffset:
                value = checked32(static_cast<std::int64_t>(reinterpret_cast<std::uintptr_t>(storage.feedbackEntries)) -
                                  static_cast<std::int64_t>(host));
                break;
            case Kind::Capacity:
                require(site.value == stockCapacity || site.value == stockCapacity - 1, "Unknown capacity operand");
                value =
                    static_cast<std::int32_t>(site.value == stockCapacity ? expandedCapacity : expandedCapacity - 1);
                break;
            }
            std::memcpy(bytes.data() + site.offset, &value, sizeof(value));
            result.push_back({base + site.rva, std::move(before), std::move(bytes)});
        }
    };
    append(host, kSites);
    append(host, kMaterialSites);
    append(host, kFeedbackSites);
    append(sdkHost, sdkSites);
    return result;
}
// The SDK reads the trackers too, at other places in each of its builds. So its code is searched: each place that names a
// field of a stock tracker has to be one of the known kinds, with the capacity check that belongs to it.
void findSdkSites()
{
    sdkSites.clear();
    const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(sdkHost);
    const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS64 *>(sdkHost + dos->e_lfanew);
    const auto *section = IMAGE_FIRST_SECTION(nt);
    std::size_t unknown = 0;
    for (const auto *end = section + nt->FileHeader.NumberOfSections; section != end; ++section)
    {
        if (!(section->Characteristics & IMAGE_SCN_MEM_EXECUTE))
            continue;
        const auto *code = reinterpret_cast<const unsigned char *>(sdkHost + section->VirtualAddress);
        const std::size_t size = section->Misc.VirtualSize;
        const auto known = [&](std::size_t at) {
            for (const auto &pattern : kSdkPatterns)
            {
                const std::string_view text = pattern.code;
                const auto length = text.size() / 2;
                if (at < pattern.operand || at - pattern.operand + length > size)
                    continue;
                const auto *start = code + at - pattern.operand;
                bool same = true;
                for (std::size_t i = 0; same && i < length; ++i)
                    same = text[i * 2] == '?' || unhex(std::string(text.substr(i * 2, 2)).c_str())[0] == start[i];
                if (!same)
                    continue;
                for (const auto &site : pattern.sites)
                    if (site.before)
                    {
                        sdkSites.push_back(site);
                        sdkSites.back().rva += static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(start) - sdkHost);
                    }
                return true;
            }
            return false;
        };
        for (std::size_t at = 0; at + 4 <= size; ++at)
        {
            std::uint32_t value;
            std::memcpy(&value, code + at, sizeof(value));
            if (value - kStockTrackers >= trackerStride || known(at))
                continue;
            ++unknown;
            plugin_output::warn("The SDK reads the trackers at 0x%zx in a way this plugin does not know",
                                section->VirtualAddress + at);
        }
    }
    plugin_output::log("SDK: %zu places found to change, %zu unknown", sdkSites.size(), unknown);
    require(!unknown, "The SDK has unknown code for the trackers; no changes made and the game keeps its own limits");
}
// The loader takes gamesdk.dll or, with -noserverdll, bin\x64_retail\client.dll; the SDK tells its plugins which.
bool install(const char *sdk)
{
    if (prepared)
        return true;
    auto module = GetModuleHandleW(nullptr);
    require(module != nullptr, "The program of the game was not found");
    host = reinterpret_cast<std::uintptr_t>(module);
    const auto sdkModule = sdk ? GetModuleHandleA(sdk) : nullptr;
    require(sdkModule != nullptr, "The SDK module that loads this plugin was not found");
    sdkHost = reinterpret_cast<std::uintptr_t>(sdkModule);
    // Every place is compared, so that each one that differs is named.
    bool known = true;
    const auto check = [&known](const char *area, std::uintptr_t base, const auto &sites) {
        for (const auto &site : sites)
        {
            char name[64];
            std::snprintf(name, sizeof(name), "%s_%x", area, site.rva);
            known = plugin_output::matches(name, reinterpret_cast<const void *>(base + site.rva), unhex(site.before)) && known;
        }
    };
    check("tracker", host, kSites);
    check("material_registry", host, kMaterialSites);
    check("texture_feedback", host, kFeedbackSites);
    require(known, "The code of the game is not the expected one; no changes made");
    findSdkSites();
    const bool uninitialized = isUninitialized();
    PakGuard lock;
    if (!uninitialized)
    {
        logPool("Stock tracking detected before source mod initialization");
        drainAndLock(lock);
    }
    require(storage.AllocateNear(host + kGlobals), "Could not allocate nearby expanded tracker storage");
    auto replacement = makeReplacement();
    // Material allocation has an independent 32000-record pool. Keep live
    // records stable and reserve the last two 16-bit indices for native sentinels.
    weaponModNames.Prepare(host);
    // A dedicated server registers no materials and no menu images: their pools are never made there.
    const bool drawn = game_code::draws();
    if (drawn)
    {
        materialAllocator.Prepare(host);
        for (auto &patch : materialMapping.Prepare(host, materialAllocator))
            replacement.push_back({patch.address, std::move(patch.before), std::move(patch.after)});
        // Loaded-asset records (32 bytes, native data pointer at +0x10) span the
        // global block up to the stock tracker backing; trackers must not hold
        // atlas pointers. Both are scanned before the UIMG pool moves.
        const auto *loadedAssets = reinterpret_cast<const unsigned char *>(host + kGlobals + 0x1000);
        const auto *trackerBacking = reinterpret_cast<const unsigned char *>(host + kGlobals + 0x801000);
        std::vector<AtlasMetadataLifetime::Region> foreign;
        auto &trackerPool = *reinterpret_cast<const NativeFixedArray *>(host + kMetadata);
        if (trackerPool.buffer)
            foreign.push_back({static_cast<const unsigned char *>(trackerPool.buffer),
                               std::size_t(trackerPool.capacity) * trackerPool.stride});
        for (auto &patch :
             atlasMetadata.Prepare(host, {loadedAssets, std::size_t(trackerBacking - loadedAssets)}, 32, 0x10, foreign))
            replacement.push_back({patch.address, std::move(patch.before), std::move(patch.after)});
    }
    if (auto release = partialMapCleanup.Prepare(host))
        replacement.push_back({release->address, std::move(release->before), std::move(release->after)});
    for (auto &patch : serverSounds.Prepare(host, [](const char *line) { logStatus(line); }))
        replacement.push_back({patch.address, std::move(patch.before), std::move(patch.after)});
    for (auto &patch : soundBanks.Prepare(host, [](const char *line) { logStatus(line); }))
        replacement.push_back({patch.address, std::move(patch.before), std::move(patch.after)});
    for (auto &patch : bulletLimit.Prepare(host))
        replacement.push_back({patch.address, std::move(patch.before), std::move(patch.after)});
    auto thinkStore = thinkResult.Prepare(host);
    replacement.push_back({thinkStore.address, std::move(thinkStore.before), std::move(thinkStore.after)});
    for (auto &patch : boundsJobs.Prepare(host))
        replacement.push_back({patch.address, std::move(patch.before), std::move(patch.after)});
    for (auto &patch : dependentsIndex.Prepare(host))
        replacement.push_back({patch.address, std::move(patch.before), std::move(patch.after)});
    for (auto &patch : weaponTypes.Prepare(host))
        replacement.push_back({patch.address, std::move(patch.before), std::move(patch.after)});
    for (auto &patch : keyCallbacks.Prepare(host))
        replacement.push_back({patch.address, std::move(patch.before), std::move(patch.after)});
    for (auto &patch : particleEffectNames.Prepare(host))
        replacement.push_back({patch.address, std::move(patch.before), std::move(patch.after)});
    for (auto &patch : hudElements.Prepare(host, [](const char *line) { logStatus(line); }))
        replacement.push_back({patch.address, std::move(patch.before), std::move(patch.after)});
    // The ID bitmap already supports 65536 entries, but the original pointer
    // table has only 32768. Its index 35160 aliases the TLS context cache.
    // Never migrate after overflow: adjacent state would already be corrupted.
    const auto *materialBitmap = reinterpret_cast<const std::uint64_t *>(host + kMaterialBitmap);
    for (std::size_t i = stockMaterialSlots / 64; i < materialSlots / 64; ++i)
        require(materialBitmap[i] == 0, "Material registry already exceeded original backing; restart required");
    std::memcpy(storage.materialPointers, reinterpret_cast<const void *>(host + kMaterialRegistry),
                stockMaterialSlots * sizeof(std::uintptr_t));
    Migration migration{};
    if (!uninitialized)
    {
        auto &p = *reinterpret_cast<const NativeFixedArray *>(host + kMetadata);
        auto &h = *reinterpret_cast<const NativeHash *>(host + kHashState);
        require(p.buffer == reinterpret_cast<void *>(host + kGlobals + 0x801000) &&
                    h.items == reinterpret_cast<void *>(host + kGlobals + 0xb18070) &&
                    h.buckets == reinterpret_cast<void *>(host + kGlobals + 0xb98070),
                "Stock tracker backing differs from reviewed layout");
        migration = PrepareMigration(p, h, storage);
    }
    HMODULE self = nullptr;
    require(GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                               reinterpret_cast<LPCWSTR>(&install), &self) != 0,
            "Could not pin storage owner DLL");
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    struct Page
    {
        void *ptr;
        DWORD old;
    };
    std::vector<Page> pages;
    try
    {
        for (auto &write : replacement)
        {
            auto size = write.before.size();
            auto first = write.address & ~std::uintptr_t(info.dwPageSize - 1);
            auto last = (write.address + size - 1) & ~std::uintptr_t(info.dwPageSize - 1);
            for (auto page = first; page <= last; page += info.dwPageSize)
            {
                if (std::any_of(pages.begin(), pages.end(),
                                [&](auto &p) { return p.ptr == reinterpret_cast<void *>(page); }))
                    continue;
                DWORD old = 0;
                require(VirtualProtect(reinterpret_cast<void *>(page), info.dwPageSize, PAGE_EXECUTE_READWRITE, &old) !=
                            0,
                        "Could not prepare every patch page");
                pages.push_back({reinterpret_cast<void *>(page), old});
            }
        }
        if (uninitialized)
            require(isUninitialized(), "Native pak initialization began during patch preparation");
        else
            require(lock.owns() && jobsQuiescent(), "Pak jobs changed before migration commit");
        weaponModNames.Verify();
        for (auto &write : replacement)
            require(!std::memcmp(reinterpret_cast<void *>(write.address), write.before.data(), write.before.size()),
                    "Before-byte changed while preparing transaction; no changes made");
    }
    catch (...)
    {
        for (auto &page : pages)
        {
            DWORD unused;
            VirtualProtect(page.ptr, info.dwPageSize, page.old, &unused);
        }
        throw;
    }
    // Every fallible check/allocation/preparation completed. Existing pak jobs
    // are drained and the FIFO is held when migrating initialized state.
    for (auto &write : replacement)
        std::memcpy(reinterpret_cast<void *>(write.address), write.after.data(), write.after.size());
    patchedPlaces = replacement.size();
    if (!uninitialized)
    {
        *reinterpret_cast<NativeFixedArray *>(host + kMetadata) = migration.pool;
        *reinterpret_cast<NativeHash *>(host + kHashState) = migration.hash;
    }
    weaponModNames.Publish();
    if (drawn)
    {
        materialAllocator.Publish();
        materialMapping.Publish();
        atlasMetadata.Publish();
    }
    partialMapCleanup.Publish();
    serverSounds.Publish();
    soundBanks.Publish();
    bulletLimit.Publish();
    thinkResult.Publish();
    boundsJobs.Publish();
    dependentsIndex.Publish();
    weaponTypes.Publish();
    keyCallbacks.Publish();
    particleEffectNames.Publish();
    hudElements.Publish();
    prepared = true;
    bool restored = true;
    for (auto &page : pages)
    {
        DWORD unused;
        if (!VirtualProtect(page.ptr, info.dwPageSize, page.old, &unused))
            restored = false;
    }
    FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
    char text[512];
    std::snprintf(
        text, sizeof(text),
        "%s%u native + %u current-SDK sites: capacity %u -> %u; trackers=%p hashItems=%p preservedLive=%u "
        "migratedFree=%u stockLoadedGuidSlots/hashBuckets unchanged at %u%s",
        uninitialized ? "Prepared pre-init " : "Migrated under native FIFO ",
        unsigned(std::size(kSites) + std::size(kMaterialSites) + std::size(kFeedbackSites)), unsigned(sdkSites.size()), stockCapacity,
        expandedCapacity, storage.trackers, storage.hashItems, migration.oldUsed, migration.freeCount,
        expandedCapacity,
        restored ? "" : "; page protection restoration failed, restart required");
    logStatus(text);
    if (!uninitialized)
        logPool("Expanded tracking active before FIFO release");
    char modText[256];
    std::snprintf(
        modText, sizeof(modText),
        "Native CLIENT + SERVER weapon mod-name pools migrated: each arena %u -> %u bytes, slots %u -> %u; "
        "preserved combined=%u names/%u bytes; native signed 16-bit IDs unchanged",
        WeaponModNamePool::stockBytes, WeaponModNamePool::expandedBytes, WeaponModNamePool::stockSlots,
        WeaponModNamePool::expandedSlots, weaponModNames.Used(), weaponModNames.UsedBytes());
    logStatus(modText);
    std::snprintf(text, sizeof(text),
                  "Material pointer registry expanded %u -> %u; native 16-bit IDs preserved; writer and reader "
                  "relocated; TLS context cache no longer overlaps",
                  stockMaterialSlots, materialSlots);
    logStatus(text);
    if (drawn)
    {
        logStatus("UIMG replacement/unload owns image lookup metadata; released pak payload is never read for removal");
        std::snprintf(
            text, sizeof(text),
            "UIMG atlas pool relocated %u -> %u slots (native 1-byte atlas index) at %p; %u operands, live=%u, "
            "owner records moved=%u; exhaustion reports instead of writing past the pool",
            AtlasMetadataLifetime::nativeCapacity, atlasMetadata.Capacity(), atlasMetadata.Storage(),
            atlasMetadata.OperandCount(), atlasMetadata.LiveAtPrepare(), atlasMetadata.OwnersMoved());
        logStatus(text);
    }
    else
        logStatus("Material and menu image pools: not needed, a dedicated server makes none");
    logStatus(
        "Partial map cleanup skips only an uncreated cubemap texture release; remaining native teardown is preserved");
    std::snprintf(text, sizeof(text),
                  "Server sound registry moved out of its fixed block of %u records; it grows with the loaded sound "
                  "banks, now %u",
                  unsigned(ServerSoundRegistry::stockRecords), unsigned(serverSounds.Capacity()));
    logStatus(text);
    std::snprintf(text, sizeof(text), "Sound bank lists of client and server expanded %u -> %u banks",
                  unsigned(SoundBankSlots::stockBanks), unsigned(SoundBankSlots::banks));
    logStatus(text);
    std::snprintf(text, sizeof(text), "Server bullets that hit nothing end at the map limit, %.0f to %.0f",
                  BulletMapLimit::Low(), BulletMapLimit::High());
    logStatus(text);
    logStatus("Client think results go to any address; a grenade whose fuse ends on the client no longer stops the game");
    logStatus("Client bounds jobs share the collision lock of the thread that waits for them; many moving entities no "
              "longer stop the game");
    std::snprintf(text, sizeof(text), "Weapon types of client and server expanded %u -> %u",
                  WeaponTypes::stockTypes - 1, WeaponTypes::types - 1);
    logStatus(text);
    std::snprintf(text, sizeof(text), "Particle effect names of a match expanded %u -> %u; network fields have %u bits",
                  ParticleEffectNames::stockNames, ParticleEffectNames::names, ParticleEffectNames::FieldBits());
    logStatus(text);
    std::snprintf(text, sizeof(text), "HUD elements of each script engine expanded %d -> %zu; memory follows what is used",
                  HudElements::stockElements, HudElements::elements);
    logStatus(text);
    if (drawn)
    {
        std::snprintf(
            text, sizeof(text),
            "Material object pool expanded %u -> %u; original live pointers preserved=%u; "
            "bounded native overflow pool active",
            MaterialAllocatorExtension::nativeCapacity, materialAllocator.Capacity(), materialAllocator.OriginalUsed());
        logStatus(text);
    }
    return true;
}
bool active()
{
    if (!prepared)
        return false;
    auto &pool = *reinterpret_cast<const NativeFixedArray *>(host + kMetadata);
    auto &hash = *reinterpret_cast<const NativeHash *>(host + kHashState);
    return pool.buffer == storage.trackers && pool.capacity == expandedCapacity && pool.stride == trackerStride &&
           hash.items == storage.hashItems && hash.capacity == expandedCapacity && hash.bucketMask == 0x3ffff &&
           (!game_code::draws() || (materialAllocator.Active() && atlasMetadata.Active())) && weaponModNames.Active() &&
           serverSounds.Active() && soundBanks.Active() && bulletLimit.Active() && thinkResult.Active() && boundsJobs.Active() && dependentsIndex.Active() &&
           weaponTypes.Active() && keyCallbacks.Active() && particleEffectNames.Active() &&
           hudElements.Active();
}
}
// Fixes that stand alone: each works where the asset limits do not fit, such as in the dedicated server, and the other way round.
// On R5 Reloaded the plugin with the engine fixes for that game has them, and they are left to it.
struct OwnFix
{
    const char *name, *mark; // text in every DLL that has the fix
    fixes::Result (*set)(const std::filesystem::path &executable);
    void (*remove)();
};
constexpr OwnFix ownFixes[] = {
    {"slots", network_slots::marker,
     [](const std::filesystem::path &executable) {
         const auto result = network_slots::start(executable);
         return fixes::Result{result.set ? fixes::Outcome::set : fixes::Outcome::notNeeded, result.detail};
     },
     [] { network_slots::stop(); }},
    {"running_map", "running_map_kept", [](const std::filesystem::path &executable) { return fixes::runningMap.set(fixes::Game(executable)); },
     [] { fixes::runningMap.remove(); }},
};
bool setOwnFixes()
{
    static bool isSet[std::size(ownFixes)]{};
    const auto fileOf = [](HMODULE module) {
        std::wstring path(32768, L'\0');
        path.resize(GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size())));
        return std::filesystem::path(path);
    };
    for (std::size_t i = 0; i < std::size(ownFixes); ++i)
    {
        const auto &fix = ownFixes[i];
        if (isSet[i])
            continue;
        try
        {
            HMODULE own{};
            if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                    reinterpret_cast<const wchar_t *>(&setOwnFixes), &own))
                throw std::runtime_error("Windows does not tell the folder of the plugins");
            if (fix_owner::leftToEngineFixes(fileOf(own).parent_path().parent_path() / "plugin-packages", fix.mark))
            {
                plugin_output::say(plugin_output::Level::log, std::string(fix.name) + ": left to r5reloaded");
                continue;
            }
            const auto result = fix.set(fileOf(nullptr));
            isSet[i] = result.outcome == fixes::Outcome::set;
            plugin_output::say(plugin_output::Level::log, std::string(fix.name) + (isSet[i] ? " set: " : " not needed: ") + result.detail);
            if (isSet[i] && !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                                                reinterpret_cast<const wchar_t *>(&setOwnFixes), &own))
            {
                fix.remove();
                isSet[i] = false;
                throw std::runtime_error("the plugin could not be kept loaded");
            }
        }
        catch (const std::exception &e)
        {
            plugin_output::say(plugin_output::Level::warn, std::string(fix.name) + " refused: " + e.what());
        }
    }
    return std::any_of(std::begin(isSet), std::end(isSet), [](bool set) { return set; });
}
extern "C" __declspec(dllexport) bool PluginInstance_OnLoad(const char *, const char *sdk)
{
    bool ownSet = false;
    try
    {
        plugin_output::start("ResourceAssetLimit");
        ownSet = setOwnFixes();
        plugin_output::value("active", [] { return std::string(active() ? "true" : "false"); });
        plugin_output::value("patched_places", [] { return std::to_string(patchedPlaces); });
        plugin_output::value("asset_capacity", [] { return std::to_string(prepared ? expandedCapacity : stockCapacity); });
        plugin_output::value("assets_used", [] {
            return prepared ? std::to_string(reinterpret_cast<const NativeFixedArray *>(host + kMetadata)->used)
                            : std::string("unknown");
        });
        plugin_output::value("bounds_jobs_active", [] { return std::string(boundsJobs.Active() ? "true" : "false"); });
        plugin_output::value("bounds_jobs_helped", [] { return std::to_string(BoundsJobHold::Helped()); });
        plugin_output::value("hud_elements_stock", [] { return std::to_string(HudElements::stockElements); });
        plugin_output::value("hud_elements_used", [] { return HudElements::Used(); });
        plugin_output::value("hud_elements_most", [] { return std::to_string(HudElements::Most()); });
        return install(sdk) || ownSet;
    }
    catch (const std::exception &e)
    {
        if (!prepared)
        {
            storage.DiscardUnpublished();
            weaponModNames.DiscardUnpublished();
            atlasMetadata.DiscardUnpublished();
            partialMapCleanup.DiscardUnpublished();
            serverSounds.DiscardUnpublished();
            soundBanks.DiscardUnpublished();
            bulletLimit.DiscardUnpublished();
            boundsJobs.DiscardUnpublished();
            weaponTypes.DiscardUnpublished();
            keyCallbacks.DiscardUnpublished();
            particleEffectNames.DiscardUnpublished();
            hudElements.DiscardUnpublished();
            materialMapping.DiscardUnpublished();
            materialAllocator.DiscardUnpublished();
        }
        logStatus(e.what(), plugin_output::Level::warn);
        return ownSet;
    }
}
extern "C" __declspec(dllexport) bool PluginInstance_OnUnload()
{
    logStatus("SDK plugin handle released; restart removes expansion, DLL/storage remain pinned until process exit");
    return true;
}
extern "C" __declspec(dllexport) const char *ReSourcePakTracker_GetStatus()
{
    return status.c_str();
}
extern "C" __declspec(dllexport) unsigned ReSourcePakTracker_GetCapacity()
{
    return active() ? expandedCapacity : 0;
}
extern "C" __declspec(dllexport) bool ReSourcePakTracker_IsPrepared()
{
    return prepared;
}
extern "C" __declspec(dllexport) bool ReSourcePakTracker_IsActive()
{
    return active();
}
extern "C" __declspec(dllexport) void *ReSourcePakTracker_GetStorage()
{
    return prepared ? storage.trackers : nullptr;
}
BOOL WINAPI DllMain(HINSTANCE, DWORD, LPVOID)
{
    return TRUE;
}
