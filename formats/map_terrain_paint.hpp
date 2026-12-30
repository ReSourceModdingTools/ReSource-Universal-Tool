#pragma once
#include "formats/map_terrain.hpp"
#include <span>
#include <string>
#include <vector>

namespace rsr::map
{
struct TerrainPaintOptions
{
    double radius{128}, cell_size{32}, height{};
    // Stamp outline, shared with the sculpt and material brushes (Circle: round footprint).
    TerrainBrushShape shape{TerrainBrushShape::Circle};
    // The first stroke point was already blended by the previous call of the same live stroke:
    // it only connects the new segment and is not blended twice.
    bool continues_stroke{};
    // The stroke only paints the surfaces it runs over and adds no new ground beside them.
    bool surfaces_only{};
    // World material the stroke paints with; the caller supplies it (material browser / picker).
    std::string material;
    // Defaults are the u32 index bounds and unbounded work; memory_budget 0 = available RAM.
    // Callers may set tighter per-stroke guards.
    std::size_t max_cells{0xffffffffu / 2}, max_vertices{0xffffffffu}, max_triangles{0xffffffffu};
    std::size_t max_stamps{SIZE_MAX}, max_tested_cells{SIZE_MAX};
    std::size_t memory_budget{0};
    // Existing surfaces the stroke must not stack on. A cell is not generated where
    // one of these surface triangles overlaps it top-down and its height range meets
    // the brush (paint height +/- radius); the caller paints material onto them instead.
    // Borrowed for one call only; never stored across document edits.
    std::vector<const TerrainMesh *> occupied;
};
struct TerrainPaintStats
{
    std::size_t input_points{}, stamps{}, tested_cells{}, added_cells{}, total_cells{}, blocked_cells{};
};
// True when the brush sphere swept along the stroke (radius, centred at paint height)
// reaches any vertex of the mesh: those surfaces receive the stroke's material.
bool terrain_paint_reaches(const TerrainMesh &mesh, std::span<const TerrainPoint> stroke, double radius);
// Coplanar overlap between Surface terrains (a later mesh lying in the plane of an
// earlier one, e.g. painted or placed on top of it). Merge moves each covered upper
// triangle's material into the lower surface's blend layers (barycentric weights at
// the lower vertices), then removes the covered triangles; emptied meshes are removed.
// Triangles that cannot move (no free blend layer, per-triangle materials on the
// lower surface, differing gameplay contents) are kept and reported, never dropped.
struct TerrainOverlapReport
{
    std::size_t overlapping_triangles{}, merged_triangles{}, kept_triangles{}, removed_meshes{};
    std::vector<std::uint64_t> touched;
    std::vector<std::string> problems;
};
bool find_terrain_overlaps(const std::vector<TerrainMesh> &terrains, TerrainOverlapReport &report,
                           std::string &error);
bool merge_terrain_overlaps(std::vector<TerrainMesh> &terrains, TerrainOverlapReport &report, std::string &error);
// Original paint-to-indexed-terrain generator. Stroke X/Y stamps a constant-Z
// plane; Z input is validated but initial height comes from options.height.
// Only touched grid cells are emitted, with shared vertices and world/256 UVs.
// Optional base must be an unsculpted canonical layer of the same grid/material.
// Output and optional stats change together only after complete validation.
// When every new cell is occupied (and there is no base) output is an empty mesh.
bool generate_terrain_paint(std::span<const TerrainPoint> stroke, const TerrainPaintOptions &options,
                            TerrainMesh &output, std::string &error, const TerrainMesh *base = nullptr,
                            TerrainPaintStats *stats = nullptr);
bool generate_terrain_paint(std::span<const TerrainPoint> stroke, double radius, double cell_size, double height,
                            std::string material, TerrainMesh &output, std::string &error,
                            const TerrainMesh *base = nullptr);
void test_map_terrain_paint();
}
