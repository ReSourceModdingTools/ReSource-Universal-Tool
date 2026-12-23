#pragma once
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rsr::map
{
struct WorldMaterialRequirement
{
    std::size_t texture_index{};
    std::string surface_name, asset_path;
    std::uint64_t guid{};
    bool qualified{};
};
struct WorldMaterialBindingPlan
{
    std::vector<WorldMaterialRequirement> requirements;
    std::vector<std::string> warnings;
};
// A packed asset name ("material/<key>_wldc.rpak", as catalogs list it) reduced to the world surface name <key>
// that BSP texture names use. Names not in packed form are returned unchanged.
std::string world_material_name(std::string_view name);
// Original S3 world-lookup planner. Input names are the actual BSP texture
// names, after compiler authoring-prefix conversion. No package is opened and
// no runtime residency or shader compatibility is inferred. Transactional.
bool plan_world_material_bindings(std::span<const std::string> texture_names, WorldMaterialBindingPlan &out,
                                  std::string &error);
void test_map_material_binding();
}
