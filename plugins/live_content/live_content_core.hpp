// The part of Live Content that does not need the game: which loose files a mod supplies, which package each of
// them becomes, and whether the engine can take that package. live_content.cpp connects it to the engine.
#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace live
{
namespace fs = std::filesystem;
using Log = std::function<void(const std::string &)>;

std::string lower(std::string_view text);
// UTF-8 of a path, with forward slashes.
std::string text(const fs::path &path);
// The key of a game file: lower case, forward slashes, no //PATHID/ in front.
std::string gameName(std::string_view name);
// '*' stands for any text, folders included.
bool matches(std::string_view pattern, std::string_view name);

// The direct values of the object `header` of a KeyValues file; nested objects are left out.
std::map<std::string, std::string> readVdf(const fs::path &path, std::string_view header);

// 1 row of live_content.json: the files in `folder` with 1 of the extensions `sources` are assets of `type`.
struct TypeRule
{
    std::string type, folder, asset;
    std::vector<std::string> sources;
};
struct Config
{
    std::string packer, cache;
    std::vector<std::string> roots, managed;
    std::vector<TypeRule> types;
    bool isManaged(std::string_view name) const;
};
Config readConfig(const fs::path &path);

struct FileState
{
    std::uint64_t size = 0;
    std::int64_t time = 0;
    std::string path; // relative to the root, as written on disk
    bool operator==(const FileState &) const = default;
};
struct Root
{
    std::string id;
    fs::path path;
    std::map<std::string, FileState> files; // by gameName
    bool mod = false; // the SDK also looks for files in it
};
// The enabled mods in the SDK's order, then the extra roots of the configuration.
std::vector<Root> findRoots(const fs::path &game, const Config &config, const Log &log);
void scan(Root &root, const Log &log);

struct LooseAsset
{
    std::string key;     // gameName without the extension
    std::string type;    // empty for a finished package
    std::string path;    // the asset path its GUID is made from
    std::string source;  // gameName of the source file; empty when only a sidecar describes the asset
    std::string sidecar; // gameName of the .asset.json file, when there is one
    bool package = false;
    bool operator==(const LooseAsset &) const = default;
};
std::vector<LooseAsset> findAssets(const Config &config, const Root &root, const Log &log);
// The assets that have to be made again after `changed` (gameNames) was written, added or removed.
std::vector<LooseAsset> affected(const std::vector<LooseAsset> &assets, const Root &root,
                                 const std::set<std::string> &changed);

struct PakAsset
{
    std::uint64_t guid = 0;
    std::uint32_t type = 0, version = 0;
    std::vector<std::uint64_t> uses;
};
struct PakInfo
{
    std::uint64_t created = 0;
    std::uint16_t flags = 0;
    std::vector<PakAsset> assets;
    std::vector<std::string> streams; // files the engine must find, or it stops the game
    std::size_t checksums = 0; // datatables that were given one
    bool compressed() const;
    bool needsModule() const;
};
// Reads a version 8 package. With `complete`, also writes the checksum a packed datatable lacks: server and client
// compare it, so it depends on nothing but the columns and rows.
PakInfo readPak(const fs::path &path, bool complete);
void setCreated(const fs::path &path, std::uint64_t created);
std::string fourcc(std::uint32_t type);

// What the engine says about an asset type at run time.
struct EngineType
{
    bool registered = false;
    std::uint32_t version = 0;
    bool loads = false, replaces = false; // it has a load callback, a replace callback
    bool swapsLive() const { return replaces || !loads; }
};
struct Problem
{
    enum class Kind
    {
        type,    // the engine cannot take this asset
        missing, // something it uses is not loaded
        later    // only safe when nothing uses the old copy
    };
    std::uint64_t guid = 0;
    Kind kind = Kind::type;
    std::string why;
};
struct Plan
{
    std::vector<std::size_t> order;                       // packages, each after what it uses
    std::vector<std::vector<Problem>> problems;           // per package; such a package is not in `order`
};
using TypeOf = std::function<EngineType(std::uint32_t)>;
using IsLive = std::function<bool(std::uint64_t)>;
Plan plan(const std::vector<const PakInfo *> &paks, const TypeOf &typeOf, const IsLive &isLive, bool nothingInUse);

struct Staged
{
    std::string root;
    fs::path path;
    PakInfo info;
    std::vector<LooseAsset> assets;
    bool package = false;
};
// Turns loose assets into packages the engine can load, and keeps them for the next start.
class Stager
{
  public:
    // `streams` is the cache folder as the engine opens stream files, relative to the game.
    Stager(Config config, fs::path packer, fs::path cache, std::string streams, Log log);
    std::vector<Staged> stage(const Root &root, const std::vector<LooseAsset> &assets, bool edit);
    // The assets of `staged` that hold these GUIDs.
    std::vector<LooseAsset> owners(const Root &root, const Staged &staged, const std::set<std::uint64_t> &guids);
    // Deletes the packages of earlier starts that are not in `used`.
    void clean(const std::set<fs::path> &used) const;

  private:
    struct Run
    {
        bool ok = false;
        std::string output;
    };
    Run run(const std::vector<std::wstring> &arguments) const;
    Run pack(const Root &root, const std::vector<LooseAsset> &assets, const fs::path &to) const;
    std::vector<LooseAsset> packable(const Root &root, const std::vector<LooseAsset> &assets, const fs::path &to) const;
    std::optional<Staged> stagePackage(const Root &root, const LooseAsset &asset) const;
    std::string keyOf(const Root &root, const std::vector<LooseAsset> &assets, bool all) const;

    Config config_;
    fs::path packer_, cache_, work_; // `work_` is of this process: a server and a client can share the cache
    std::string streams_;
    std::filesystem::file_time_type started_ = std::filesystem::file_time_type::clock::now();
    Log log_;
};
std::uint64_t now();

// Instructions of the game, looked up in its file: detours of the SDK have already changed the start of some
// functions in memory. -1 is any byte.
class Code
{
  public:
    explicit Code(const fs::path &executable);
    // The address relative to the image; nothing unless there is exactly 1 match.
    std::optional<std::uint32_t> find(std::string_view pattern) const;

  private:
    struct Section
    {
        std::uint32_t address = 0;
        std::vector<std::uint8_t> bytes;
    };
    std::vector<Section> sections_;
};
struct Pattern
{
    const char *name, *bytes;
};
// Everything live_content.cpp looks for, so the tests can check it against a game file.
extern const std::vector<Pattern> patterns;
}
