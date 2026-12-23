#pragma once
// Original collision-only simplification of complete flat rectangular terrain.
#include "formats/map_compile.hpp"
#include <array>
#include <deque>
#include <vector>
namespace rsr::map
{
// Source pointers require the CompileResult to remain alive and unchanged.
// Owned rectangle pairs retain stable addresses through deque insertion/swap.
struct FlatCollisionPlan
{
    std::vector<const CompileTriangle *> triangles;
    std::deque<std::array<CompileTriangle, 2>> merged;
    std::size_t merged_regions{}, source_triangles{}, collision_triangles{};
    FlatCollisionPlan() = default;
    FlatCollisionPlan(const FlatCollisionPlan &) = delete;
    FlatCollisionPlan &operator=(const FlatCollisionPlan &) = delete;
    FlatCollisionPlan(FlatCollisionPlan &&) = default;
    FlatCollisionPlan &operator=(FlatCollisionPlan &&) = default;
};
// Complete single-material, constant-Z, axis-aligned regular grids only.
// Holes, duplicates, splits, irregular topology/spacing and oversized groups
// fall back unchanged. Never changes source/render geometry. Fixed 64 MiB
// planning scratch cap, 65536 cells/group, 131072 triangles/group and 256
// merged regions. At most one rectangle per (Z,material,winding) is simplified;
// other objects in that group retain their exact original triangles. Scenes
// with water/decal overlays fall back unchanged to preserve their separate
// currently admitted serialization profiles. Failure leaves the previous output plan untouched.
bool plan_flat_terrain_collision(const CompileResult &, FlatCollisionPlan &, std::string &error);
void test_map_flat_collision();
}
