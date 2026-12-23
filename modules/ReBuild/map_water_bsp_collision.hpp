#pragma once
// Original mixed SOLID/WATER world-collision append service.
#include "formats/map_bsp.hpp"

namespace rsr::map::bsp
{
struct WaterBspCollisionBox
{
    CompileBounds bounds;
    std::uint16_t material_index{}, surface_flags{};
};
struct WaterBspCollisionInfo
{
    std::size_t added_nodes{}, added_leaves{}, first_surface_property{};
    std::vector<std::string> warnings;
};
// Transactional append to an admitted original SOLID-only candidate. A new
// union root separates old solid and new type8 water subtrees. Any number of exact
// float32 boxes, all contained in the existing world. Geometry is unchanged.
// This does not emit water rendering or establish engine readiness.
bool append_water_bsp_collision(Container &image, std::span<const WaterBspCollisionBox> boxes,
                                WaterBspCollisionInfo &info, std::string &error);
// Collision-only structural traversal, separate from the SOLID-only validator.
bool validate_mixed_water_collision(const Container &image, std::string &error);
void test_map_water_bsp_collision();
}
