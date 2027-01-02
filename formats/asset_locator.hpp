#pragma once
#include "foundation/map_parallel.hpp"
#include "foundation/core.hpp"
#include <functional>
#include <span>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include <stop_token>
#include <thread>
#include <limits>
#include <algorithm>
namespace rsr
{
struct LocatorIdentity
{
    fs::path package;
    std::string format;
    std::uint64_t size = 0;
    std::int64_t modified = 0;
};
struct LocatedAsset
{
    LocatorIdentity source;
    std::uint64_t guid = 0;
    std::string name, type;
    std::uint32_t version = 0;
};
struct LocatorLookup
{
    std::vector<LocatedAsset> candidates;
    bool ambiguous = false;
    std::size_t stale_packages = 0;
};
struct MissingAssetDependency
{
    std::uint64_t owner_guid = 0, guid = 0;
    std::string owner_name, name;
    LocatorLookup lookup;
};
struct LocatorScanOptions
{
    // Defaults: one reader per hardware thread, no package-count ceiling (callers may pass one).
    unsigned workers = map::map_available_cpus();
    std::uint64_t resident_budget = 0; // memory of all readers together, 0: what is free beside the reserve
    std::size_t max_packages = (std::numeric_limits<std::size_t>::max)();
    bool recursive = true;
    fs::path kept_tables; // folder of the package tables that all RUT programs share, empty: the one in the workspace
    // Optional concurrent handoff after indexing. Caller budgets retained images separately.
    std::function<void(Package &&, std::uint64_t)> retain;
    // For GUID-only discovery, a caller can defer unrelated patch chains.
    std::function<bool(const fs::path &, std::vector<std::uint64_t> &&)> defer_patch;
};
struct LocatorProgress
{
    std::size_t discovered = 0, completed = 0, indexed = 0, reused = 0, rejected = 0, assets = 0;
    std::size_t kept = 0; // of indexed and outdated: taken from what a RUT program kept of an earlier reading
    std::uint64_t resident = 0, peak_resident = 0;
    bool cancelled = false;
    fs::path current;
    std::vector<std::string> errors;
    // Patch files of a game that were made for another version of their package. The game cannot use them either.
    std::vector<std::string> outdated;
};
struct LocatorStats
{
    std::size_t packages = 0, assets = 0;
    std::uint64_t serialized_bytes = 0;
};
// True for a package of the game itself: it lies under the `paks` or `vpk` folder of a content folder that has the
// game's program in it or beside it. Packages of mods and projects lie in content folders without one.
bool base_game_package(const fs::path &package);
class AssetLocator
{
    struct Impl;
    std::shared_ptr<Impl> impl;
    void ensure() const; /* runs a deferred load_lazily() on first use */
  public:
    // Packages of an installed game answer only when they lie in 1 of these folders or in a folder that is scanned after
    // this call. The others stay in the cache, so that choosing their game again reads nothing.
    void answer_from(std::span<const fs::path> folders);
    // Optional caller budgets; the defaults impose none (the index holds what the packages declare).
    explicit AssetLocator(fs::path cache, std::uint64_t max_cache_bytes = (std::numeric_limits<std::uint64_t>::max)(),
                          std::size_t max_assets = (std::numeric_limits<std::size_t>::max)());
    // Cache records are untrusted bounded data. No game payloads are stored.
    void load();
    void save() const;
    // save() for callers that go on with the index in memory: returns why it was not saved, empty when it was. Show it.
    [[nodiscard]] std::string persist() const noexcept;
    void clear();
    void load_lazily(); // defers reading the cache until the index is first used
    void ensure_loaded() const; // reads a deferred cache now; throws when it could not be read
    // Retains only actual manifest facts, never owning Package/storage payloads.
    void index(std::span<const Package> loaded);
    // Synchronous cancellable operation; call from a background task. Progress
    // callbacks are serialized, but may run on reader workers. Input packages are
    // discarded immediately after indexing. Memory budget bounds estimated peak
    // reader reservations; oversized/unbounded patch chains are reported, not loaded.
    LocatorProgress scan(std::span<const fs::path> roots, const LocatorScanOptions &options = {},
                         std::stop_token stop = {}, std::function<void(const LocatorProgress &)> progress = {});
    // Only unchanged actual file identities participate; stale hits are excluded.
    std::vector<LocatorLookup> find_guids(std::span<const std::uint64_t> ids) const;
    // Candidates come in one order everywhere: packages of the game first, then those of mods and projects, by path.
    LocatorLookup find_guid(std::uint64_t guid) const;
    LocatorLookup find_name(std::string_view exact_name) const;
    // Every indexed copy of each name, in find_name's order, without building results: for walks over many names. Each
    // package is checked for changes once per call. `visit` gets the position in `exact_names`; it must not call the
    // locator.
    void each_holder(std::span<const std::string> exact_names,
                     const std::function<void(std::size_t name, const std::filesystem::path &package,
                                              std::string_view asset, std::string_view type)> &visit) const;
    /* Every distinct indexed asset name (normalized) ending in one of the suffixes, sorted. */
    std::vector<std::string> names_ending(std::span<const std::string_view> suffixes) const;
    /* Every distinct indexed asset name (normalized) whose asset type is `type`, sorted. For asset types whose
       names carry no shared suffix (efct, ...), where names_ending cannot select them. */
    std::vector<std::string> names_of_type(std::string_view type) const;
    std::vector<MissingAssetDependency> missing_dependencies(std::span<const Package> loaded) const;
    LocatorStats stats() const;
};
// The one index over a cache file in this process, read when first used: every user of the file shares it.
std::shared_ptr<AssetLocator> shared_asset_locator(const fs::path &cache);
// The installed asset index (resource-assets.cache beside the executable) shared by every module that resolves an
// asset name to its installed package. The first call starts reading it in the background and brings it up to date with
// the packages of the installed game, so nobody has to build it; null meanwhile, then the index, or null with why set
// when there is none. Its state is never destroyed, so the reader may still be running when the process ends.
std::shared_ptr<const AssetLocator> installed_asset_index(std::string *why = nullptr);
// The same index, waiting until it is up to date. Never on the UI thread.
std::shared_ptr<const AssetLocator> wait_installed_asset_index(std::string *why = nullptr);
// Looks for new and changed packages again, e.g. after the game folder changed. The index stays usable meanwhile.
void refresh_installed_asset_index();
fs::path installed_asset_index_file();
struct InstalledIndexStatus
{
    bool reading = false;
    std::size_t done = 0, total = 0, read = 0; // packages checked, found, and read because they are new or changed
    std::uint64_t version = 0;                 // counts the finished reads
    std::string failure, notice;               // why there is no index; what went wrong while it was made
};
InstalledIndexStatus installed_asset_index_status();
// Called on reader threads while the index is read and once when it is done.
void watch_installed_asset_index(std::function<void(const InstalledIndexStatus &)> watcher);
}
