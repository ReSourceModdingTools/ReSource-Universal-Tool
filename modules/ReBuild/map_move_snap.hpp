#pragma once
#include "formats/map_document.hpp"
#include <cstdint>

namespace rsr::map
{
struct MoveSnapBounds
{
    ObjectId id{};
    Vec3 minimum{}, maximum{};
};
struct MoveSnapOptions
{
    bool grid{true}, objects{true};
    std::array<bool, 3> axes{true, true, true};
    double grid_size{16}, tolerance{8};
    std::size_t work_budget{SIZE_MAX}; // optional caller bound
};
// Pure bounded solve. Snap the aggregate minimum to the world grid, then align
// min/center/max anchors independently on each axis. Other-axis overlap is
// tested against that immutable grid candidate, expanded by tolerance. Targets
// with the selection's nonzero ID are ignored; callers remove selected children.
// Ties use target ID then selected/target anchor indices and signed correction,
// independent of order. Frozen axes preserve desired_delta exactly.
// Zero-extent bounds are allowed. Aggregate selection ID may be zero; target
// IDs must be valid/nonzero. Coordinates/results must be finite.
// True includes a valid unchanged solve. Failure leaves result unchanged.
bool solve_move_snap(const MoveSnapBounds &, Vec3 desired_delta, std::span<const MoveSnapBounds>,
                     const MoveSnapOptions &, Vec3 &result, std::string &error);
// Align the AABB's minimum support along normal to dot(normal,p)=distance,
// keeping it wholly on the positive side. Normal need not be unit length.
// Optional grid snaps the center in a deterministic orthonormal plane frame,
// relative to the closest plane point to the world origin. Objects is ignored.
// This solves contact with an infinite plane, not containment in a finite face.
// Contact alignment ignores axes: a plane constraint can require every axis.
bool align_move_to_plane(const MoveSnapBounds &, Vec3 desired_delta, Vec3 normal, double distance,
                         const MoveSnapOptions &, Vec3 &result, std::string &error);
void test_map_move_snap();
}
