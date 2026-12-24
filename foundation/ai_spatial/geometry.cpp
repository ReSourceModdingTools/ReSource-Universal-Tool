#include "geometry.hpp"

namespace npci::spatial
{
float along_segment(const Vec3& point, const Vec3& a, const Vec3& b)
{
    const Vec3 span = b - a;
    const float size = dot_2d(span, span);
    return size > 0 ? std::clamp(dot_2d(point - a, span) / size, 0.0f, 1.0f) : 0.0f;
}

Vec3 closest_on_segment(const Vec3& point, const Vec3& a, const Vec3& b)
{
    return lerp(a, b, along_segment(point, a, b));
}

bool segments_cross(const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& d, float& at)
{
    const Vec3 r = b - a, s = d - c;
    const float turn = cross_2d(r, s);
    if (turn == 0)
        return false;
    const float t = cross_2d(c - a, s) / turn;
    const float u = cross_2d(c - a, r) / turn;
    if (t < 0 || t > 1 || u < 0 || u > 1)
        return false;
    at = t;
    return true;
}

float segment_distance(const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& d)
{
    float at = 0;
    if (segments_cross(a, b, c, d, at))
        return 0;
    return std::min({distance_2d(a, closest_on_segment(a, c, d)), distance_2d(b, closest_on_segment(b, c, d)),
                     distance_2d(c, closest_on_segment(c, a, b)), distance_2d(d, closest_on_segment(d, a, b))});
}

bool inside(const Vec3& point, const std::vector<Vec3>& outline)
{
    bool left = false, right = false;
    for (std::size_t i = 0; i < outline.size(); ++i)
    {
        const Vec3& a = outline[i];
        const Vec3& b = outline[(i + 1) % outline.size()];
        const Vec3 edge = b - a;
        // The rounding error of a cross product grows with the lengths in it.
        const float slack = 0.001f * (std::abs(edge.x) + std::abs(edge.y));
        const float side = cross_2d(edge, point - a);
        left = left || side > slack;
        right = right || side < -slack;
    }
    return outline.size() >= 3 && !(left && right);
}

float signed_area(const std::vector<Vec3>& outline)
{
    float twice = 0;
    for (std::size_t i = 1; i + 1 < outline.size(); ++i)
        twice += cross_2d(outline[i] - outline[0], outline[i + 1] - outline[0]);
    return twice * 0.5f;
}

float polyline_length(const std::vector<Vec3>& points)
{
    float total = 0;
    for (std::size_t i = 1; i < points.size(); ++i)
        total += distance(points[i - 1], points[i]);
    return total;
}

Vec3 along_polyline(const std::vector<Vec3>& points, float wanted)
{
    if (points.empty())
        return {};
    for (std::size_t i = 1; i < points.size(); ++i)
    {
        const float size = distance(points[i - 1], points[i]);
        if (wanted <= size)
            return size > 0 ? lerp(points[i - 1], points[i], std::max(wanted, 0.0f) / size) : points[i];
        wanted -= size;
    }
    return points.back();
}
} // namespace npci::spatial
