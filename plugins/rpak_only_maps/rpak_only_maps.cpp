// RPAK-Only Maps: the game reads named files from WRAP assets of RPAKs, so a mod needs no VPK.
// A request is served when a WRAP asset whose GUID is the hash of the requested name exists, in a package an enabled
// mod names in resource_requirements.json (read from the file, so it is there before the engine loads anything) or
// in a package the engine has loaded. There is no list of paths or types. Such a file wins over VPK and loose copies.
// A file of a map that the Menu Light plugin changes is left to that plugin, which reads the original from here.
// Every route writes to platform/ResourceRpakOnlyMaps.log when it first serves a name and whenever it fails.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <algorithm>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include "foundation/engine_files.hpp"
#include "foundation/guid.hpp"
#include "foundation/plugin_mods.hpp"
#include "rpak_only_maps_core.hpp"

namespace
{
using namespace engine_files;

// ---- Packages the engine has loaded ----

struct Binding
{
    std::uint32_t type, version;
    std::uint64_t name, load, unload, replace, allocator;
    std::uint32_t diskSize, nativeSize, align, kind;
};
static_assert(sizeof(Binding) == 0x40);
struct PakSlot
{
    std::int32_t handle = -1, status = 0;
    bool operator==(const PakSlot &) const = default;
};
struct Loaded
{
    bool ready = false;
    std::uint64_t registry = 0, slots = 0, slotStride = 0, trackerOperand = 0;
    std::uint32_t guidMask = 0, slotMask = 0;
    std::vector<PakSlot> seen;
    std::vector<std::string> names;      // per slot: the file name of the package loaded there, lower case
    std::multiset<std::string> loadedNames;
    std::mutex mutex;
    static constexpr int loadedStatus = 9;

    static std::uint32_t slotOf(std::uint32_t type) { return ((type * 0x1020601u) >> 24) & 0x3f; }
    void resolve()
    {
        if (!at.contains("asset lookup") || !at.contains("asset tracker") || !at.contains("pak slots"))
            return log("FAIL loaded packages: this game's asset registry was not recognised, so files are served "
                       "only from the package files the mods name");
        const auto relative = [](std::uint64_t address, int operand, int end) {
            std::int32_t value;
            std::memcpy(&value, reinterpret_cast<const void *>(address + operand), sizeof(value));
            return address + end + value;
        };
        const auto value = [](std::uint64_t address, int operand) {
            std::uint32_t out;
            std::memcpy(&out, reinterpret_cast<const void *>(address + operand), sizeof(out));
            return out;
        };
        registry = relative(at["asset lookup"], 5, 9);
        guidMask = value(at["asset lookup"], 11);
        trackerOperand = at["asset tracker"] + 5;
        slotMask = value(at["pak slots"], 5);
        slotStride = value(at["pak slots"], 12);
        slots = relative(at["pak slots"], 19, 23);
        seen.resize(std::size_t(slotMask) + 1);
        names.resize(seen.size());
        ready = true;
    }
    std::optional<Binding> wrap() const
    {
        const auto b = peek<Binding>(registry + slotOf(mod_packages::wrapType) * 0x40ull);
        return b && b->type == mod_packages::wrapType ? b : std::nullopt;
    }
    struct Found
    {
        std::uint64_t header = 0;
        std::uint32_t pakSlot = 0, typeSlot = 0;
    };
    std::optional<Found> find(std::uint64_t guid) const
    {
        const auto table = registry + 0x1000;
        for (std::uint64_t i = 0; i <= guidMask; ++i)
        {
            const auto entry = table + ((guid + i) & guidMask) * 0x20;
            const auto key = peek<std::uint64_t>(entry);
            if (!key || !*key)
                return std::nullopt;
            if (*key != guid)
                continue;
            const auto index = peek<std::uint32_t>(entry + 8);
            const auto header = peek<std::uint64_t>(entry + 0x10);
            // Read live: a capacity plugin may have moved the tracker table by rewriting this operand.
            const auto operand = peek<std::int32_t>(trackerOperand);
            if (!index || !header || !operand)
                return std::nullopt;
            const auto record = reinterpret_cast<std::uint64_t>(GetModuleHandleW(nullptr)) + std::int64_t(*operand) -
                                0x10 + *index * 0x18ull;
            const auto pakSlot = peek<std::uint32_t>(record + 0xc);
            const auto typeSlot = peek<std::uint8_t>(record + 0x10);
            if (!pakSlot || !typeSlot)
                return std::nullopt;
            return Found{*header, *pakSlot & slotMask, *typeSlot};
        }
        return std::nullopt;
    }
    std::uint64_t slotAddress(std::uint32_t slot) const { return slots + slot * slotStride; }

