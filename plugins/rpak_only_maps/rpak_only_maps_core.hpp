// The part of RPAK-Only Maps that does not need the game: which names a file request can mean, which WRAP assets the
// packages of the enabled mods hold on disk, and which of their names a folder listing shows.
// rpak_only_maps.cpp connects it to the engine.
#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace rpak_only_maps
{
namespace fs = std::filesystem;
using Log = std::function<void(const std::string &)>;

inline constexpr unsigned contract = 2; // 2 added sceneLights
inline constexpr std::uint32_t wrapType = 0x70617277; // "wrap"
inline constexpr std::uint32_t wrapVersion = 1, wrapHeaderSize = 16;
inline constexpr const char *requirementsFile = "resource_requirements.json";
inline constexpr const char *requirementsFormat = "resource-mod-requirements-v1";
inline constexpr std::string_view preloadFile = "preload.rson"; // the SDK's list of a mod's always-loaded packages

// The game-relative names a request can mean, most specific first. A relative request is 1 name. An absolute one
// below a root is the rest of its path and then each shorter tail, because the engine prefixes its search folders.
std::vector<std::string> candidates(std::string_view request, const std::vector<std::string> &roots);
// Lower case with forward slashes and without a slash at the end, as `candidates` compares roots.
std::string rootKey(const fs::path &root);
// True when the place on disk is that of the file with this game name. It is not when the engine opened the archive
// that holds the file.
bool isPlaceOf(std::string_view place, std::string_view name);
// '*' is any text and '?' any 1 character; neither crosses a folder.
bool wildcard(std::string_view pattern, std::string_view name);

// A package file kept mapped for reading. The view lives as long as an open file refers to it.
class Mapping
{
  public:
    explicit Mapping(const fs::path &path);
    ~Mapping();
    Mapping(const Mapping &) = delete;
    Mapping &operator=(const Mapping &) = delete;
    const std::uint8_t *data() const { return data_; }
    std::uint64_t size() const { return size_; }
    std::int64_t time() const { return time_; } // last write, seconds since 1970

  private:
    void *file_ = nullptr, *map_ = nullptr;
    const std::uint8_t *data_ = nullptr;
    std::uint64_t size_ = 0;
    std::int64_t time_ = 0;
};

// Where each WRAP asset's payload is in a package file: GUID to offset and size.
using Wraps = std::unordered_map<std::uint64_t, std::pair<std::uint64_t, std::uint64_t>>;
// The WRAP assets of 1 version 8 package. Throws with the reason when the file cannot be read this way (compressed,
// patched, damaged); such a package still serves its files while the engine has it loaded.
Wraps readWraps(const Mapping &pak);

struct Opened
{
    std::shared_ptr<const Mapping> pak; // keeps the bytes readable while the file is open
    const std::uint8_t *data = nullptr;
    std::uint64_t size = 0;
};
// 1 package file a mod names. It is mapped only while one of its files is open, so RUT can replace it in between;
// a replaced file is read again on the next open.
class PakOnDisk
{
  public:
    PakOnDisk(fs::path path, bool always, std::string scope);
    const fs::path &path() const { return path_; }
    const std::string &name() const { return name_; } // file name, lower case
    // The mod's own preload list names it: its files are served at any time. Otherwise they belong to a level, and
    // are served only while the engine has the package `scope` loaded: the one the mod names in "with", else this one.
    bool always() const { return always_; }
    const std::string &scope() const { return scope_; } // file name, lower case
    std::int64_t time() const;
    bool has(std::uint64_t guid) const;
    std::optional<std::uint64_t> sizeOf(std::uint64_t guid) const;
    std::size_t count() const;
    std::vector<std::uint64_t> guids() const;
    // Throws with the reason when the package can no longer be read.
    std::optional<Opened> open(std::uint64_t guid) const;

  private:
    fs::path path_;
    std::string name_, scope_;
    bool always_;
    mutable std::mutex mutex_;
    mutable std::weak_ptr<const Mapping> live_;
    mutable Wraps wraps_;
    mutable std::uint64_t size_ = 0;
    mutable std::int64_t time_ = 0;
};
struct DiskFile
{
    std::shared_ptr<const PakOnDisk> pak;
    std::uint64_t guid = 0;
};

struct Listed
{
    std::string folder, file; // game name split at the last slash, lower case
    std::string shown;        // the file name as the mod wrote it
};
// A lit scene (formats/scene_light_merge.hpp) that a mod wants in every map: a "sceneLights" row with the package and
// the folder its files have there. They are never served by name.
struct SceneLight
{
    std::shared_ptr<const PakOnDisk> pak;
    std::string folder; // game name
};
// Everything the packages named by the enabled mods supply without the engine having loaded them.
struct Store
{
    std::unordered_map<std::uint64_t, DiskFile> files;
    std::unordered_map<std::uint64_t, std::string> known; // GUID to name, for the log
    std::vector<Listed> names;
    std::vector<SceneLight> lights;
    std::size_t mods = 0, paks = 0;

    const DiskFile *find(std::string_view gameName) const;
    bool scoped = false; // at least 1 package is served only while the engine has a package loaded
    // The listed names a wildcard request matches, when their file is really there.
    std::vector<std::string> list(std::string_view wildcardRequest) const;
};
// Reads resource_requirements.json of every mod folder in `mods` (folder of the mod, as the SDK has it enabled).
Store readStore(const std::vector<fs::path> &mods, const Log &log);

struct Pattern
{
    const char *name, *bytes;
};
// Everything rpak_only_maps.cpp looks for in the game, so the tests can check it against a game file. ?? is any byte.
extern const std::vector<Pattern> patterns;
}
