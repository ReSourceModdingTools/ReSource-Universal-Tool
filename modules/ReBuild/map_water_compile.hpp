#pragma once
#include "formats/map_compile.hpp"
#include <cstdint>
#include <string>
#include <vector>

namespace rsr::map
{
// Original type-8 convex-leaf producer. Surface-property index is an index
// into the caller's BSP property table, not a material or surface-catalog ID.
struct WaterCollisionLeaf
{
    std::vector<std::uint8_t> bytes;
    CompileBounds bounds;
    std::uint16_t surface_property_index{};
    std::uint32_t contents{0x20};
};
// Axis-aligned boxes; corners off the stored 16-bit grid are snapped inward. Refuses collapsed axes.
// Atomic output. This supplies collision bytes, not water rendering, leaf-water
// metadata, shader providers or proof of engine acceptance.
bool compile_water_collision_box(CompileBounds bounds, std::uint16_t surface_property_index, WaterCollisionLeaf &out,
                                 std::string &error);
void test_map_water_compile();
}
