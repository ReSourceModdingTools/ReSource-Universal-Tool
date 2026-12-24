#pragma once
#include "foundation/map_mod_rpak_only.hpp"
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>
namespace rsr
{
// Native file or folder picker on the main window; empty when cancelled.
std::vector<std::filesystem::path> map_choose_paths(bool folder, bool multiple, const wchar_t *title,
                                                    const wchar_t *filter_name = nullptr,
                                                    const wchar_t *filter = nullptr);
// Game mod options used when a map build also makes a mod.
struct MapModPackageSettings
{
    bool archive_map = true;
    map::MapFileStore file_store = map::MapFileStore::vpk;
    std::string version = "0.1.0";
    std::string name, author, description; // empty uses the defaults
    std::vector<std::filesystem::path> packages; // extra RPAK/STARPAK files
    std::filesystem::path contract;              // optional particle residency contract
};
struct MapModPackageStatus
{
    bool busy{}, has_result{}, succeeded{};
    std::string error;
    std::filesystem::path output;
    std::vector<std::string> log;
};
MapModPackageSettings &map_mod_package_settings();
// The published map the next mod is made from; the mod goes next to it.
void set_map_mod_package_candidate(const std::filesystem::path &, std::string_view map_name);
// Why a mod written into this folder cannot keep its map files in RPAKs; empty when it can. Reads files.
std::string map_mod_rpak_problem(const std::filesystem::path &mods_parent);
bool start_map_mod_package();
MapModPackageStatus map_mod_package_status();
void cancel_map_mod_package();
bool map_mod_package_running();
void shutdown_map_mod_package_panel();
}
