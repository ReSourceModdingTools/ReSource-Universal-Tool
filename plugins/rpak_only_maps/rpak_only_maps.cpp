// RPAK-Only Maps: the game reads named files from WRAP assets of RPAKs, so a mod needs no VPK.
// A request is served when a WRAP asset whose GUID is the hash of the requested name exists, in a package an enabled
// mod names in resource_requirements.json (read from the file, so it is there before the engine loads anything) or
// in a package the engine has loaded. There is no list of paths or types. Such a file wins over VPK and loose copies.
// It also puts the light of a scene a mod names there (a menu room) in every map, while the map is opened.
// Every route writes to platform/ResourceRpakOnlyMaps.log when it first serves a name and whenever it fails.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <detours.h>
#include <sys/stat.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdarg>
#include <cstring>
#include <ctime>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include "formats/scene_light_merge.hpp"
#include "foundation/guid.hpp"
#include "rpak_only_maps_core.hpp"
#include "foundation/plugin_mods.hpp"

namespace
{
namespace fs = std::filesystem;
using Bytes = std::vector<std::uint8_t>;

// ---- Log ----

fs::path logPath;
std::mutex logMutex;
ULONGLONG started = 0;
void log(const std::string &message) noexcept
{
    try
    {
        const std::lock_guard lock(logMutex);
        static std::ofstream out(logPath, std::ios::trunc);
        out << "ms=" << GetTickCount64() - started << " thread=" << GetCurrentThreadId() << ' ' << message << '\n';
        out.flush();
    }
    catch (...)
    {
        OutputDebugStringA("ResourceRpakOnlyMaps: the log could not be written\n");
    }
}
std::string hex(std::uint64_t value)
{
    std::ostringstream out;
    out << "0x" << std::hex << value;
    return out.str();
}

// 1 row per way the engine can ask for a file. `served` and `failed` count requests for names that have a WRAP asset.
enum Route : std::size_t
{
    routeOpen,
    routeDisk,
    routeExists,
    routeStat,
    routeCache,
    routeKeyValues,
    routeTime,
    routeList,
    routeAsync,
    routeCount
};
struct RouteState
{
    const char *name, *covers;
    bool installed = false;
    std::atomic<std::uint64_t> served{0}, failed{0};
};
std::array<RouteState, routeCount> routes{{
    {"open", "open by name: BSP, lumps, ENT, NM, AIN, VTF, TXT, the VPK directory of a map"},
    {"disk", "opens at the disk step without an open by name: the BSP's embedded pack lump"},
    {"exists", "file exists and size by name"},
    {"stat", "the map test, the full path of a name, the VPK mount"},
    {"cache", "the VPK cache, which would answer before the package"},
    {"keyvalues", "VMT and other KeyValues files without a VPK"},
    {"time", "file time"},
    {"list", "folder listings: the SDK map list"},
    {"async", "the async file system (observed only, nothing is served there)"},
}};
std::mutex notedMutex;
std::set<std::pair<std::size_t, std::string>> noted;
// The first request of a name on a route is written out; later ones only count.
void served(Route route, const std::string &name, const std::string &detail)
{
    ++routes[route].served;
    const std::lock_guard lock(notedMutex);
    if (noted.emplace(route, name).second)
        log(std::string("OK ") + routes[route].name + " \"" + name + "\" " + detail);
}
void failed(Route route, const std::string &name, const std::string &why)
{
    ++routes[route].failed;
    log(std::string("FAIL ") + routes[route].name + " \"" + name + "\" " + why);
}
void summary(const char *when)
{
    std::string text = std::string("routes (") + when + "):";
    for (const auto &route : routes)
        text += std::string(" ") + route.name + "=" +
                (route.installed ? std::to_string(route.served.load()) + " served " +
                                       std::to_string(route.failed.load()) + " failed"
                                 : "NOT INSTALLED") +
                ";";
    log(text);
}

// ---- Engine memory ----

// Engine memory can be freed by another thread at any time; a failed copy is an answer, not a fault.
bool guardedCopy(void *to, const void *from, std::size_t size) noexcept
{
    __try
    {
        std::memcpy(to, from, size);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}
template <class T> std::optional<T> peek(std::uint64_t address)
{
    T value{};
    return address && guardedCopy(&value, reinterpret_cast<const void *>(address), sizeof(value))
               ? std::optional<T>(value)
               : std::nullopt;
}
std::string peekString(std::uint64_t address)
{
    std::string out;
    for (auto c = peek<char>(address); c && *c; c = peek<char>(++address))
        out += *c;
    return out;
}

// ---- What the game looks like: found in its file, because detours of the SDK change function starts in memory ----

std::map<std::string_view, std::uint64_t> at; // pattern name to address in this process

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
        const auto b = peek<Binding>(registry + slotOf(rpak_only_maps::wrapType) * 0x40ull);
        return b && b->type == rpak_only_maps::wrapType ? b : std::nullopt;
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
        if (!type || !found || found->typeSlot != slotOf(rpak_only_maps::wrapType))
            return nullptr;
        if (type->version != rpak_only_maps::wrapVersion || type->nativeSize != rpak_only_maps::wrapHeaderSize)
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
std::vector<std::string> roots;
std::int64_t startTime = 0;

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
                    if (!found || found->typeSlot != Loaded::slotOf(rpak_only_maps::wrapType))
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

struct File
{
    std::string name, origin;
    std::shared_ptr<const rpak_only_maps::Mapping> mapped;
    std::shared_ptr<const Bytes> copied;
    const std::uint8_t *data = nullptr;
    std::uint64_t size = 0;
    std::int64_t time = 0;
    std::shared_ptr<const Bytes> head; // replaces the first bytes
};
// A package that is not preloaded by its mod belongs to a level: its files are served only while the engine has the
// package it is tied to loaded. Without the engine's package table that cannot be told, and the
// files are served at any time (said once in the log at start).
bool inScope(const rpak_only_maps::PakOnDisk &pak)
{
    if (pak.always() || !loadedPaks.ready)
        return true;
    observePaks();
    const std::lock_guard lock(loadedPaks.mutex);
    return loadedPaks.loadedNames.contains(pak.scope());
}
// Files a map gets while it is open: its lumps, entities and cubemap with the light of the scenes. Defined below.
std::shared_ptr<const Bytes> litFile(const std::string &name);
// `why` is set when a WRAP asset for the name exists and cannot be used. Without `bytes` only name, size and time
// are filled, and nothing is mapped or copied.
std::optional<File> lookup(const char *request, bool bytes, std::string *why = nullptr) noexcept
{
    try
    {
        if (!request || !*request)
            return std::nullopt;
        for (auto &name : rpak_only_maps::candidates(request, roots))
        {
            if (auto data = litFile(name))
            {
                const auto from = data->data();
                const auto size = data->size();
                return File{std::move(name), "the map with the scene light", nullptr, std::move(data), from, size,
                            startTime};
            }
            const auto file = store.find(name);
            if (file && !inScope(*file->pak))
            {
                // Expected on other levels; on the package's own level it means the file was asked for too early.
                const std::lock_guard lock(notedMutex);
                if (noted.emplace(routeCount, "scope " + name).second)
                    log("NOTE \"" + name + "\" was asked for while " + file->pak->name() +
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
bool hasFile(const char *request, File &out, bool bytes = false) noexcept
{
    std::string why;
    auto file = lookup(request, bytes, &why);
    if (!file)
    {
        try
        {
            if (!why.empty())
            {
                const std::lock_guard lock(notedMutex);
                if (noted.emplace(routeCount, why).second)
                    log("FAIL lookup " + why);
            }
        }
        catch (...)
        {
        }
        return false;
    }
    out = std::move(*file);
    return true;
}

// Slot order of the engine's CStdFilesystemFile. The engine closes a file with FS_fclose and then the deleting
// destructor, so the object keeps what it reads alive and frees itself with this module's allocator.
class MemoryFile
{
  public:
    explicit MemoryFile(File file) : file_(std::move(file)) {}
    virtual ~MemoryFile() = default;
    virtual void FS_setbufsize(unsigned) {}
    virtual void FS_fclose() {}
    virtual void FS_fseek(std::int64_t to, int origin)
    {
        const auto size = std::int64_t(file_.size);
        const auto base = origin == SEEK_SET ? 0 : origin == SEEK_CUR ? std::int64_t(at_) : size;
        at_ = std::uint64_t(std::clamp<std::int64_t>(base + to, 0, size));
        end_ = false;
    }
    virtual std::int64_t FS_ftell() { return std::int64_t(at_); }
    virtual int FS_feof() { return end_; }
    virtual std::size_t FS_fread(void *to, std::size_t room, std::size_t size)
    {
        const auto count = std::size_t((std::min<std::uint64_t>)({room, size, file_.size - at_}));
        // A mapped package can fail to page in (removed drive); the read then ends short and the file reports it.
        if (count && !guardedCopy(to, file_.data + at_, count))
        {
            if (!std::exchange(error_, true))
                log("FAIL read \"" + file_.name + "\" at " + std::to_string(at_) + ": the package could not be read");
            return 0;
        }
        if (file_.head && at_ < file_.head->size())
            std::memcpy(to, file_.head->data() + at_, (std::min)(count, std::size_t(file_.head->size() - at_)));
        at_ += count;
        end_ = end_ || count < size;
        return count;
    }
    virtual std::size_t FS_fwrite(const void *, std::size_t) { return 0; }
    virtual bool FS_setmode(int) { return true; }
    virtual std::size_t FS_vfprintf(const char *, va_list) { return 0; }
    virtual int FS_ferror() { return error_; }
    virtual int FS_fflush() { return 0; }
    virtual char *FS_fgets(char *to, int size)
    {
        if (size <= 0)
            return nullptr;
        int n = 0;
        char c = 0;
        while (n + 1 < size && at_ < file_.size && guardedCopy(&c, file_.data + at_, 1))
        {
            ++at_;
            if ((to[n++] = c) == '\n')
                break;
        }
        to[n] = 0;
        end_ = end_ || (at_ == file_.size && (!n || to[n - 1] != '\n'));
        return n ? to : nullptr;
    }
    virtual int FS_GetSectorSize() { return 1; }

  private:
    File file_;
    std::uint64_t at_ = 0;
    bool end_ = false, error_ = false;
};

// ---- Hooks ----

using OpenEx = void *(*)(void *, const char *, const char *, unsigned, const char *, char **);
using ReadVpk = void *(*)(void *, void *, const char *);
using Fopen = void *(*)(void *, const char *, const char *, unsigned, std::int64_t *);
using SizePath = std::int64_t (*)(void *, void *, const char *, void *);
using Stat = int (*)(void *, const char *, struct _stat64i32 *);
using ReadCache = bool (*)(void *, const char *, void *);
using ReadKeyValues = std::uint64_t (*)(void *, void *, const char *, const char *, void *);
using MountedVpk = void *(*)(void *, int);
// The engine's IBaseFileSystem: the second table of its file system object. A type of its own, because its functions
// take that address and the others the object itself; with the wrong one the engine calls through unrelated memory.
struct BaseFiles
{
    void **table;
};
BaseFiles *baseFiles(void *object) { return reinterpret_cast<BaseFiles *>(static_cast<std::uint8_t *>(object) + 8); }
using FileTime = std::int64_t (*)(BaseFiles *, const char *, const char *);
using FindFirstEx = const char *(*)(void *, const char *, const char *, std::int64_t *, void *);
using FindNext = const char *(*)(void *, std::int64_t);
using FindIsDirectory = bool (*)(void *, std::int64_t);
using FindClose = void (*)(void *, std::int64_t);
using OpenAsync = int (*)(const char *, int, std::size_t *);
OpenEx originalOpenEx = nullptr;
ReadVpk originalReadVpk = nullptr;
Fopen originalFopen = nullptr;
SizePath originalSizePath = nullptr;
Stat originalStat = nullptr;
ReadCache originalReadCache = nullptr;
ReadKeyValues originalReadKeyValues = nullptr;
MountedVpk originalMountedVpk = nullptr;
FileTime originalFileTime = nullptr;
FindFirstEx originalFindFirstEx = nullptr;
FindNext originalFindNext = nullptr;
FindIsDirectory originalFindIsDirectory = nullptr;
FindClose originalFindClose = nullptr;
OpenAsync originalOpenAsync = nullptr;
std::atomic<bool> stopping = false;

// What the current thread's open hands to the engine's disk step.
struct Offer
{
    const File *file;
    bool taken = false;
};
thread_local Offer *offer = nullptr;
// Set while the game's own copy is tried after a failed offer: the disk step then serves nothing.
thread_local bool passThrough = false;
bool readMode(const char *options)
{
    const std::string_view mode = options ? options : "";
    return mode.starts_with('r') && mode.find('+') == mode.npos;
}
// KeyValues refuses a .vmt that is in no VPK while a VPK is mounted. For a name with a WRAP asset it is told, 1 time,
// that none is.
thread_local bool hideMountedVpk = false;

// A hook must never let a C++ exception reach the engine; logging is all that can throw in them.
template <class Action> void quiet(Action action) noexcept
{
    try
    {
        action();
    }
    catch (...)
    {
    }
}

// ---- The light of scenes for every map ----

struct Scene
{
    std::string name;
    scene_light::Scene data;
};
std::vector<Scene> scenes; // written at start only
struct LitMap
{
    std::string map;
    Bytes original;                       // header the light was added to
    std::shared_ptr<const Bytes> header; // nothing when the map stays as it is
    std::map<std::string, std::shared_ptr<const Bytes>> files;
    std::map<std::string, std::int64_t> times; // of every file that was read for it
};
std::mutex litMutex; // never held during a call of the engine
std::shared_ptr<const LitMap> litMap;
std::atomic<void *> fileSystem = nullptr;
// Set while the files of the map alone are read. `openedPath` then gets the place on disk the engine opened.
thread_local bool originals = false;
thread_local std::string *openedPath = nullptr;
struct Originals
{
    bool before = std::exchange(originals, true);
    ~Originals() { originals = before; }
};

// "maps/name.bsp" for that file and its lumps.
std::string mapOf(const std::string &name)
{
    const auto end = name.starts_with("maps/") ? name.find(".bsp") : name.npos;
    return end == name.npos || (end + 4 != name.size() && name[end + 4] != '.') ? std::string()
                                                                                : name.substr(0, end + 4);
}
// A file as the game would open it without the light of scenes.
std::optional<File> originalFile(void *self, const std::string &name, const char *pathID)
{
    const Originals scope;
    if (auto file = lookup(name.c_str(), true))
        return file;
    std::string place;
    const auto before = std::exchange(openedPath, &place);
    const auto handle = originalOpenEx(self, name.c_str(), "rb", 0, pathID, nullptr);
    openedPath = before;
    if (!handle)
        return std::nullopt;
    const auto files = baseFiles(self);
    const auto table = files->table;
    const auto read = reinterpret_cast<std::int64_t (*)(void *, void *, std::int64_t, void *)>(table[0]);
    const auto close = reinterpret_cast<void (*)(void *, void *)>(table[3]);
    const auto length = reinterpret_cast<std::int64_t (*)(void *, void *)>(table[7]); // of a handle; 6 takes a name
    struct Close
    {
        std::function<void()> run;
        ~Close() { run(); }
    } closing{[&] { close(files, handle); }};
    // For a file inside a VPK the engine opens the archive itself when it was not open yet.
    if (rpak_only_maps::isPlaceOf(place, name))
        try
        {
            auto mapped = std::make_shared<const rpak_only_maps::Mapping>(fs::path(place));
            const auto data = mapped->data();
            const auto size = mapped->size();
            const auto time = mapped->time();
            return File{name, "file " + place, std::move(mapped), nullptr, data, size, time};
        }
        catch (const std::exception &)
        {
            // An empty file cannot be mapped; it is read below.
        }
    const auto size = length(files, handle);
    if (size < 0)
        throw std::runtime_error("the size of " + name + " cannot be read");
    auto bytes = std::make_shared<Bytes>(std::size_t(size));
    for (std::size_t done = 0; done < bytes->size();)
    {
        const auto got = read(files, bytes->data() + done, std::int64_t(bytes->size() - done), handle);
        if (got <= 0)
            throw std::runtime_error(name + " cannot be read to its end");
        done += std::size_t(got);
    }
    const auto data = bytes->data();
    return File{name, place.empty() ? "the game's VPK" : "the archive " + place, nullptr, std::move(bytes), data, std::uint64_t(size), startTime};
}
std::int64_t originalTime(void *self, const std::string &name)
{
    const Originals scope;
    if (const auto file = lookup(name.c_str(), false))
        return file->time;
    return originalFileTime ? originalFileTime(baseFiles(self), name.c_str(), "GAME") : 0;
}
Bytes part(const File &file, std::uint64_t from, std::uint64_t size)
{
    if (from >= file.size)
        return {};
    Bytes out(std::size_t((std::min)(size, file.size - from)));
    if (!out.empty() && !guardedCopy(out.data(), file.data + from, out.size()))
        throw std::runtime_error(file.name + " cannot be read");
    return out;
}
// Adds the scenes to the map in `bsp`, or takes the last result when none of the map's files changed.
std::shared_ptr<const LitMap> lightMap(void *self, const std::string &map, const File &bsp)
{
    const auto began = GetTickCount64();
    auto made = std::make_shared<LitMap>();
    made->map = map;
    made->original = part(bsp, 0, scene_light::headerSize);
    std::shared_ptr<const LitMap> last;
    {
        const std::lock_guard lock(litMutex);
        last = litMap;
    }
    if (last && last->map == map && last->original == made->original &&
        std::all_of(last->times.begin(), last->times.end(),
                    [&](const auto &row) { return originalTime(self, row.first) == row.second; }))
        return last;
    made->times[map] = originalTime(self, map);
    std::map<std::string, Bytes> files;
    auto header = made->original;
    std::string text;
    for (const auto &scene : scenes)
        try
        {
            auto merged = scene_light::merge(
                scene.data, map,
                [&](std::uint64_t from, std::uint64_t size) {
                    auto out = part(bsp, from, size);
                    for (std::size_t i = 0; i < out.size() && from + i < header.size(); ++i)
                        out[i] = header[std::size_t(from) + i];
                    return out;
                },
                [&](const std::string &name) -> std::optional<Bytes> {
                    if (const auto found = files.find(name); found != files.end())
                        return found->second;
                    made->times[name] = originalTime(self, name);
                    const auto file = originalFile(self, name, "GAME");
                    return file ? std::optional(part(*file, 0, file->size)) : std::nullopt;
                });
            if (merged.present)
            {
                text += ", " + scene.name + " is in the map already";
                continue;
            }
            header = std::move(merged.header);
            for (auto &[name, data] : merged.files)
                files[name] = std::move(data);
            text += ", " + scene.name + " added at height " + std::to_string(std::int64_t(merged.height)) +
                    (merged.note.empty() ? "" : " " + merged.note);
        }
        catch (const std::exception &problem)
        {
            text += ", NOT " + scene.name + ": " + problem.what();
        }
    std::uint64_t size = 0;
    for (auto &[name, data] : files)
    {
        size += data.size();
        made->files[name] = std::make_shared<const Bytes>(std::move(data));
    }
    if (!files.empty())
        made->header = std::make_shared<const Bytes>(std::move(header));
    log("light of scenes: \"" + map + "\" from " + bsp.origin + text + ", " + std::to_string(files.size()) + " files, " +
        std::to_string(size) + " bytes, " + std::to_string(GetTickCount64() - began) + " ms");
    const std::lock_guard lock(litMutex);
    return litMap = std::move(made);
}
std::shared_ptr<const Bytes> litFile(const std::string &name)
{
    if (originals || scenes.empty())
        return nullptr;
    const auto map = mapOf(name);
    if (map == name)
        return nullptr; // the open adds the header itself
    std::shared_ptr<const LitMap> lit;
    {
        const std::lock_guard lock(litMutex);
        lit = litMap;
    }
    // The archive of a map can be asked for before its BSP.
    if (const auto self = fileSystem.load(); self && !map.empty() && (!lit || lit->map != map))
    {
        const auto bsp = originalFile(self, map, "GAME");
        lit = bsp ? lightMap(self, map, *bsp) : nullptr;
    }
    if (!lit)
        return nullptr;
    const auto found = lit->files.find(name);
    return found == lit->files.end() ? nullptr : found->second;
}
// True when `file` is now the BSP `name` with the header of the lit map.
bool lightBsp(void *self, const char *name, const char *pathID, File &file) noexcept
{
    if (scenes.empty() || !name)
        return false;
    try
    {
        for (const auto &wanted : rpak_only_maps::candidates(name, roots))
        {
            if (mapOf(wanted) != wanted || wanted.empty())
                continue;
            auto bsp = originalFile(self, wanted, pathID);
            if (!bsp)
                continue;
            const auto lit = lightMap(self, wanted, *bsp);
            if (!lit->header)
                return false;
            bsp->head = lit->header;
            bsp->origin += " with the scene light";
            file = std::move(*bsp);
            return true;
        }
    }
    catch (const std::exception &problem)
    {
        log(std::string("light of scenes: NOT in \"") + name + "\": " + problem.what());
    }
    catch (...)
    {
    }
    return false;
}
void readScenes()
{
    for (const auto &row : store.lights)
        try
        {
            scenes.push_back({row.folder.substr(row.folder.rfind('/') + 1),
                              scene_light::readScene([&](const std::string &name) -> std::optional<Bytes> {
                                  const auto file = row.pak->open(rsr::string_to_guid(row.folder + "/" + name));
                                  return file ? std::optional(Bytes(file->data, file->data + file->size))
                                              : std::nullopt;
                              })});
        }
        catch (const std::exception &problem)
        {
            log("FAIL the scene light of " + modfiles::text(row.pak->path()) + ": " + problem.what() +
                "; maps are opened without it");
        }
}

void *hookedOpenEx(void *self, const char *name, const char *options, unsigned flags, const char *pathID,
                   char **resolved)
{
    // An open the engine makes inside another open is its own request: it never inherits the outer offer.
    struct Scope
    {
        Offer *outer = std::exchange(offer, nullptr);
        ~Scope() { offer = outer; }
    } scope;
    if (stopping || originals)
        return originalOpenEx(self, name, options, flags, pathID, resolved);
    fileSystem = self;
    quiet([] { observePaks(); });
    File file;
    if (!readMode(options) || (!lightBsp(self, name, pathID, file) && !hasFile(name, file, true)))
        return originalOpenEx(self, name, options, flags, pathID, resolved);
    Offer mine{&file};
    offer = &mine;
    const auto handle = originalOpenEx(self, name, options, flags, pathID, resolved);
    offer = nullptr;
    if (handle && mine.taken)
    {
        quiet([&] {
            served(routeOpen, file.name,
                   "size " + std::to_string(file.size) + " from " + file.origin + ", asked as \"" + name +
                       "\" path " + (pathID ? pathID : "-"));
        });
        return handle;
    }
    if (handle)
    {
        quiet([&] {
            failed(routeOpen, file.name, "the engine opened another copy before the disk step; that copy is used");
        });
        return handle;
    }
    quiet([&] {
        failed(routeOpen, file.name,
               std::string(mine.taken ? "the engine refused the memory file"
                                      : "the open never reached the disk step") +
                   ", asked as \"" + name + "\" path " + (pathID ? pathID : "-") +
                   "; the game's own copy is tried");
    });
    const auto before = std::exchange(passThrough, true);
    const auto stock = originalOpenEx(self, name, options, flags, pathID, resolved);
    passThrough = before;
    return stock;
}
void *hookedReadVpk(void *self, void *result, const char *name)
{
    if (!offer || stopping)
        return originalReadVpk(self, result, name);
    // The engine's own "not in this VPK": -1 as the entry and no flag byte.
    const std::int32_t missing = -1;
    std::memcpy(result, &missing, sizeof(missing));
    static_cast<std::uint8_t *>(result)[0x40] = 0;
    return result;
}
void *hookedFopen(void *self, const char *name, const char *options, unsigned flags, std::int64_t *size)
{
    if (stopping || passThrough)
        return originalFopen(self, name, options, flags, size);
    if (originals)
    {
        const auto file = originalFopen(self, name, options, flags, size);
        if (file && openedPath && name)
            quiet([&] { *openedPath = name; });
        return file;
    }
    const auto give = [&](const File &from) -> void * {
        MemoryFile *file = nullptr;
        quiet([&] { file = new MemoryFile(from); });
        if (file && size)
            *size = std::int64_t(from.size);
        return file;
    };
    if (offer)
    {
        if (!offer->taken)
            if (const auto file = give(*offer->file))
            {
                offer->taken = true;
                return file;
            }
        return originalFopen(self, name, options, flags, size);
    }
    // The engine also opens files at this step without an open by name before it: the BSP for its embedded pack
    // lump, and that pack again later. The place on disk it asks for is matched like any other request.
    File file;
    if (readMode(options) && hasFile(name, file, true))
        if (const auto memory = give(file))
        {
            quiet([&] {
                served(routeDisk, file.name,
                       "size " + std::to_string(file.size) + " from " + file.origin + ", asked as \"" + name + "\"");
            });
            return memory;
        }
    return originalFopen(self, name, options, flags, size);
}
std::int64_t hookedSizePath(void *self, void *searchPath, const char *name, void *extra)
{
    File file;
    if (stopping || !hasFile(name, file))
        return originalSizePath(self, searchPath, name, extra);
    quiet([&] { served(routeExists, file.name, "size " + std::to_string(file.size) + " from " + file.origin); });
    return std::int64_t(file.size);
}
int hookedStat(void *self, const char *path, struct _stat64i32 *out)
{
    File file;
    if (stopping || !out || !hasFile(path, file))
        return originalStat(self, path, out);
    // The size field of this structure is 32-bit; a larger file is one the engine's own stat cannot describe either.
    if (file.size > std::uint64_t((std::numeric_limits<_off_t>::max)()))
    {
        quiet([&] {
            failed(routeStat, file.name, "is larger than the engine's stat can report; the game's own copy is tried");
        });
        return originalStat(self, path, out);
    }
    *out = {};
    out->st_mode = _S_IFREG | _S_IREAD;
    out->st_nlink = 1;
    out->st_size = _off_t(file.size);
    out->st_atime = out->st_mtime = out->st_ctime = file.time;
    quiet([&] { served(routeStat, file.name, std::string("asked as \"") + path + "\" from " + file.origin); });
    return 0;
}
bool hookedReadCache(void *self, const char *name, void *cache)
{
    File file;
    if (stopping || originals)
        return originalReadCache(self, name, cache);
    bool bsp = false; // its header is added by the open
    if (!scenes.empty() && name)
        quiet([&] {
            const auto wanted = modfiles::gameName(name);
            bsp = !wanted.empty() && mapOf(wanted) == wanted;
        });
    if (bsp)
        return false;
    if (!hasFile(name, file))
        return originalReadCache(self, name, cache);
    quiet([&] { served(routeCache, file.name, "kept out of the VPK cache"); });
    return false;
}
void *hookedMountedVpk(void *self, int index)
{
    // Another plugin can hook this too. It is asked every time, so its own 1 time is over with this one's.
    const auto vpk = originalMountedVpk(self, index);
    return std::exchange(hideMountedVpk, false) ? nullptr : vpk;
}
std::uint64_t hookedReadKeyValues(void *self, void *files, const char *name, const char *pathID, void *symbols)
{
    File file;
    const bool mine = !stopping && hasFile(name, file);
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
std::int64_t hookedFileTime(BaseFiles *self, const char *name, const char *pathID)
{
    File file;
    if (stopping || !hasFile(name, file))
        return originalFileTime(self, name, pathID);
    quiet([&] { served(routeTime, file.name, "time " + std::to_string(file.time)); });
    return file.time;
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
    if (stopping || !wild || !handle)
        return first;
    try
    {
        std::vector<std::string> extra;
        for (const auto &name : rpak_only_maps::candidates(wild, roots))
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
int hookedOpenAsync(const char *path, int channel, std::size_t *size)
{
    File file;
    if (!stopping && hasFile(path, file))
        quiet([&] {
            failed(routeAsync, file.name,
                   std::string("was asked for through the async file system as \"") + path +
                       "\"; that route reads the disk only");
        });
    return originalOpenAsync(path, channel, size);
}

// ---- Start ----

struct Hook
{
    const char *pattern;
    void **original;
    void *replacement;
};
// 1 transaction per route: a route that cannot be hooked leaves the others working, and says so.
void install(Route route, std::initializer_list<Hook> hooks)
{
    std::string missing;
    for (const auto &hook : hooks)
        if (!at.contains(hook.pattern))
            missing += std::string(missing.empty() ? "" : ", ") + hook.pattern;
    if (!missing.empty())
        return log(std::string("FAIL route ") + routes[route].name + " is NOT INSTALLED: not found in this game: " +
                   missing + ". Not served: " + routes[route].covers);
    LONG error = DetourTransactionBegin();
    if (error == NO_ERROR)
        error = DetourUpdateThread(GetCurrentThread());
    for (const auto &hook : hooks)
    {
        if (error != NO_ERROR)
            break;
        *hook.original = reinterpret_cast<void *>(at[hook.pattern]);
        error = DetourAttach(hook.original, hook.replacement);
    }
    if (error == NO_ERROR)
        error = DetourTransactionCommit();
    else
        DetourTransactionAbort();
    if (error != NO_ERROR)
        return log(std::string("FAIL route ") + routes[route].name + " is NOT INSTALLED: hook error " +
                   std::to_string(error) + ". Not served: " + routes[route].covers);
    routes[route].installed = true;
    log(std::string("route ") + routes[route].name + " installed: " + routes[route].covers);
}
template <class T> void *raw(T function)
{
    return reinterpret_cast<void *>(function);
}
template <class T> void **slot(T &original)
{
    return &reinterpret_cast<void *&>(original);
}
}

extern "C" __declspec(dllexport) bool PluginInstance_OnLoad(const char *, const char *)
{
    try
    {
        std::wstring executableName(32768, L'\0'); // the longest path Windows has
        const auto length = GetModuleFileNameW(nullptr, executableName.data(), DWORD(executableName.size()));
        if (!length || length == executableName.size())
            return false;
        executableName.resize(length);
        const fs::path executable(executableName);
        const auto game = executable.parent_path();
        logPath = game / "platform" / "ResourceRpakOnlyMaps.log";
        started = GetTickCount64();
        startTime = std::int64_t(std::time(nullptr));
        log("ResourceRpakOnlyMaps contract " + std::to_string(rpak_only_maps::contract) + " in " +
            modfiles::text(executable.filename()));
        // Open files and threads inside a hook can outlive an unload, so the code stays mapped.
        HMODULE self = nullptr;
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                                reinterpret_cast<const wchar_t *>(&hookedOpenEx), &self))
        {
            log("FAIL not started: the plugin could not keep itself loaded");
            return false;
        }
        std::error_code ignored;
        for (const auto &root : {game, fs::current_path(ignored)})
            if (auto key = rpak_only_maps::rootKey(root);
                !key.empty() && std::find(roots.begin(), roots.end(), key) == roots.end())
                roots.push_back(std::move(key));

        const modfiles::Code code(executable);
        const auto image = reinterpret_cast<std::uint64_t>(GetModuleHandleW(nullptr));
        for (const auto &pattern : rpak_only_maps::patterns)
            if (const auto found = code.find(pattern.bytes))
                at[pattern.name] = image + *found;
        loadedPaks.resolve();

        if (std::wstring_view(GetCommandLineW()).find(L"-modsystem_disable") != std::wstring_view::npos)
            log("mods are disabled on the command line, so no package file of a mod is read");
        else
        {
            std::vector<fs::path> mods;
            for (const auto &root : modfiles::findRoots(game, {}, [](const std::string &text) { log(text); }))
                if (root.mod)
                    mods.push_back(root.path);
            store = rpak_only_maps::readStore(mods, [](const std::string &text) { log(text); });
            log("package files: " + std::to_string(mods.size()) + " enabled mods, " + std::to_string(store.mods) +
                " with " + rpak_only_maps::requirementsFile + ", " + std::to_string(store.paks) + " packages, " +
                std::to_string(store.files.size()) + " files, " + std::to_string(store.names.size()) + " named");
            readScenes();
        }

        install(routeOpen, {{"open", slot(originalOpenEx), raw(&hookedOpenEx)},
                            {"read from VPK", slot(originalReadVpk), raw(&hookedReadVpk)},
                            {"open on disk", slot(originalFopen), raw(&hookedFopen)}});
        install(routeExists, {{"size per path", slot(originalSizePath), raw(&hookedSizePath)}});
        install(routeStat, {{"stat", slot(originalStat), raw(&hookedStat)}});
        install(routeCache, {{"read from cache", slot(originalReadCache), raw(&hookedReadCache)}});
        install(routeKeyValues, {{"read KeyValues", slot(originalReadKeyValues), raw(&hookedReadKeyValues)},
                                 {"mounted VPK", slot(originalMountedVpk), raw(&hookedMountedVpk)}});
        install(routeTime, {{"file time", slot(originalFileTime), raw(&hookedFileTime)}});
        install(routeList, {{"find first", slot(originalFindFirstEx), raw(&hookedFindFirstEx)},
                            {"find next", slot(originalFindNext), raw(&hookedFindNext)},
                            {"find is directory", slot(originalFindIsDirectory), raw(&hookedFindIsDirectory)},
                            {"find close", slot(originalFindClose), raw(&hookedFindClose)}});
        install(routeAsync, {{"open async", slot(originalOpenAsync), raw(&hookedOpenAsync)}});
        routes[routeDisk].installed = routes[routeOpen].installed; // the same 3 hooks
        if (!routes[routeOpen].installed)
        {
            // The other hooks stay in place but pass everything through: a file must not exist without opening.
            stopping = true;
            log("FAIL not started: without the open route no file can be served, so nothing is served");
        }
        if (store.scoped && !loadedPaks.ready)
            log("FAIL scope: packages of a level cannot be told from loaded ones, so their files are served on "
                "every level");
        summary("at start");
        return routes[routeOpen].installed;
    }
    catch (const std::exception &problem)
    {
        log(std::string("FAIL not started: ") + problem.what());
        return false;
    }
    catch (...)
    {
        log("FAIL not started: unknown error");
        return false;
    }
}

extern "C" __declspec(dllexport) bool PluginInstance_OnUnload()
{
    // The hooks stay: a file object of this plugin can still be open. From here on they only pass requests through.
    stopping = true;
    summary("at unload");
    return true;
}