    // The payload of a WRAP asset of a loaded package, copied: the engine can unload the package while the file is
    // open. Nothing when there is no such asset; `why` says so when there is one that cannot be used.
    // `sizeOnly` answers a size or exists question without copying anything.
    std::shared_ptr<const Bytes> payload(std::uint64_t guid, std::string &why, std::uint64_t &sizeOut,
                                         bool sizeOnly) const
    {
        if (!ready)
            return nullptr;
        const auto type = wrap();
        const auto found = find(guid);
        if (!type || !found || found->typeSlot != slotOf(mod_packages::wrapType))
            return nullptr;
        if (type->version != mod_packages::wrapVersion || type->nativeSize != mod_packages::wrapHeaderSize)
        {
            why = "the engine's WRAP layout is not version 1 with a 16-byte header";
            return nullptr;
        }
        const auto isLoaded = [&] { return peek<std::int32_t>(slotAddress(found->pakSlot) + 4) == loadedStatus; };
        const auto size = peek<std::uint32_t>(found->header);
        const auto data = peek<std::uint64_t>(found->header + 8);
        if (!isLoaded() || !size || !data)
        {
            why = "its package is not loaded";
            return nullptr;
        }
        // Commit is checked before allocating, so a damaged size cannot request memory the package does not hold.
        for (std::uint64_t from = *data, end = *data + *size; from < end;)
        {
            MEMORY_BASIC_INFORMATION region{};
            if (!VirtualQuery(reinterpret_cast<const void *>(from), &region, sizeof(region)) ||
                region.State != MEM_COMMIT)
            {
                why = "its payload is outside committed memory";
                return nullptr;
            }
            from = reinterpret_cast<std::uint64_t>(region.BaseAddress) + region.RegionSize;
        }
        sizeOut = *size;
        static const auto none = std::make_shared<const Bytes>();
        if (sizeOnly)
            return none;
        auto out = std::make_shared<Bytes>(*size);
        if (!guardedCopy(out->data(), reinterpret_cast<const void *>(*data), out->size()) || !isLoaded())
        {
            why = "its package changed during the copy";
            return nullptr;
        }
        return out;
    }
};
Loaded loadedPaks;
rpak_only_maps::Store store;

// Writes what changed in the engine's package slots since the last call, so the log orders packages against files.
void observePaks()
{
    if (!loadedPaks.ready)
        return;
    bool changed = false;
    {
        const std::lock_guard lock(loadedPaks.mutex);
        for (std::uint32_t i = 0; i <= loadedPaks.slotMask; ++i)
        {
            const auto address = loadedPaks.slotAddress(i);
            const auto state = peek<PakSlot>(address);
            if (!state || *state == loadedPaks.seen[i])
                continue;
            loadedPaks.seen[i] = *state;
            const auto name = peek<std::uint64_t>(address + 0x18);
            if (auto &old = loadedPaks.names[i]; !old.empty())
            {
                if (const auto found = loadedPaks.loadedNames.find(old); found != loadedPaks.loadedNames.end())
                    loadedPaks.loadedNames.erase(found);
                old.clear();
            }
            if (state->status == Loaded::loadedStatus && name)
            {
                auto file = modfiles::lower(peekString(*name));
                if (const auto cut = file.find_last_of("/\\"); cut != file.npos)
                    file.erase(0, cut + 1);
                loadedPaks.loadedNames.insert(loadedPaks.names[i] = std::move(file));
            }
            if (state->status == 0)
                continue;
            changed = true;
            const auto count = peek<std::uint32_t>(address + 0x14).value_or(0);
            std::uint32_t wraps = 0;
            if (const auto guids = peek<std::uint64_t>(address + 0x28);
                guids && state->status == Loaded::loadedStatus)
                for (std::uint32_t a = 0; a < count; ++a)
                {
                    const auto guid = peek<std::uint64_t>(*guids + a * 8ull);
                    if (!guid)
                        break;
                    const auto found = loadedPaks.find(*guid);
                    if (!found || found->typeSlot != Loaded::slotOf(mod_packages::wrapType))
                        continue;
                    ++wraps;
                    const auto known = store.known.find(*guid);
                    log("  wrap asset " + hex(*guid) +
                        (known == store.known.end() ? std::string() : " \"" + known->second + "\""));
                }
            log("pak \"" + (name ? peekString(*name) : std::string()) + "\" handle " + std::to_string(state->handle) +
                " status " + std::to_string(state->status) +
                (state->status == Loaded::loadedStatus ? " LOADED, " + std::to_string(wraps) + " WRAP assets" : ""));
        }
    }
    if (changed)
        summary("after a package change");
}

// ---- A file found for a request ----

// A package that is not preloaded by its mod belongs to a level: its files are served only while the engine has the
// package it is tied to loaded. Without the engine's package table that cannot be told, and the
// files are served at any time (said once in the log at start).
bool inScope(const mod_packages::PakOnDisk &pak)
{
    if (pak.always() || !loadedPaks.ready)
        return true;
    observePaks();
    const std::lock_guard lock(loadedPaks.mutex);
    return loadedPaks.loadedNames.contains(pak.scope());
}
// `why` is set when a WRAP asset for the name exists and cannot be used. Without `bytes` only name, size and time
// are filled, and nothing is mapped or copied.
std::optional<File> lookup(const char *request, bool bytes, std::string *why) noexcept
{
    try
    {
        if (!request || !*request)
            return std::nullopt;
        for (auto &name : mod_packages::candidates(request, roots))
        {
            if (mapLightHas(name, nullptr))
                continue;
            const auto file = store.find(name);
            if (file && !inScope(*file->pak))
            {
                // Expected on other levels; on the package's own level it means the file was asked for too early.
                logOnce("NOTE \"" + name + "\" was asked for while " + file->pak->name() +
                        " is not loaded, so the game's own copy is used");
            }
            else if (file)
            {
                if (!bytes)
                    return File{std::move(name), "file " + file->pak->name(), nullptr, nullptr, nullptr,
                                file->pak->sizeOf(file->guid).value_or(0), file->pak->time()};
                if (auto opened = file->pak->open(file->guid))
                    return File{std::move(name), "file " + file->pak->name(), std::move(opened->pak), nullptr,
                                opened->data, opened->size, file->pak->time()};
                if (why)
                    *why = "\"" + name + "\": " + file->pak->name() + " was written again without this file";
                continue;
            }
            std::string problem;
            std::uint64_t size = 0;
            if (auto copied = loadedPaks.payload(rsr::string_to_guid(name), problem, size, !bytes))
            {
                const auto data = copied->data();
                return File{std::move(name), "loaded package", nullptr, std::move(copied), data, size, startTime};
            }
            if (why && !problem.empty())
                *why = "\"" + name + "\": " + problem;
        }
    }
    catch (const std::exception &problem)
    {
        if (why)
            *why = std::string("\"") + request + "\": " + problem.what();
    }
    catch (...)
    {
    }
    return std::nullopt;
}

// ---- Hooks of the routes that only this plugin has ----

using ReadKeyValues = std::uint64_t (*)(void *, void *, const char *, const char *, void *);
using MountedVpk = void *(*)(void *, int);
using FindFirstEx = const char *(*)(void *, const char *, const char *, std::int64_t *, void *);
using FindNext = const char *(*)(void *, std::int64_t);
using FindIsDirectory = bool (*)(void *, std::int64_t);
using FindClose = void (*)(void *, std::int64_t);
ReadKeyValues originalReadKeyValues = nullptr;
MountedVpk originalMountedVpk = nullptr;
FindFirstEx originalFindFirstEx = nullptr;
FindNext originalFindNext = nullptr;
FindIsDirectory originalFindIsDirectory = nullptr;
FindClose originalFindClose = nullptr;
// KeyValues refuses a .vmt that is in no VPK while a VPK is mounted. For a name with a WRAP asset it is told, 1 time,
// that none is.
thread_local bool hideMountedVpk = false;

void *hookedMountedVpk(void *self, int index)
{
    // Another plugin can hook this too. It is asked every time, so its own 1 time is over with this one's.
    const auto vpk = originalMountedVpk(self, index);
    return std::exchange(hideMountedVpk, false) ? nullptr : vpk;
}
std::uint64_t hookedReadKeyValues(void *self, void *files, const char *name, const char *pathID, void *symbols)
{
    File file;
    const bool mine = !passing() && hasFile(name, file);
    const auto before = std::exchange(hideMountedVpk, mine);
    const auto result = originalReadKeyValues(self, files, name, pathID, symbols);
    const bool asked = !hideMountedVpk; // the engine asked for the mounted VPK and was told there is none
    hideMountedVpk = before;
    if (mine)
        quiet([&] {
            if (result & 0xff)
                served(routeKeyValues, file.name, std::string("loaded") + (asked ? ", VPK gate lifted" : ""));
            else
                failed(routeKeyValues, file.name,
                       std::string("KeyValues did not load it") +
                           (asked ? "" : "; the mounted VPK was never asked for"));
        });
    return result;
}
// A listing the engine runs, with the names packages add to it. A listing that found nothing on disk or in a VPK
// gets a handle above the engine's 16-bit range, which the 3 hooks below never pass on.
struct Listing
{
    bool real = false, own = false; // the engine has this handle; the last name came from a package
    std::vector<std::string> extra;
    std::set<std::string> shown;
    std::size_t next = 0;
};
std::mutex listingMutex;
std::map<std::int64_t, Listing> listings;
std::int64_t nextListing = 0x10000;

const char *nextOwn(Listing &listing)
{
    while (listing.next < listing.extra.size())
    {
        const auto &name = listing.extra[listing.next++];
        if (!listing.shown.insert(modfiles::lower(name)).second)
            continue;
        listing.own = true;
        return name.c_str();
    }
    return nullptr;
}
const char *hookedFindFirstEx(void *self, const char *wild, const char *pathID, std::int64_t *handle, void *filter)
{
    const auto first = originalFindFirstEx(self, wild, pathID, handle, filter);
    if (passing() || !wild || !handle)
        return first;
    try
    {
        std::vector<std::string> extra;
        for (const auto &name : mod_packages::candidates(wild, roots))
            if (extra = store.list(name); !extra.empty())
                break;
        if (extra.empty())
            return first;
        const std::lock_guard lock(listingMutex);
        const auto key = first ? *handle : nextListing++;
        auto &listing = listings[key] = Listing{first != nullptr, false, std::move(extra), {}, 0};
        served(routeList, modfiles::gameName(wild), std::to_string(listing.extra.size()) + " names from packages");
        if (first)
        {
            listing.shown.insert(modfiles::lower(first));
            return first;
        }
        *handle = key;
        return nextOwn(listing);
    }
    catch (...)
    {
        quiet([&] { failed(routeList, wild, "the names from packages could not be added"); });
        return first;
    }
}
const char *hookedFindNext(void *self, std::int64_t handle)
{
    try
    {
        {
            const std::lock_guard lock(listingMutex);
            const auto found = listings.find(handle);
            if (found != listings.end() && (!found->second.real || found->second.own))
                return nextOwn(found->second);
            if (found == listings.end())
                return originalFindNext(self, handle);
        }
        const auto name = originalFindNext(self, handle);
        const std::lock_guard lock(listingMutex);
        const auto found = listings.find(handle);
        if (found == listings.end())
            return name;
        if (name)
        {
            found->second.shown.insert(modfiles::lower(name));
            return name;
        }
        return nextOwn(found->second);
    }
    catch (...)
    {
        return nullptr;
    }
}
bool hookedFindIsDirectory(void *self, std::int64_t handle)
{
    {
        const std::lock_guard lock(listingMutex);
        if (const auto found = listings.find(handle);
            found != listings.end() && (!found->second.real || found->second.own))
            return false;
    }
    return originalFindIsDirectory(self, handle);
}
void hookedFindClose(void *self, std::int64_t handle)
{
    {
        const std::lock_guard lock(listingMutex);
        if (const auto found = listings.find(handle); found != listings.end())
        {
            const bool real = found->second.real;
            listings.erase(found);
            if (!real)
                return;
        }
    }
    originalFindClose(self, handle);
}
}

