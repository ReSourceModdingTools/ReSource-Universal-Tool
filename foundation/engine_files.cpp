#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <detours.h>
#include <sys/stat.h>
#include "engine_files.hpp"
#include <algorithm>
#include <array>
#include <cstdarg>
#include <cstring>
#include <ctime>
#include <fstream>
#include <functional>
#include <limits>
#include <mutex>
#include <set>
#include <sstream>
#include <stdexcept>
#include "plugin_mods.hpp"
#include "plugin_output.hpp"

namespace engine_files
{
std::map<std::string_view, std::uint64_t> at;
std::vector<std::string> roots;
std::int64_t startTime = 0;

namespace
{
// ---- Log ----

std::string pluginName;
fs::path logPath, game;
std::mutex logMutex;
ULONGLONG started = 0;
}
namespace
{
void writeLog(const std::string &message) noexcept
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
        plugin_output::warn("The log file could not be written");
    }
}
} // namespace
void log(const std::string &message) noexcept
{
    writeLog(message);
    plugin_output::report(message);
}
std::string hex(std::uint64_t value)
{
    std::ostringstream out;
    out << "0x" << std::hex << value;
    return out.str();
}

namespace
{
struct RouteState
{
    const char *name, *covers;
    bool wanted = false, installed = false;
    std::atomic<std::uint64_t> served{0}, failed{0};
};
std::array<RouteState, routeCount> routes{{
    {"open", "open by name: BSP, lumps, ENT, NM, AIN, VTF, TXT, the VPK directory of a map"},
    {"disk", "opens at the disk step without an open by name: the BSP's embedded pack lump"},
    {"exists", "file exists and size by name"},
    {"stat", "the map test, the full path of a name, the VPK mount"},
    {"cache", "the VPK cache, which would answer first"},
    {"keyvalues", "VMT and other KeyValues files without a VPK"},
    {"time", "file time"},
    {"list", "folder listings: the SDK map list"},
    {"async", "the async file system (observed only, nothing is served there)"},
}};
std::mutex notedMutex;
std::set<std::pair<std::size_t, std::string>> noted;
}
void logOnce(const std::string &message) noexcept
{
    quiet([&] {
        const std::lock_guard lock(notedMutex);
        if (noted.emplace(routeCount, message).second)
            log(message);
    });
}
// The first request of a name on a route is written out; later ones only count.
void served(Route route, const std::string &name, const std::string &detail)
{
    ++routes[route].served;
    const std::lock_guard lock(notedMutex);
    if (!noted.emplace(route, name).second)
        return;
    const auto line = std::string("OK ") + routes[route].name + " \"" + name + "\" " + detail;
    writeLog(line);
    plugin_output::say(plugin_output::Level::detail, line);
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
        if (route.wanted)
            text += std::string(" ") + route.name + "=" +
                    (route.installed ? std::to_string(route.served.load()) + " served " +
                                           std::to_string(route.failed.load()) + " failed"
                                     : "NOT INSTALLED") +
                    ";";
    log(text);
}

// ---- Engine memory ----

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
std::string peekString(std::uint64_t address)
{
    std::string out;
    for (auto c = peek<char>(address); c && *c; c = peek<char>(++address))
        out += *c;
    return out;
}

namespace
{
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
// The engine's IBaseFileSystem: the second table of its file system object. A type of its own, because its functions
// take that address and the others the object itself; with the wrong one the engine calls through unrelated memory.
struct BaseFiles
{
    void **table;
};
BaseFiles *baseFiles(void *object) { return reinterpret_cast<BaseFiles *>(static_cast<std::uint8_t *>(object) + 8); }
using FileTime = std::int64_t (*)(BaseFiles *, const char *, const char *);
using OpenAsync = int (*)(const char *, int, std::size_t *);
OpenEx originalOpenEx = nullptr;
ReadVpk originalReadVpk = nullptr;
Fopen originalFopen = nullptr;
SizePath originalSizePath = nullptr;
Stat originalStat = nullptr;
ReadCache originalReadCache = nullptr;
FileTime originalFileTime = nullptr;
OpenAsync originalOpenAsync = nullptr;
std::atomic<bool> stopping = false;
Source source;
// Set while the game's own copy is read: every hook of this plugin passes the request on. `openedPath` then gets the
// place on disk the engine opened.
thread_local bool originals = false;
thread_local std::string *openedPath = nullptr;
struct Originals
{
    bool before = std::exchange(originals, true);
    ~Originals() { originals = before; }
};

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
// What another plugin put in the place of an engine file has its functions outside the game.
bool isEngineObject(void *object)
{
    const auto table = peek<std::uint64_t>(reinterpret_cast<std::uint64_t>(object));
    MEMORY_BASIC_INFORMATION region{};
    return table && VirtualQuery(reinterpret_cast<const void *>(*table), &region, sizeof(region)) &&
           region.AllocationBase == GetModuleHandleW(nullptr);
}
// The function as the engine calls it, with the hooks of every plugin.
template <class T> T entry(const char *pattern)
{
    return reinterpret_cast<T>(at.at(pattern));
}
}

