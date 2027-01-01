// The packages (RPAKs) that enabled mods name in resource_requirements.json, read from disk, and the game names a file
// request can mean. Shared by the plugins that give the game files out of packages. Nothing here needs the game.
#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>
#include "vendor/rapidjson/document.h"

namespace mod_packages
{
namespace fs = std::filesystem;
using Log = std::function<void(const std::string &)>;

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

// 1 row of the list a plugin reads from a mod's requirements, with the package it names.
struct Row
{
    const fs::path &file; // the requirements file, for messages
    const rapidjson::Value &json;
    std::shared_ptr<const PakOnDisk> pak;
};
// Calls `use` for every row of the list `key` in the requirements of every mod folder in `mods` whose package can be
// read. Says in the log when a mod asks for a newer contract of the plugin `plugin` than `contract`. Returns the number
// of mods with requirements.
struct Pattern
{
    const char *name, *bytes; // ?? is any byte
};
std::size_t readRows(const std::vector<fs::path> &mods, std::string_view plugin, unsigned contract, const char *key,
                     const Log &log, const std::function<void(const Row &)> &use);
// The texts of the list `key` in the requirements of every mod folder in `mods`, in small letters.
std::set<std::string> readWords(const std::vector<fs::path> &mods, const char *key, const Log &log);
}
