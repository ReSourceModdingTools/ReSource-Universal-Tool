#pragma once
// A camo design: the patterns of a mod and the camo that each model wears. The Camo tab of ReDesign edits it and
// modules/ReDesign/scripts/camo_mod.py makes the mod from it ("camos mod --source design.json"). Both read 1 file.
#include "foundation/core.hpp"
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>
namespace rsr
{
struct CamoPattern
{
    std::string name;
    fs::path file;      // any picture RUT reads; saving a mod turns it into a DDS texture where needed
    unsigned layer = 0; // of an array texture, as the palettes of the baked camos are
};
struct CamoWorn
{
    std::string model;               // asset name
    std::string camo;                // the name of a pattern of the design, or a name of the game's camo list
    std::vector<std::uint64_t> mask; // materials of skin 0 that show the camo; empty = the camo skin of the model
};
struct CamoDesign
{
    std::string id, name, author, version = "1.0.0", description;
    std::vector<CamoPattern> patterns; // in the order of the list
    std::vector<CamoWorn> worn;
    bool empty() const { return patterns.empty() && worn.empty(); }
    const CamoPattern *pattern(std::string_view name) const;
    CamoWorn *worn_by(std::string_view model);
};
// Throws when the text is not a camo design. Files are read relative to `folder`.
CamoDesign read_camo_design(std::string_view text, const fs::path &folder);
// Files below `folder` are written relative to it, so that the design can move together with its pictures.
std::string write_camo_design(const CamoDesign &design, const fs::path &folder);
// A name that no other pattern has and that the worker accepts: it has a letter or digit, and 2 names that differ only
// in other characters or in case count as the same one. `self` is the pattern being renamed.
std::string camo_pattern_name(const CamoDesign &design, std::string_view wanted, std::size_t self = SIZE_MAX);
// Also renames it where a model wears it.
void rename_camo_pattern(CamoDesign &design, std::size_t index, std::string_view wanted);
// The models that wear it lose their camo.
void remove_camo_pattern(CamoDesign &design, std::size_t index);
// A mod id the game accepts (letters, "." and "_"), from the author and name of the mod.
std::string camo_mod_id(std::string_view author, std::string_view name);
// Why the game skips a mod with this id; empty when it accepts it.
std::string camo_mod_id_error(std::string_view id);
// The name in the game's camo list of a texture asset: without its folder, in lower case, without the extension.
std::string camo_list_name(std::string_view texture);
// An uncompressed DDS with every mip. The values are kept as they are (no sRGB format): the camo shader of the game
// blends them as stored.
Bytes camo_pattern_dds(unsigned width, unsigned height, std::span<const std::uint8_t> rgba);
void test_camo_design();
}
