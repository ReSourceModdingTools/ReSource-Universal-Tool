#pragma once
#include "formats/map_bsp.hpp"
#include <atomic>
#include <map>
namespace rsr::map
{
std::string read_map_match_script(const std::filesystem::path &path);
// Mod-relative folders the packager writes beside the profile layout (map_naming.hpp): mods root and script folder.
struct RespawnModLayout
{
    static constexpr const char *mods = "mods/";
    static constexpr const char *vscripts = "scripts/vscripts/";
};
struct MapModPackageOptions
{
    std::filesystem::path candidate_directory, destination_parent, particle_residency_contract, source_analysis_profile;
    std::string mod_folder, map_name, map_version;
    std::string mod_name, mod_author, mod_description; // mod.vdf text; empty uses the defaults
    std::vector<std::filesystem::path> curated_assets;
    const std::atomic_bool *cancel{};
    std::string match_script;
    bool archive_map{};
};
struct MapModPackageResult
{
    bool published{}, engine_ready{};
    std::filesystem::path output_directory, retained_staging, backup_directory;
    std::string receipt_json;
    std::vector<std::string> warnings;
    std::size_t files{}, rpaks{};
    std::uint64_t copied_bytes{};
};
// Original bounded Windows assembly/publication. Never launches packers/game,
// and never deletes staging/backups recursively. The only game assets it looks up are the named textures the map
// entities use (light_environment cloudmask), which retail maps ship in their own map VPK: a missing one is copied
// from an installed game, and packaging fails when no install has it. A map with cubemap samples and no captured
// cubemap gets one in its sky colour.
bool package_map_mod(const MapModPackageOptions &, MapModPackageResult &, std::string &error);
// Args: --candidate DIR --parent DIR --folder NAME --map mp_NAME --version V
//       [--vpk 0|1] [--asset RPAK_OR_STARPAK]... [--particle-contract JSON]. Returns 0 success, 2 rejected/error.
int run_map_mod_package(std::span<const std::string> args);
// The native streaming loader opens declared stream files with CreateFileA relative to the game root.
// `supplied` maps the lower-case file name of every STARPAK shipped in a mod to its installed game-root-relative
// path. Returns the declared paths of this RPAK8 that name a supplied STARPAK but do not resolve to it.
std::vector<std::string> unresolved_mod_stream_paths(std::span<const std::uint8_t> rpak,
                                                     const std::map<std::string, std::string> &supplied);
// Rewrites exactly those declared paths to the installed path; other entries are kept as declared.
std::vector<std::uint8_t> bind_mod_stream_paths(std::span<const std::uint8_t> rpak,
                                                const std::map<std::string, std::string> &supplied);
void test_map_mod_package();
}
