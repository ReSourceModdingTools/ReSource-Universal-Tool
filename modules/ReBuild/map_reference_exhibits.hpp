#pragma once
// Every exhibit of the reference map, gathered from the areas that build them. UI thread only.
#include "modules/ReBuild/map_reference_exhibit.hpp"

#include "formats/asset_locator.hpp"
#include "foundation/core.hpp"
#include "formats/map_asset_isolation_pipeline.hpp"
#include <future>
#include <map>
#include <mutex>
#include <unordered_map>

namespace rsr::map
{
// Game packages opened (metadata only) by the searches that run while the reference map fills in. They look through the
// same packages side by side: each package is read once, by the first that asks, and stays open until the last search
// that holds this set ends. Any thread.
class ReferencePackages
{
    std::mutex mutex_;
    std::map<std::filesystem::path, std::shared_future<std::shared_ptr<const std::vector<Package>>>> open_;
    std::unordered_map<std::uint64_t, std::vector<std::filesystem::path>> holders_;
    DocumentProvidersHold providers_; // the searches and the checks after them complete the same provider packages

  public:
    static std::shared_ptr<ReferencePackages> shared();
    // The package alone in a vector, as the readers take it. Waits when another search is reading it; throws what the
    // read threw.
    std::shared_ptr<const std::vector<Package>> open(const std::filesystem::path &path);
    // The game's own packages that hold an asset, in the index's order; looked up once per asset.
    std::vector<std::filesystem::path> holders(const AssetLocator &index, std::uint64_t guid);
};
// Whether a package is the installed game's own: a map cannot count on a mod, and mods hold copies made for other maps.
// The game folder is read when a new set of searches starts, not per package. Any thread.
bool reference_game_package(const std::filesystem::path &package);
// The name on a texture panel whose method no material of the installed game has. No package holds it.
std::string_view reference_absent_material();
// Starts a new run of every area. `wall_material` names the solid material structures are built from; it is asked
// when an exhibit is authored.
std::vector<ReferenceExhibit> reference_exhibits(std::function<std::string()> wall_material);
// Runs every area's own check on the authored document; failures: 1 line per fault.
bool check_reference_exhibits(const Document &document, std::vector<std::string> &failures);
} // namespace rsr::map
