#pragma once
// Game models can carry a skin whose material is the base material with one flat colour as its albedo: a developer
// placeholder that draws the whole model in that colour. A map that places such a skin gets a real variant instead:
// the finished material of that colour when a loaded package has one (the base material with only its albedo and
// constants changed), otherwise the base albedo with its painted texels moved to the placeholder's hue. Everything is
// read from the model's skin table, the materials and the textures; no model, material or colour is named here.
#include "foundation/core.hpp"
#include "formats/map_asset_isolation.hpp"
#include <atomic>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rsr::map
{
struct ModelSkinUse
{
    std::uint64_t model{};
    std::uint32_t skin{}; // skin family placed by the map
};
struct SkinVariantSynthesis
{
    std::vector<Package> packages;              // in-memory derived textures (sources for asset isolation)
    std::vector<MapAssetMaterialPatch> patches; // skin materials bound to those textures
    struct Note
    {
        std::size_t use{};   // index into uses
        std::string problem; // empty: replaced; otherwise why the skin keeps its shipped look
        std::string finished; // the game material the skin now looks like; empty: generated from the base albedo
    };
    std::vector<Note> notes;
};
bool synthesize_skin_variants(std::span<const Package> loaded, std::string_view map_name,
                              std::span<const ModelSkinUse> uses, SkinVariantSynthesis &out, std::string &error,
                              const std::atomic_bool *cancel = nullptr);
}
