#pragma once
#include "formats/map_bsp.hpp"
#include "foundation/map_mod_rpak_only.hpp"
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
    std::vector<std::filesystem::path> curated_assets;    // packages and stream files only this map needs
    std::vector<std::filesystem::path> every_map_assets;  // the same for what every map needs while the mod is on
    const std::atomic_bool *cancel{};
    std::string match_script;
    bool archive_map{};
    MapFileStore file_store = MapFileStore::vpk;
    // The game an rpak mod is for, when destination_parent is not inside it; empty uses the saved game folder.
    std::filesystem::path game_folder;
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
// The file that marks a mod folder as a map mod RUT built, and lists its files.
struct MapModReceipt
{
    static constexpr const char *file = "ReSourceMapMod.json", *schema = "resource-map-mod-v1";
    // The packages of the mod that every map needs. The others load with the map. A receipt without this field is of
    // a mod that has all its packages loaded on every map.
    static constexpr const char *every_map_paks = "every_map_paks";
};
// Where earlier versions of the mods in a folder are kept, and a new unused folder in it. Neither is created.
std::filesystem::path map_mod_backup_root(const std::filesystem::path &mods_parent);
std::filesystem::path next_map_mod_backup(const std::filesystem::path &mods_parent);
// Whether the game a mod is for loads the RPAK-Only Maps plugin: the game that holds mods_parent, else game_folder, else the
// saved game folder. MapFileStore::rpak is refused without it.
PluginState map_mod_file_plugin(const std::filesystem::path &mods_parent, const std::filesystem::path &game_folder);
bool package_map_mod(const MapModPackageOptions &, MapModPackageResult &, std::string &error);
// Args: --candidate DIR --parent DIR --folder NAME --map mp_NAME --version V
//       [--vpk 0|1] [--files vpk|rpak] [--game-folder DIR] [--asset RPAK_OR_STARPAK]...
//       [--every-map-asset RPAK_OR_STARPAK]... [--particle-contract JSON]. Returns 0 success, 2 rejected/error.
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
