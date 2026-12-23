#pragma once
// Original render-only, boundary-preserving heightfield preview reduction.
#include "formats/map_terrain.hpp"
namespace rsr::map
{
struct TerrainPreviewLodOptions
{
    unsigned stride{8}; // 4, 8 or 16 source cells per candidate block.
    double max_height_error{2}, max_uv_error{1e-8};
    // 0 = available RAM; work_budget is an optional caller guard (default unbounded).
    std::size_t memory_budget{0}, work_budget{SIZE_MAX};
    const std::atomic_bool *cancel{};
};
struct TerrainPreviewLodStats
{
    std::size_t source_triangles{}, preview_triangles{}, simplified_blocks{}, retained_blocks{}, work_units{},
        retained_bytes{};
    double height_error_bound{}, uv_error_bound{};
};
struct TerrainPreviewLod
{
    // Indices address the unchanged source vertices. Never feed these triangles
    // to editing, picking, collision, compilation or native project persistence.
    std::vector<TerrainTriangle> triangles;
    TerrainPreviewLodStats stats;
};
// Surface-only regular XY heightfields. Complete homogeneous blocks may become
// center fans retaining every boundary sample. Holes, material/gameplay edges,
// UV islands and unsupported topology remain exact or cause explicit fallback.
// All output and statistics are atomic on refusal/cancel; source is immutable.
bool build_terrain_preview_lod(const TerrainMesh &, TerrainPreviewLod &, const TerrainPreviewLodOptions &,
                               std::string &error);
void test_map_terrain_preview_lod();
}
