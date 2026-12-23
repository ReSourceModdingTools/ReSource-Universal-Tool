#pragma once
#include "modules/ReBuild/map_bsp_source_render_bindings.hpp"
#include "formats/map_bsp.hpp"
namespace rsr::map
{
struct SourceWorldRenderCategories
{
    std::string source_sha256, level_info_sha256;
    std::array<std::uint32_t, 3> source_boundaries{}, target_boundaries{};
    std::uint32_t source_first_mesh{}, source_mesh_count{};
    std::vector<std::uint8_t> target_categories;
};
// Reads real pinned Source37 LevelInfo. No inferred material-name categories.
bool read_source_world_render_categories(std::span<const std::uint8_t>, const BspSourceRenderBindings &,
                                         SourceWorldRenderCategories &, std::string &);
// Target batches must preserve object runs. Splits within one source mesh are
// allowed, merging different source objects or crossing categories is refused.
bool map_source_world_render_categories(const BspSourceRenderBindings &, const bsp::GeometryInfo &,
                                        const SourceWorldRenderCategories &, SourceWorldRenderCategories &,
                                        std::string &);
bool validate_source_world_render_categories(const SourceWorldRenderCategories &, const bsp::Container &,
                                             std::string &);
}
