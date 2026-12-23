#pragma once
#include "formats/map_bsp.hpp"
#include "formats/map_static_props.hpp"
#include <limits>
#include <optional>
namespace rsr::map::bsp
{
struct VisibilityObjectBounds
{
    std::uint32_t object{};
    CompileBounds bounds;
    // Fade distance of a prop row that has no authored one (tf2_visibility::prop_fades); never when it is not known.
    double fade{std::numeric_limits<double>::infinity()};
};
// rBSP visibility hierarchy field widths (format facts).
struct HierarchyFieldWidths
{
    static constexpr std::size_t leaf_objects = 255;       // u8 object count per leaf
    static constexpr std::size_t indices = 0x3fffff;       // 22-bit object/child index (node word +28 >> 8)
    static constexpr std::size_t lump_bytes = 0x7fffffffu; // signed i32 lump length
};
struct HierarchicalVisibilityOptions
{
    // leaf_objects: split size (tuning, at most the u8 leaf count). Other caps default to the field widths.
    std::size_t leaf_objects{128}, max_objects{HierarchyFieldWidths::indices}, max_nodes{HierarchyFieldWidths::indices},
        max_bytes{HierarchyFieldWidths::lump_bytes};
    StaticPropFormatPolicy static_prop_policy{StaticPropFormatPolicy::opaque_authored};
    // Explicit cumulative renderer intervals. Meshes after interval3 are special
    // draw records, not cell references. Defaults retain the authored opaque path.
    std::optional<std::array<std::uint32_t, 3>> render_boundaries;
};
// Original spatial hierarchy, one cell with an arbitrary bounded number of
// mesh/prop references. Static-prop bounds must be exact provider-derived world
// bounds and use the already encoded dictionary's aligned reference IDs.
// Does not replace portal/PVS compilation or imply original map parity.
bool emit_hierarchical_single_cell_world(const GeometryInfo &, std::span<const VisibilityObjectBounds> static_props,
                                         Container &, std::string &, HierarchicalVisibilityOptions options = {});
// Independent real-byte traversal with geometry/material/collision validation.
bool validate_hierarchical_candidate(const Container &, std::string &);
// Requires independently verified render geometry; source analysis is explicit.
bool validate_hierarchical_world_visibility(const GeometryInfo &, const Container &, std::string &,
                                            StaticPropFormatPolicy = StaticPropFormatPolicy::opaque_authored,
                                            std::optional<std::array<std::uint32_t, 3>> render_boundaries = {});
void test_map_bsp_hierarchy();
}
