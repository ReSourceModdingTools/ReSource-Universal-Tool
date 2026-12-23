#pragma once
// Original explicit two-tile boundary position reconciliation.
#include "formats/map_document.hpp"
namespace rsr::map
{
struct TerrainStitchOptions
{
    double tolerance{.01}; // Euclidean world units:1e-6..16.
    // 0 memory budget = available RAM. Work budget is an optional caller guard (default unbounded).
    std::size_t memory_budget{0}, work_budget{SIZE_MAX};
    const std::atomic_bool *cancel{};
    // Explicitly split coarse open edges at the other tile's sample positions.
    // Each tile retains its own interpolated UVs and triangle metadata.
    bool resample_boundaries{};
};
// matched_vertices counts pairs; moved_vertices counts actual vertex changes
// across both meshes. Work units count geometry/query operations, not sort comparisons.
struct TerrainStitchStats
{
    std::size_t matched_vertices{}, matched_edges{}, moved_vertices{}, work_units{}, inserted_vertices{},
        added_triangles{};
};
// Exactly two individual Surface terrain objects. Compatible open boundary
// edges must have unique one-to-one vertex matches and opposite directions.
// By default only positions and affected per-tile normals change: no index/UV/material
// welding, no filled holes, and no new object IDs. Optional boundary resampling
// subdivides only touched parent triangles; it never creates connector skirts.
// Staging+scratch is admitted before copying the document; at most64MiB and
// 8M work units. No-op returns false with empty error. Refusal/cancellation
// leaves the editor and caller statistics unchanged; success is one undo.
bool stitch_selected_terrain(Editor &, const TerrainStitchOptions &, TerrainStitchStats &, std::string &error);
void test_map_terrain_stitch();
}
