#pragma once
// What the Camo tab offers: the models of the installed game and mods with the skin that shows camos, and the camos of
// the game's camo list. Read from the packages, so a mod that adds a camo skin or a camo list is in it by itself.
#include "foundation/core.hpp"
#include <cstdint>
#include <functional>
#include <stop_token>
#include <string>
#include <unordered_map>
#include <vector>
namespace rsr
{
class AssetLocator;
struct CamoModel
{
    std::string name; // asset name
    std::uint64_t guid = 0;
    fs::path package;
    unsigned skins = 1;                      // how many the model has; camos baked into a mod are skins of it
    int camo_skin = -1;                      // the first skin with a material that takes a camo
    std::vector<std::uint64_t> plain, camo; // the materials that skin 0 and that skin draw with, in the same order
};
/* A model as 1 package has it. The same model can be in a mod too, with other materials. */
struct ModelCopy
{
    std::string name; // asset name
    std::uint64_t guid = 0;
    fs::path package;
};
struct MaterialUse
{
    std::uint32_t copy = 0; // in CamoLibrary::copies
    std::uint32_t skin = 0; // the first skin that draws with the material
};
struct CamoEntry
{
    std::string name; // as RePaintCompanion_GetCamoIndex takes it
    std::uint64_t guid = 0;
    int number = -1; // only in the game's own list; the number of a mod's camo depends on the mods that are on
};
struct CamoLibrary
{
    std::vector<CamoModel> models;                              // by name
    std::vector<CamoEntry> camos;                               // the game's list in its order, then those of mods
    std::unordered_map<std::uint64_t, std::string> materials; // names of the materials of the models
    std::vector<ModelCopy> copies;
    std::unordered_map<std::uint64_t, std::vector<MaterialUse>> uses; // by material, over all skins
    std::string warning;                                        // packages that could not be read
    const CamoModel *model(std::string_view name) const;
    const CamoEntry *camo(std::string_view name) const;
};
// Reads every package with models, materials or camo lists, on all cores. Off the UI thread.
CamoLibrary read_camo_library(const AssetLocator &index, std::stop_token stop = {},
                              const std::function<void(std::size_t done, std::size_t total)> &progress = {});
}
