#pragma once
// Assets of a finished package, or of a whole chain, replaced, added and taken out, for every asset type. RePackage.exe
// -edit changes the package; the chain, its STARPAKs and the saved copy are those of formats/rpak_chain.
#include "formats/rpak_chain.hpp"
#include <functional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace rsr
{
struct PackagePut
{
    fs::path package;
    // The GUID in that package and the one the asset gets. None: every asset under its own GUID.
    std::vector<std::pair<std::uint64_t, std::uint64_t>> assets;
};
struct PackageChange
{
    fs::path package;
    std::vector<PackagePut> put; // an asset that is there already is replaced
    std::vector<std::uint64_t> take;
};
struct EditedPackage
{
    RpakChain base, result;
    std::vector<RpakChain> sources;    // the packages of the assets that were put in, without their images
    std::vector<fs::path> new_streams; // STARPAKs that base does not name
};
// Packs a build.json into the output folder it names. packer as in edit_package; throws the reason when it fails.
void pack_manifest(const fs::path &manifest, fs::path packer = {});
// packer: RePackage.exe; empty: the one that comes with RUT. Nothing is written beside the packages.
EditedPackage edit_package(const PackageChange &change, fs::path packer = {});

// The whole package with its STARPAKs in a new folder below `folder`.
fs::path save_package_copy(const EditedPackage &edited, const fs::path &folder);
// In place of the opened file. Returns the backup. A package of the game itself is refused.
fs::path overwrite_package(const EditedPackage &edited);

// The game finds the newest patch of a package in 1 catalogue (Ptch). A mod brings its own under the same GUID, with
// the entries of the game, and names it in preload.rson.
struct SavedPatch
{
    fs::path file, catalogue;
    std::vector<fs::path> streams;
    bool listed = false; // preload.rson names the catalogue
};
// Only the next file of the chain, in the package folder of a mod. The files before it stay as they are.
SavedPatch save_next_patch(const EditedPackage &edited, const fs::path &folder, fs::path packer = {});
// The game reads the catalogue of a mod only once it is about to start its first level. False when nothing in the game
// or in the mod shows that the package is loaded later than that: such a package needs the full save.
bool loads_after_mods(const fs::path &package, const fs::path &folder = {});
// False for a file the game never opens: its patch list names another number of the package, or none, which means the
// file without a number. True without a patch list beside the package, and when the file it names is missing.
bool game_opens(const fs::path &package);
// The folder in which the game keeps its own packages.
bool game_package_folder(const fs::path &folder);
// The game in which the mod with this package folder is installed; empty when it is in none.
fs::path game_of_mod(const fs::path &folder);
// A changed standalone package as the next state of the chain it was opened from.
EditedPackage edited_from(const fs::path &package, const Bytes &changed);

// Writes `bytes` in place of the file and keeps the file as <name>.bak-<number>. `check` sees the new file before it
// takes the place. Returns the backup.
fs::path replace_with_backup(const fs::path &file, const Bytes &original, const Bytes &bytes,
                             const std::function<void(const fs::path &)> &check);
}
