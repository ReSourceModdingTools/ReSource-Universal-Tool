#pragma once
#include <array>
#include <cstdint>
#include <filesystem>
#include <string_view>
#include <string>
#include <vector>
namespace rsr::map
{
std::filesystem::path normalize_game_install(std::filesystem::path root);
// The packages (names without .rpak, sorted) that the modules of an installed game load by themselves beside those its
// program names: each SDK build adds its own. Read from the files of the game, and again when they change.
std::vector<std::string> game_module_paks(const std::filesystem::path &game);
std::filesystem::path environment_game_folder();
// The folders the user chose for the source games (foundation/source_games.hpp), as the settings file has them now.
std::vector<std::filesystem::path> chosen_source_folders();
// False for a path in a folder that was chosen for a source game, unless RUT finds that game as installed by itself:
// chosen folders are only read, so no program or library in them is ever loaded.
bool may_run_code_from(const std::filesystem::path &path);
// The same folder for code that asks every frame: the settings are read again only after their file changed.
std::filesystem::path watched_game_folder();
std::string game_folder_missing_text(); // what to tell the user when there is none
// Respawn map VPK naming (R5): <language><context>_<map>.bsp.pak000_dir.vpk holds the directory tree and
// <context>_<map>.bsp.pak000_<NNN>.vpk the data archives. Map directories ship under the base language only;
// the client and server contexts carry the same members. Readers derive language/context from the files present.
struct RespawnMapVpkNaming
{
    static constexpr std::string_view base_language = "english", part_marker = ".bsp.pak000_", dir_part = "dir",
                                      extension = ".vpk";
    static constexpr std::array<std::string_view, 2> contexts{"client", "server"};
    // Directory header: VPK signature and the Respawn version word (major 2, minor 3) that formats/vpk.cpp reads.
    static constexpr std::uint32_t dir_signature = 0x55aa1234, dir_version = 0x00030002;
    static std::string dir_name(std::string_view context, std::string_view map)
    {
        return std::string(base_language) + std::string(context) + "_" + std::string(map) + std::string(part_marker) +
               std::string(dir_part) + std::string(extension);
    }
    static std::string archive_name(std::string_view context, std::string_view map, unsigned index)
    {
        auto n = std::to_string(index);
        if (n.size() < 3)
            n.insert(0, 3 - n.size(), '0');
        return std::string(context) + "_" + std::string(map) + std::string(part_marker) + n + std::string(extension);
    }
};
// A retail map VPK set: its directory VPK and the map name it carries.
struct RetailMapVpk
{
    std::filesystem::path dir_vpk;
    std::string map;
};
// True for any *.vpk path (dir or data archive).
bool is_map_vpk_path(const std::filesystem::path &path);
// Maps a dir VPK or a data archive of the set to the set's directory VPK (found among the files beside it) and map
// name.
bool resolve_retail_map_vpk(const std::filesystem::path &path, RetailMapVpk &out, std::string &error);
// <RUT root>/cache/map-vpk/<map>/maps/<map>.bsp, whether or not it exists.
std::filesystem::path retail_map_vpk_cached_bsp(const RetailMapVpk &vpk);
// Unpacks into the cache unless the cached .bsp already exists; blocks.
bool extract_retail_map_vpk(const RetailMapVpk &vpk, std::filesystem::path &bsp, std::string &error);
// Map directory VPKs (sets whose tree holds maps/<map>.bsp) under <gamePaks>/vpk, sorted by map name.
std::vector<RetailMapVpk> list_retail_apex_maps(std::string &error);
std::vector<RetailMapVpk> list_retail_apex_maps_at(const std::filesystem::path &root, std::string &error);
// A named texture (materials/<name>.vtf) of an installed game, copied to <RUT root>/cache/map-textures/<sha256>.vtf.
struct InstalledVpkTexture
{
    std::filesystem::path file, origin; // the cached copy; the VPK or loose file it was read from
};
// Stores generated map data at <RUT root>/cache/<folder>/<sha256><extension> and returns its path; throws when it cannot
// be written.
std::filesystem::path cache_map_file(const std::vector<std::uint8_t> &bytes, std::string_view folder,
                                     std::string_view extension);
// Stores a VTF at that content-addressed place and returns its path; throws when it cannot be written.
std::filesystem::path cache_map_texture(const std::vector<std::uint8_t> &vtf);
// A game reads a named texture that no loaded RPAK holds as materials/<name>.vtf from its mounted VPKs. Retail maps
// carry such textures (cloud masks) in their own map VPK only, so another map has to ship its own copy. Looks in each
// of `installs` that exists, then in the game folder set in RUT, then in every game install RUT discovers: the VPKs,
// then loose files, then the mods of each. `excluded_mod` is skipped. The first valid 2D VTF is used.
bool resolve_installed_vpk_texture(std::string_view name, const std::vector<std::filesystem::path> &installs,
                                   const std::filesystem::path &excluded_mod, InstalledVpkTexture &out,
                                   std::string &error);
// A named material (materials/<name>.vmt) with the materials it includes and the textures it names, each looked for as
// resolve_installed_vpk_texture does.
struct InstalledVpkMaterial
{
    struct File
    {
        std::string route; // materials/...
        std::filesystem::path file, origin;
    };
    std::vector<File> files;          // the material first
    std::vector<std::string> missing; // files it names that no installed game holds, with the reason
};
bool resolve_installed_vpk_material(std::string_view name, const std::vector<std::filesystem::path> &installs,
                                    const std::filesystem::path &excluded_mod, InstalledVpkMaterial &out,
                                    std::string &error);
// A plain white sprite material and its texture under that name, for a sprite no installed game holds.
InstalledVpkMaterial placeholder_sprite_material(std::string_view name);
// Writes <bsp>.assets.json (if absent) listing the game rpaks an Apex Season 3 map's
// materials/models live in: <gamePaks>/paks/Win64/<map>.rpak plus the shared
// common packages, with any (NN) patch variants, so ReBuild's asset preview
// loads them on open. Returns false (error set) only on write failure.
bool ensure_apex_map_asset_sidecar(const std::filesystem::path &bsp, std::string &error);
}
