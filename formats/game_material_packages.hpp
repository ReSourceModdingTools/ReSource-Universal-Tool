#pragma once
#include "foundation/core.hpp"
#include <functional>
#include <stop_token>
namespace rsr
{
// Same-installation TF2 companions only. Latest native patch family wins;
// retaining both a base package and its reconstructed patch duplicates GUIDs.
std::vector<fs::path> discover_vpk_material_packages(std::span<const fs::path> sources);
class AssetLocator;
// reference_cache: optional file caching each VPK's model material references (keyed by VPK size and timestamp).
// stop: cancels the recovery (installed-package scan and dependency rounds) by throwing rsr::Error at the
// next checkpoint.
// Returns why the updated asset index could not be saved (AssetLocator::persist), empty when it was.
[[nodiscard]] std::string recover_model_material_packages(
    std::vector<Package> &loaded, AssetLocator &,
    std::function<void(std::size_t, std::size_t, std::string_view)> progress = {},
    const fs::path &reference_cache = {}, std::stop_token stop = {});
void remove_shadowed_material_packages(std::vector<Package> &loaded, std::span<const fs::path> sources);
}
