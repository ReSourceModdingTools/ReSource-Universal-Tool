#pragma once
#include "modules/ReBuild/map_move_snap.hpp"
#include <cstdint>
#include <span>
#include <vector>
namespace rsr::map
{
// Optional caller bounds; the defaults admit the whole document.
struct MoveTargetLimits
{
    std::size_t objects{SIZE_MAX}, targets{SIZE_MAX}, terrain_vertices{SIZE_MAX};
    // Conservative brush plane-combination estimate, not wall-clock milliseconds.
    std::size_t brush_work{SIZE_MAX};
};
// Compute once per drag/document revision, not per frame. Actual convex brush
// vertices, all authored terrain vertices and zero-extent point origins only.
// Does not load models or invent model bounds. Selected entities include their
// brushes; selected brush parents are excluded from proxy picking, but their
// unselected siblings remain snap targets. No parent aggregate target is emitted.
// Empty/unknown/duplicate selection, malformed geometry, ambiguous IDs and work
// exhaustion fail atomically, leaving every output unchanged. Excluded IDs are
// unique/sorted; targets retain document traversal order. Selection bound ID=0.
bool collect_move_targets(const Document &, std::span<const ObjectId> selection, MoveSnapBounds &selected_bounds,
                          std::vector<MoveSnapBounds> &targets, std::vector<ObjectId> &excluded_ids, std::string &error,
                          MoveTargetLimits limits = {});
void test_map_move_targets();
}
