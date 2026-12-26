#pragma once
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>
namespace rsr::map
{
struct MapModVpkConvertResult
{
    bool resource_mod{}; // the folder holds the receipt of a map mod RUT built
    bool converted{};    // false after a dry run, a failure, or when there was nothing to do
    bool already{};      // the receipt lists no VPK
    std::string map;
    std::filesystem::path files_pak, backup_directory; // backup_directory: where the replaced files are now
    std::size_t members{};                             // files moved from the VPKs into the files pak
    std::size_t loose_copies{};                        // of those, files the mod also shipped loose; the loose copies are taken out too
    std::size_t vpk_files{};                           // files taken out of the VPK folder
    std::uint64_t member_bytes{};
    std::vector<std::string> warnings;
};
// Moves the files in the map VPKs of an installed RUT map mod into an RPAK, as WRAP assets that the native plugin
// serves by name, and takes the VPKs and loose copies of the same files out of the mod. The mod also gets the package that stands in for its VPK
// directories, listed in preload.rson, and the list of plugins it needs. The mod is recognised by its receipt only.
// Every packed file is read back and compared before anything is replaced. The earlier state is kept, complete, in the
// backup folder rebuilds use; a failure puts it back. A file that no longer matches its receipt is never replaced.
// dry_run makes the same checks and writes nothing.
bool convert_map_mod_vpks(const std::filesystem::path &mod, MapModVpkConvertResult &out, std::string &error,
                          bool dry_run = false);
// Args: --mod DIR or --mods DIR (every RUT map mod directly under it), [--dry-run]. JSON summary on stdout.
// Returns 0 success, 2 error; with --mods the other mods are still converted when 1 fails.
int run_map_mod_vpk_convert(std::span<const std::string> args);
struct MapModRepairResult
{
    bool resource_mod{}, repaired{}, already{}; // as above; already: the mod needs no repair
    std::string map;
    std::vector<std::string> map_paks;   // packages that loaded on every map and now load with the map
    std::vector<std::string> model_paks; // packages with models whose data was read past their memory
    std::filesystem::path backup_directory;
    std::vector<std::string> warnings;
};
// Brings a map mod an earlier RUT built to what the packager writes today: a package the mod does not declare for every
// map leaves preload.rson for the map's own list, and a model package gets the room the game needs (map_pak_lists.hpp and
// rpak_resident_models.hpp have the reasons). Other lines of both lists stay as they are. Backup, failure, dry_run and the
// recognition of mods work as for the conversion. The receipt does not know a package that was added to the mod later, so it
// stays on every map with a warning; `map_paks` declares such packages as needed by the mod's map only.
bool repair_map_mod(const std::filesystem::path &mod, MapModRepairResult &out, std::string &error, bool dry_run = false,
                    const std::vector<std::string> &map_paks = {});
// The arguments and return values of run_map_mod_vpk_convert, and [--map-pak NAME]... with --mod.
int run_map_mod_repair(std::span<const std::string> args);
void test_map_mod_vpk_convert();
}
