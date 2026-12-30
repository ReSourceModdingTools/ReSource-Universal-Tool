#pragma once
// Save edited EFCT definitions back into an existing RPak (e.g. effects.rpak): assets with a
// matching GUID are replaced, others are added. Everything else in the package is preserved.
#include "formats/efct.hpp"
#include <filesystem>

namespace rsr::efct_edit
{
struct RpakSaveOptions
{
    bool overwrite_original = false; // write over `source` (after backing it up) instead of `out`
    bool keep_backup = true;         // first overwrite copies source to <source>.rut-backup (never replaced)
    bool add_missing = true;         // add definitions whose GUID is not in the package
};
struct RpakSaveResult
{
    std::filesystem::path written, backup;
    std::vector<std::string> replaced, added, warnings;
    std::vector<std::uint64_t> skipped; // effects left out: not in the package, and add_missing is off
};
// Throws std::runtime_error with a readable message on failure; never leaves a partial file
// (writes to a temp file, then renames).
RpakSaveResult save_into_rpak(const std::filesystem::path &source, std::span<const EfctDefinition> definitions,
                              const std::filesystem::path &out, const RpakSaveOptions &options = {});
// Names of the assets in a package file that are not effects with one of these GUIDs: what writing the package anew
// with only those effects would lose. Throws when the file is not a readable package.
std::vector<std::string> other_assets(const std::filesystem::path &package, std::span<const std::uint64_t> effects);
// In-memory core of save_into_rpak: `image` is a normalized standalone v8 image (raw, decoded or
// a flattened chain image). Returns the patched uncompressed image; fills `result` lists.
Bytes patch_rpak_image(Bytes image, std::span<const EfctDefinition> definitions, const RpakSaveOptions &options = {},
                       RpakSaveResult *result = nullptr);
// efct-encode-check PACKAGE: inspect_efct -> encode_efct_asset for every EFCT asset and compare
// the encoded block byte-for-byte with the asset's data in the package (pointer fields equal when
// they resolve to the same block-relative target). Prints a JSON summary; returns 0 when all match.
int efct_encode_check(const std::filesystem::path &package);
void test_efct_rpak_patch(); // folded into the "efct-edit" self-test family
}
