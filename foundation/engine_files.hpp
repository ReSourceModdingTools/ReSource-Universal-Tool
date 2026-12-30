// Gives the game files that are not where it looks for them: every way the engine can ask for a file by name is hooked,
// and a `Source` says which names it has and what is in them. A plugin links this file and sets its own source.
// Several plugins can do this in 1 game. Reads of the game's own copy go through the hooks of all of them, so the
// order in which they were loaded does not matter; a plugin whose files another one changes leaves those to it
// (`Source::leave`).
#pragma once
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include "mod_packages.hpp"

namespace engine_files
{
namespace fs = std::filesystem;
using Bytes = std::vector<std::uint8_t>;

// ---- The Menu Light plugin changes files of maps, also of maps that another plugin supplies ----

inline constexpr const wchar_t *mapLightPlugin = L"ResourceMenuLight.dll";
// True when that plugin has the file with this game name. The BSP of a map it changes only for an open by name, which
// gives the file system it was made on; for other requests that is null.
inline constexpr const char *mapLightServes = "ResourceMapLightServes";
using MapLightServes = bool (*)(const char *name, void *fileSystem);
// Asks that plugin; false when the game has not loaded it.
bool mapLightHas(const std::string &name, void *fileSystem);

// ---- Log and routes ----

void log(const std::string &message) noexcept;
// Writes the message only the first time.
void logOnce(const std::string &message) noexcept;
std::string hex(std::uint64_t value);

// 1 row per way the engine can ask for a file. `served` and `failed` count requests for names the plugin has.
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
void served(Route route, const std::string &name, const std::string &detail);
void failed(Route route, const std::string &name, const std::string &why);
void summary(const char *when);

// ---- Engine memory ----

// Engine memory can be freed by another thread at any time; a failed copy is an answer, not a fault.
bool guardedCopy(void *to, const void *from, std::size_t size) noexcept;
template <class T> std::optional<T> peek(std::uint64_t address)
{
    T value{};
    return address && guardedCopy(&value, reinterpret_cast<const void *>(address), sizeof(value))
               ? std::optional<T>(value)
               : std::nullopt;
}
std::string peekString(std::uint64_t address);

// ---- Files ----

struct File
{
    std::string name, origin;
    std::shared_ptr<const mod_packages::Mapping> mapped;
    std::shared_ptr<const Bytes> copied;
    const std::uint8_t *data = nullptr;
    std::uint64_t size = 0;
    std::int64_t time = 0;
    std::shared_ptr<const Bytes> head; // replaces the first bytes
};
// What a plugin gives. Functions that are not set do nothing.
struct Source
{
    // The file for a request. `why` is set when there is one that cannot be used. Without `bytes` only name, size and
    // time are filled, and nothing is mapped or copied.
    std::optional<File> (*lookup)(const char *request, bool bytes, std::string *why) = nullptr;
    void (*before)(void *fileSystem) = nullptr; // called before every open by name
    // A file that is only given to an open by name, asked before `lookup`.
    bool (*open)(void *fileSystem, const char *name, const char *pathID, File &out) noexcept = nullptr;
    // True when another plugin answers this open, so this one stays out of it.
    bool (*leave)(void *fileSystem, const File &file) = nullptr;
    // True when the VPK cache must not answer for this name.
    bool (*uncached)(const char *name) = nullptr;
};
// The answer of the source to a request that is not a read of the game's own copy.
bool hasFile(const char *request, File &out, bool bytes = false) noexcept;
// A file as the game opens it without this plugin.
std::optional<File> originalFile(void *fileSystem, const std::string &name, const char *pathID);
std::int64_t originalTime(void *fileSystem, const std::string &name);
// True while this thread reads the game's own copy, or this plugin gives nothing any more.
bool passing();
// The game name this thread's open is being answered with now; empty when none is.
std::string_view offered();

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

// ---- Start ----

// What the routes here need of the game.
inline const std::vector<mod_packages::Pattern> patterns = {
    {"open", "44 89 4C 24 20 4C 89 44 24 18 48 89 54 24 10 55 41 55"},
    {"read from VPK", "48 89 5C 24 08 57 48 81 EC C0 04 00 00"},
    {"open on disk", "48 89 5C 24 18 57 48 83 EC 50 41 80 38 72"},
    {"size per path", "4C 8B DC 4D 89 4B 20 55 56 41 56"},
    {"stat", "48 83 EC 58 48 8B C2 48 85 D2"},
    {"read from cache", "40 53 48 81 EC 30 01 00 00 80 3D ?? ?? ?? ?? 00"},
    {"file time", "48 89 74 24 20 48 89 54 24 10 55 41 56"},
    {"open async", "48 89 74 24 10 48 89 7C 24 18 41 56 48 83 EC 40 33 FF"},
};
extern std::map<std::string_view, std::uint64_t> at;      // pattern name to address in this process
extern std::vector<std::string> roots;                    // for mod_packages::candidates
extern std::int64_t startTime;

// Opens platform/<plugin>.log, keeps the plugin loaded and finds the patterns in the game. False: said in the log.
bool begin(const char *plugin, unsigned contract, const std::vector<mod_packages::Pattern> &more);
// The folders of the enabled mods. Nothing when mods are disabled on the command line.
std::vector<fs::path> enabledMods();
struct Hook
{
    const char *pattern;
    void **original;
    void *replacement;
};
// 1 transaction per route: a route that cannot be hooked leaves the others working, and says so.
void install(Route route, std::initializer_list<Hook> hooks);
template <class T> void *raw(T function)
{
    return reinterpret_cast<void *>(function);
}
template <class T> void **slot(T &original)
{
    return &reinterpret_cast<void *&>(original);
}
// Installs every route but KeyValues and folder listings. False when nothing can be given.
bool serve(const Source &source);
// The hooks stay: a file object of the plugin can still be open. From here on they only pass requests through.
void stop();
}
