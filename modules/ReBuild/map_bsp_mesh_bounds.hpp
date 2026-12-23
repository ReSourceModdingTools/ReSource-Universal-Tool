#pragma once

// Lump 0x51 mesh bounds row of rBSP v47, shared by every writer and checker.
// Layout and containment test. The loader
// copies all 4 fields and never recomputes them, so the radius must be a true bounding sphere radius:
// dynamic lights and sphere queries skip a mesh whose radius does not reach them from its center.

#include <algorithm>
#include <cmath>
#include <limits>

namespace rsr::map::bsp
{
struct MeshBoundsRow
{
    float center[3]{};
    float radius{};     // largest vertex distance from center
    float extents[3]{}; // half size in the yawed frame, X and Y pre-scaled by sqrt(1 + tan_yaw^2)
    float tan_yaw{};    // 0 = axis aligned
};
static_assert(sizeof(MeshBoundsRow) == 32, "lump 0x51 row is 32 bytes");

// Smallest float that is not below the value, so a stored bound never excludes what it was measured from.
inline float mesh_bounds_round_up(double value)
{
    const float stored = float(value);
    return double(stored) < value ? std::nextafter(stored, std::numeric_limits<float>::infinity()) : stored;
}

// Axis-aligned row around the points: box center, half size, and the largest point distance from that center.
// position(point) returns anything indexable with 0..2. An empty range gives an all-zero row.
template <class Points, class Position> MeshBoundsRow mesh_bounds_row(const Points &points, Position &&position)
{
    MeshBoundsRow row;
    double lo[3]{}, hi[3]{};
    bool any = false;
    for (const auto &point : points)
    {
        const auto &at = position(point);
        for (int k = 0; k < 3; ++k)
        {
            const double value = double(at[k]);
            lo[k] = any ? std::min(lo[k], value) : value;
            hi[k] = any ? std::max(hi[k], value) : value;
        }
        any = true;
    }
    if (!any)
        return row;
    for (int k = 0; k < 3; ++k)
    {
        row.center[k] = float((lo[k] + hi[k]) * 0.5);
        row.extents[k] = mesh_bounds_round_up(std::max(double(row.center[k]) - lo[k], hi[k] - double(row.center[k])));
    }
    double farthest = 0.0;
    for (const auto &point : points)
    {
        const auto &at = position(point);
        double squared = 0.0;
        for (int k = 0; k < 3; ++k)
        {
            const double delta = double(at[k]) - double(row.center[k]);
            squared += delta * delta;
        }
        farthest = std::max(farthest, squared);
    }
    row.radius = mesh_bounds_round_up(std::sqrt(farthest));
    return row;
}

// The engine's containment test for a row, in the row's yawed frame.
template <class Point> bool mesh_bounds_contains(const MeshBoundsRow &row, const Point &point)
{
    const double x = double(point[0]) - double(row.center[0]);
    const double y = double(point[1]) - double(row.center[1]);
    const double z = double(point[2]) - double(row.center[2]);
    const double t = double(row.tan_yaw);
    return std::abs(x - y * t) <= double(row.extents[0]) && std::abs(x * t + y) <= double(row.extents[1]) &&
           std::abs(z) <= double(row.extents[2]);
}

// Axis-aligned half size of the world-space box that contains the row's (possibly yawed) box.
// Inverse of the containment test: x = (a + b*t) / (1 + t^2), y = (b - a*t) / (1 + t^2) for |a| <= extents.x, |b| <= extents.y.
inline void mesh_bounds_axis_half_size(const MeshBoundsRow &row, double half[3])
{
    const double t = std::abs(double(row.tan_yaw));
    const double scale = 1.0 + t * t;
    half[0] = (double(row.extents[0]) + t * double(row.extents[1])) / scale;
    half[1] = (double(row.extents[1]) + t * double(row.extents[0])) / scale;
    half[2] = double(row.extents[2]);
}
} // namespace rsr::map::bsp
