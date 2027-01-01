#pragma once
#include "foundation/core.hpp"
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>
namespace rsr::map
{
// The native plugin that answers the game's file requests from WRAP assets of loaded RPAKs (plugins/rpak_only_maps). A mod
// that keeps its files in RPAKs instead of VPKs works only with it.
struct RpakOnlyMapsPlugin
{
    static constexpr const char *label = "RPAK-Only Maps"; // as in its plugin.json
    static constexpr const char *file = "ResourceRpakOnlyMaps.dll";
    static constexpr unsigned contract = 1;
};
// Where the files a map mod needs by name are stored. rpak is a choice of the user, and only for a game that loads the
// plugin.
enum class MapFileStore
{
    vpk,
    rpak
};
struct PluginState
{
    std::filesystem::path game; // empty: no game RUT knows was found
    bool loads = false;
    std::string problem; // why it does not load
};
// The DLLs that come with RUT and have this plugin inside (plugins/<name>/plugin.json with "parts").
struct PluginPack
{
    std::string file;
    bool on; // the plugin runs in it without a line in plugin_parts.txt
};
std::vector<PluginPack> packs_with(std::string_view plugin_file);
// The game that holds `inside` (the game folder itself or any folder in it) and whether it loads the plugin. Same rules
// as RePlug (modules/ReDeploy/scripts/universal_replug.py Layout), from the same game profiles.
PluginState plugin_state(const std::filesystem::path &inside, std::string_view plugin_file);
// Why `what` does not work with that game: 1 sentence with the way to fix it. Empty when the plugin loads.
std::string plugin_problem(std::string_view what, std::string_view plugin_file, const PluginState &);
// The engine tests for and mounts <map>'s VPK directory by name. Without a VPK on disk the plugin answers from these
// files, an empty directory per context, in a package that preload.rson keeps loaded.
std::string map_presence_pak_name(std::string_view map);
std::vector<std::string> map_presence_routes(std::string_view map);
Bytes map_presence_pak(std::string_view map, std::uint64_t created);
// The package with the files the plugin serves for <map>. The game never loads it: the plugin reads it from disk while
// the game has the map's level package loaded.
std::string map_files_pak_name(std::string_view map);
// A VPK directory without entries, the smallest one the engine mounts.
std::span<const std::uint8_t> empty_vpk_directory();
// resource_requirements.json: the plugins a mod needs, and the files its packages carry for them. A WRAP asset holds
// only the hash of its path, so this is the only list of the names.
inline constexpr const char *mod_requirements_file = "resource_requirements.json";
struct ModRpakContents
{
    std::string pak; // file name
    std::vector<std::string> paths;
    // The package whose presence in the game makes these files available; empty: this one.
    std::string with;
};
std::string mod_requirements_json(std::span<const ModRpakContents>);
std::string map_mod_plugin_requirement_json();
// Reads the file back; empty when the mod has none. Throws when it is there and cannot be understood.
struct ModRequirements
{
    struct Plugin
    {
        std::string file;
        unsigned contract = 0;
    };
    std::vector<Plugin> plugins;
    std::vector<ModRpakContents> files;
};
ModRequirements read_mod_requirements(const std::filesystem::path &mod);
// What stops an installed mod from working: 1 line per plugin it needs that its game does not load. Empty when fine.
std::vector<std::string> missing_mod_plugins(const std::filesystem::path &mod);
}
