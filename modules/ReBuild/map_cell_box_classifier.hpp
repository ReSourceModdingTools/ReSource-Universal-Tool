#pragma once
// Original spatial classifier only. It does not admit a projected-sky renderer.
#include "formats/map_compile.hpp"
#include <span>
namespace rsr::map
{
struct CellBoxClassifierOptions
{
    CompileBounds world_bounds{}, box_bounds{};
    Vec3 box_camera{};
    std::uint32_t outside_cell{}, inside_cell{1};
    std::size_t byte_budget{}; // 0: RAM available when the classifier is built
};
struct CellBoxClassifier
{
    std::vector<std::uint8_t> planes, nodes;
    CellBoxClassifierOptions options;
    std::uint32_t first_appended_plane{};
};
// Appends six float4 (normal.xyz,distance) planes to an untouched plane prefix.
// Child0 is positive/on-plane; child1 negative. A terminal is FFFFFFFF/cellID.
// The world bounds may touch, overlap or enclose the box (callers check per-object
// ownership) but must not lie wholly inside it; the native-float camera must be
// strictly inside the box. Publication is atomic.
bool make_cell_box_classifier(std::span<const std::uint8_t> existing_planes, const CellBoxClassifierOptions &,
                              CellBoxClassifier &, std::string &error);
// Independent record/topology validation bound to the supplied prior planes.
bool validate_cell_box_classifier(std::span<const std::uint8_t> existing_planes, const CellBoxClassifier &,
                                  std::string &error);
// Read-only bounded byte traversal. Input position is packed as native float32;
// the measured axis-plane predicate is dot(normal,point)-distance < 0.
bool query_cell_box_classifier(std::span<const std::uint8_t> planes, std::span<const std::uint8_t> nodes, Vec3 point,
                               std::uint32_t &cell, std::string &error);
void test_map_cell_box_classifier();
}