bool hasFile(const char *request, File &out, bool bytes) noexcept
{
    if (originals || !source.lookup)
        return false;
    std::string why;
    std::optional<File> file;
    quiet([&] { file = source.lookup(request, bytes, &why); });
    if (!file)
    {
        if (!why.empty())
            quiet([&] { logOnce("FAIL lookup " + why); });
        return false;
    }
    out = std::move(*file);
    return true;
}
bool mapLightHas(const std::string &name, void *fileSystem)
{
    static std::atomic<MapLightServes> known = nullptr;
    auto serves = known.load();
    if (!serves) // the game can load it after this plugin
    {
        const auto plugin = GetModuleHandleW(mapLightPlugin);
        serves = plugin ? reinterpret_cast<MapLightServes>(GetProcAddress(plugin, mapLightServes)) : nullptr;
        known = serves;
    }
    return serves && serves(name.c_str(), fileSystem);
}
bool passing()
{
    return stopping || originals || passThrough;
}
std::string_view offered()
{
    return offer ? std::string_view(offer->file->name) : std::string_view();
}
std::optional<File> originalFile(void *self, const std::string &name, const char *pathID)
{
    const Originals scope;
    std::string place;
    const auto before = std::exchange(openedPath, &place);
    const auto handle = entry<OpenEx>("open")(self, name.c_str(), "rb", 0, pathID, nullptr);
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
    if (mod_packages::isPlaceOf(place, name))
        try
        {
            auto mapped = std::make_shared<const mod_packages::Mapping>(fs::path(place));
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
    return File{name, place.empty() ? "a VPK or package" : "the archive " + place, nullptr, std::move(bytes), data, std::uint64_t(size), startTime};
}
std::int64_t originalTime(void *self, const std::string &name)
{
    const Originals scope;
    return at.contains("file time") ? entry<FileTime>("file time")(baseFiles(self), name.c_str(), "GAME") : 0;
}

namespace
{
void *hookedOpenEx(void *self, const char *name, const char *options, unsigned flags, const char *pathID,
                   char **resolved)
{
    // An open the engine makes inside another open is its own request: it never inherits the outer offer.
    struct Scope
    {
        Offer *outer = std::exchange(offer, nullptr);
        bool passed = std::exchange(passThrough, false);
        ~Scope()
        {
            offer = outer;
            passThrough = passed;
        }
    } scope;
    if (stopping || originals)
        return originalOpenEx(self, name, options, flags, pathID, resolved);
    if (source.before)
        quiet([&] { source.before(self); });
    File file;
    if (!readMode(options) || (!(source.open && source.open(self, name, pathID, file)) && !hasFile(name, file, true)))
        return originalOpenEx(self, name, options, flags, pathID, resolved);
    bool other = false;
    if (source.leave)
        quiet([&] { other = source.leave(self, file); });
    if (other)
    {
        passThrough = true;
        const auto handle = originalOpenEx(self, name, options, flags, pathID, resolved);
        passThrough = false;
        if (handle)
            return handle;
    }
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
        if (file && openedPath && name && isEngineObject(file))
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
    bool uncached = false;
    if (source.uncached && name)
        quiet([&] { uncached = source.uncached(name); });
    if (uncached)
        return false;
    if (!hasFile(name, file))
        return originalReadCache(self, name, cache);
    quiet([&] { served(routeCache, file.name, "kept out of the VPK cache"); });
    return false;
}
std::int64_t hookedFileTime(BaseFiles *self, const char *name, const char *pathID)
{
    File file;
    if (stopping || !hasFile(name, file))
        return originalFileTime(self, name, pathID);
    quiet([&] { served(routeTime, file.name, "time " + std::to_string(file.time)); });
    return file.time;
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
}

void install(Route route, std::initializer_list<Hook> hooks)
{
    routes[route].wanted = true;
    std::string missing;
    for (const auto &hook : hooks)
        if (!at.contains(hook.pattern))
            missing += std::string(missing.empty() ? "" : ", ") + hook.pattern;
    const auto reportHooks = [&](const std::string &reason) {
        for (const auto &hook : hooks)
        {
            const auto found = at.find(hook.pattern);
            const auto *place = found == at.end() ? nullptr : reinterpret_cast<const void *>(found->second);
            if (reason.empty())
                plugin_output::hook_set(hook.pattern, place);
            else
                plugin_output::hook_failed(hook.pattern, place,
                                           place ? reason : "its byte pattern is not in this game exactly once");
        }
    };
    if (!missing.empty())
    {
        reportHooks("another hook of the route \"" + std::string(routes[route].name) + "\" was not found");
        return log(std::string("FAIL route ") + routes[route].name + " is NOT INSTALLED: not found in this game: " +
                   missing + ". Not served: " + routes[route].covers);
    }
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
    {
        reportHooks("Detours error " + std::to_string(error));
        return log(std::string("FAIL route ") + routes[route].name + " is NOT INSTALLED: hook error " +
                   std::to_string(error) + ". Not served: " + routes[route].covers);
    }
    reportHooks({});
    routes[route].installed = true;
    log(std::string("route ") + routes[route].name + " installed: " + routes[route].covers);
}

bool begin(const char *plugin, unsigned contract, const std::vector<mod_packages::Pattern> &more)
{
    plugin_output::start(plugin);
    std::wstring executableName(32768, L'\0'); // the longest path Windows has
    const auto length = GetModuleFileNameW(nullptr, executableName.data(), DWORD(executableName.size()));
    if (!length || length == executableName.size())
    {
        plugin_output::warn("Not started: Windows does not tell the path of the game");
        return false;
    }
    executableName.resize(length);
    const fs::path executable(executableName);
    game = executable.parent_path();
    pluginName = plugin;
    logPath = game / "platform" / (pluginName + ".log");
    started = GetTickCount64();
    startTime = std::int64_t(std::time(nullptr));
    log(pluginName + " contract " + std::to_string(contract) + " in " + modfiles::text(executable.filename()));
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
        if (auto key = mod_packages::rootKey(root);
            !key.empty() && std::find(roots.begin(), roots.end(), key) == roots.end())
            roots.push_back(std::move(key));
    const modfiles::Code code(executable);
    const auto image = reinterpret_cast<std::uint64_t>(GetModuleHandleW(nullptr));
    for (const auto *list : {&patterns, &more})
        for (const auto &pattern : *list)
            if (const auto found = code.find(pattern.bytes))
                at[pattern.name] = image + *found;
            else
                plugin_output::detail("Not in this game exactly once: %s", std::string(pattern.name).c_str());
    for (const auto &route : routes)
        plugin_output::value(std::string("route.") + route.name, [&route] {
            return !route.wanted      ? std::string("not used")
                   : !route.installed ? std::string("not installed")
                                      : std::to_string(route.served) + " served, " + std::to_string(route.failed) +
                                            " failed";
        });
    return true;
}
std::vector<fs::path> enabledMods()
{
    std::vector<fs::path> mods;
    if (std::wstring_view(GetCommandLineW()).find(L"-modsystem_disable") != std::wstring_view::npos)
    {
        log("mods are disabled on the command line, so no package file of a mod is read");
        return mods;
    }
    for (const auto &root : modfiles::findRoots(game, {}, [](const std::string &text) { log(text); }))
        if (root.mod)
            mods.push_back(root.path);
    return mods;
}
bool serve(const Source &wanted)
{
    source = wanted;
    install(routeOpen, {{"open", slot(originalOpenEx), raw(&hookedOpenEx)},
                        {"read from VPK", slot(originalReadVpk), raw(&hookedReadVpk)},
                        {"open on disk", slot(originalFopen), raw(&hookedFopen)}});
    install(routeExists, {{"size per path", slot(originalSizePath), raw(&hookedSizePath)}});
    install(routeStat, {{"stat", slot(originalStat), raw(&hookedStat)}});
    install(routeCache, {{"read from cache", slot(originalReadCache), raw(&hookedReadCache)}});
    install(routeTime, {{"file time", slot(originalFileTime), raw(&hookedFileTime)}});
    install(routeAsync, {{"open async", slot(originalOpenAsync), raw(&hookedOpenAsync)}});
    routes[routeDisk].wanted = true;
    routes[routeDisk].installed = routes[routeOpen].installed; // the same 3 hooks
    if (!routes[routeOpen].installed)
    {
        // The other hooks stay in place but pass everything through: a file must not exist without opening.
        stopping = true;
        log("FAIL not started: without the open route no file can be served, so nothing is served");
    }
    return routes[routeOpen].installed;
}
void stop()
{
    stopping = true;
    summary("at unload");
    plugin_output::stop();
}
}
