// Plane geometry the spatial core shares. Engine-free. Lengths are game units, yaw is degrees, z is up.
// The point type is the one of the plugin's kernel header, which itself needs only the standard library.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

#include "../../plugins/npc_intellect/kernel/types.hpp"

namespace npci::spatial
{
constexpr float kPi = 3.14159265358979f;

inline float radians(float degrees)
{
    return degrees * kPi / 180.0f;
}
inline float yaw_of(const Vec3& direction)
{
    return std::atan2(direction.y, direction.x) * 180.0f / kPi;
}
inline Vec3 from_yaw(float yaw)
{
    return {std::cos(radians(yaw)), std::sin(radians(yaw)), 0};
}
// a - b, brought into -180 to 180.
inline float yaw_delta(float a, float b)
{
    return std::remainder(a - b, 360.0f);
}
inline Vec3 flat(const Vec3& v)
{
    return {v.x, v.y, 0};
}
// A quarter turn to the left when looking along v.
inline Vec3 left_of(const Vec3& v)
{
    return {-v.y, v.x, 0};
}
inline Vec3 raised(const Vec3& v, float height)
{
    return {v.x, v.y, v.z + height};
}
inline float cross_2d(const Vec3& a, const Vec3& b)
{
    return a.x * b.y - a.y * b.x;
}
inline float dot_2d(const Vec3& a, const Vec3& b)
{
    return a.x * b.x + a.y * b.y;
}

// Where on a to b, 0 to 1, the point is closest, seen from above.
float along_segment(const Vec3& point, const Vec3& a, const Vec3& b);
Vec3 closest_on_segment(const Vec3& point, const Vec3& a, const Vec3& b);
// True when a to b and c to d cross, seen from above. `at` is the share of a to b.
bool segments_cross(const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& d, float& at);
float segment_distance(const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& d);
// Seen from above. A point on the outline counts as inside.
bool inside(const Vec3& point, const std::vector<Vec3>& outline);
// Above 0 when the outline runs against the clock, seen from above.
float signed_area(const std::vector<Vec3>& outline);
float polyline_length(const std::vector<Vec3>& points);
// The point `distance` along the line; the last point when the line is shorter.
Vec3 along_polyline(const std::vector<Vec3>& points, float distance);
} // namespace npci::spatial
