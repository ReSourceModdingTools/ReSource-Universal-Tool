#pragma once
#include "formats/map_asset_isolation.hpp"
namespace rsr::map
{
struct NativePackageReplacement
{
    std::uint64_t existing_guid{};
    std::size_t provider_package{};
    std::uint64_t provider_guid{};
};
// Package0 is the validated existing isolated native package. Explicit providers
// may replace only MATL15 assets and add their typed shader closure. All existing
// private identities/owned allocations and streams retain their byte semantics.
bool revise_native_package(std::span<const Package>, const MapAssetIsolationResult &,
                           std::span<const NativePackageReplacement>, const MapAssetIsolationOptions &,
                           MapAssetIsolationResult &, std::string &error);
int run_native_package_revision_cli(std::span<const std::string>);
}
