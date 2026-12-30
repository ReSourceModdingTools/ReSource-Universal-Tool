// The part of RPAK-Only Maps that does not need the game: which files the packages of the enabled mods hold on disk,
// and which of their names a folder listing shows. rpak_only_maps.cpp connects it to the engine.
#pragma once
#include "foundation/mod_packages.hpp"

namespace rpak_only_maps
{
using namespace mod_packages;

inline constexpr const char *pluginFile = "ResourceRpakOnlyMaps.dll";
inline constexpr unsigned contract = 3; // 2 added sceneLights, 3 gave them to the Menu Light plugin

struct DiskFile
{
    std::shared_ptr<const PakOnDisk> pak;
    std::uint64_t guid = 0;
};

struct Listed
{
    std::string folder, file; // game name split at the last slash, lower case
    std::string shown;        // the file name as the mod wrote it
};
// Everything the packages named by the enabled mods supply without the engine having loaded them.
struct Store
{
    std::unordered_map<std::uint64_t, DiskFile> files;
    std::unordered_map<std::uint64_t, std::string> known; // GUID to name, for the log
    std::vector<Listed> names;
    std::size_t mods = 0, paks = 0;

    const DiskFile *find(std::string_view gameName) const;
    bool scoped = false; // at least 1 package is served only while the engine has a package loaded
    // The listed names a wildcard request matches, when their file is really there.
    std::vector<std::string> list(std::string_view wildcardRequest) const;
};
// Reads resource_requirements.json of every mod folder in `mods` (folder of the mod, as the SDK has it enabled).
Store readStore(const std::vector<fs::path> &mods, const Log &log);

// What rpak_only_maps.cpp looks for in the game besides engine_files::patterns, so the tests can check it.
extern const std::vector<Pattern> patterns;
}