extern "C" __declspec(dllexport) bool PluginInstance_OnLoad(const char *, const char *)
{
    try
    {
        if (!begin("ResourceRpakOnlyMaps", rpak_only_maps::contract, rpak_only_maps::patterns))
            return false;
        loadedPaks.resolve();
        const auto mods = enabledMods();
        store = rpak_only_maps::readStore(mods, [](const std::string &text) { log(text); });
        log("package files: " + std::to_string(mods.size()) + " enabled mods, " + std::to_string(store.mods) +
            " with " + mod_packages::requirementsFile + ", " + std::to_string(store.paks) + " packages, " +
            std::to_string(store.files.size()) + " files, " + std::to_string(store.names.size()) + " named");
        Source source;
        source.lookup = &lookup;
        source.before = [](void *) { observePaks(); };
        source.leave = [](void *self, const File &file) { return mapLightHas(file.name, self); };
        const bool serving = serve(source);
        install(routeKeyValues, {{"read KeyValues", slot(originalReadKeyValues), raw(&hookedReadKeyValues)},
                                 {"mounted VPK", slot(originalMountedVpk), raw(&hookedMountedVpk)}});
        install(routeList, {{"find first", slot(originalFindFirstEx), raw(&hookedFindFirstEx)},
                            {"find next", slot(originalFindNext), raw(&hookedFindNext)},
                            {"find is directory", slot(originalFindIsDirectory), raw(&hookedFindIsDirectory)},
                            {"find close", slot(originalFindClose), raw(&hookedFindClose)}});
        if (store.scoped && !loadedPaks.ready)
            log("FAIL scope: packages of a level cannot be told from loaded ones, so their files are served on "
                "every level");
        summary("at start");
        return serving;
    }
    catch (const std::exception &problem)
    {
        log(std::string("FAIL not started: ") + problem.what());
    }
    catch (...)
    {
        log("FAIL not started: unknown error");
    }
    return false;
}

extern "C" __declspec(dllexport) bool PluginInstance_OnUnload()
{
    stop();
    return true;
}
