#pragma once
#include "material_model_aliases.h"
#include "ordinary_draw_adapter.h"

#include <cstdint>
#include <string>
#include <vector>

namespace resource::materials::contracts
{

// 1 material whose values scripts can set, with the model that carries it and the shader it must draw with.
struct Contract
{
    std::uint64_t model{}, material{}, shaderSet{}, pixelAsset{};
    std::uint32_t writeMask{};
    OrdinaryMaterial::Packet packet{};
    std::uint64_t colorPassGuid{};
    std::uint32_t checksum{};
    std::string name;  // as it stands in the studio header
    std::string route; // empty for a further model of a material that has its contract already
};

// Rows of <plugin>.contracts.json next to the plugin DLL, then resource_material_contracts.json of each enabled mod,
// then 1 copy for each model a mod gives one of these materials. A row that cannot be used is named in the debug
// output and left out.
const std::vector<Contract> &All();
const Contract *ByModel(std::uint64_t model) noexcept;
const Contract *ByMaterial(std::uint64_t material) noexcept;

} // namespace resource::materials::contracts
