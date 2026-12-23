#include "formats/map_prop_seating.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace rsr::map
{
namespace
{
constexpr double radians = std::numbers::pi / 180;
// How high ground can reach at a distance from the prop: up the steepest slope allowed, and no taller than the model.
double highest_start(double z, double height, double distance, double max_slope_degrees)
{
    return max_slope_degrees < 90 ? z + height + distance * std::tan(max_slope_degrees * radians) : HUGE_VAL;
}
}
PropFootprint prop_footprint(const std::vector<Vec3> &points, double ground_line)
{
    PropFootprint out;
    if (points.empty())
        return out;
    double low = HUGE_VAL, high = -HUGE_VAL;
    for (const auto &p : points)
        low = std::min(low, p.z), high = std::max(high, p.z);
    ground_line = std::max(ground_line, low);
    out.line = ground_line;
    out.height = high - ground_line;
    // Of points above each other only the highest matters: the ones below it are deeper in the ground.
    std::map<std::pair<double, double>, double> base;
    Vec3 least{HUGE_VAL, HUGE_VAL, 0}, most{-HUGE_VAL, -HUGE_VAL, 0};
    for (const auto &p : points)
        if (p.z <= ground_line)
        {
            const auto [at, added] = base.emplace(std::pair{p.x, p.y}, p.z);
            if (!added)
                at->second = std::max(at->second, p.z);
            least = {std::min(least.x, p.x), std::min(least.y, p.y), 0};
            most = {std::max(most.x, p.x), std::max(most.y, p.y), 0};
            out.reach = std::max(out.reach, std::hypot(p.x, p.y));
        }
    for (const auto &[xy, z] : base)
        out.base.push_back({xy.first, xy.second, z});
    out.lies = std::min(most.x - least.x, most.y - least.y) > out.height;
    return out;
}
PropFootprint prop_footprint(const ModelPreview &model, double ground_line)
{
    std::vector<Vec3> points;
    each_shown_vertex(model, [&](const PreviewVertex &v) {
        points.push_back({v.position[0], v.position[1], v.position[2]});
    });
    return prop_footprint(points, ground_line);
}
Vec3 rotate_prop(Vec3 p, Vec3 angles)
{
    const double sp = std::sin(angles.x * radians), cp = std::cos(angles.x * radians), sy = std::sin(angles.y * radians),
                 cy = std::cos(angles.y * radians), sr = std::sin(angles.z * radians), cr = std::cos(angles.z * radians);
    return {cp * cy * p.x + (sr * sp * cy - cr * sy) * p.y + (cr * sp * cy + sr * sy) * p.z,
            cp * sy * p.x + (sr * sp * sy + cr * cy) * p.y + (cr * sp * sy - sr * cy) * p.z,
            -sp * p.x + sr * cp * p.y + cr * cp * p.z};
}
Vec3 prop_angles_on(Vec3 n, double yaw)
{
    const double a = yaw * radians;
    Vec3 forward{std::cos(a), std::sin(a), 0};
    forward = normalized(forward - n * dot(forward, n));
    const double y = std::atan2(forward.y, forward.x),
                 pitch = std::atan2(-forward.z, std::hypot(forward.x, forward.y));
    const Vec3 right{std::sin(y), -std::cos(y), 0},
        up{std::sin(pitch) * std::cos(y), std::sin(pitch) * std::sin(y), std::cos(pitch)};
    // A positive roll lowers the right side.
    return {pitch / radians, y / radians, std::atan2(dot(n, right), dot(n, up)) / radians};
}
PropGroundHeight prop_ground_of(const std::vector<ScatterSurfaceTriangle> &surfaces)
{
    struct Grid
    {
        std::vector<ScatterSurfaceTriangle> triangles;
        double x{}, y{}, cell{1};
        std::int64_t columns{1}, rows{1};
        std::vector<std::vector<std::uint32_t>> cells;
    };
    auto g = std::make_shared<Grid>();
    Vec3 low{HUGE_VAL, HUGE_VAL, 0}, high{-HUGE_VAL, -HUGE_VAL, 0};
    for (const auto &t : surfaces)
    {
        if (!(std::abs(cross(t.b - t.a, t.c - t.a).z) > 0)) // seen from above it has no area
            continue;
        g->triangles.push_back(t);
        for (const auto &p : {t.a, t.b, t.c})
        {
            low = {std::min(low.x, p.x), std::min(low.y, p.y), 0};
            high = {std::max(high.x, p.x), std::max(high.y, p.y), 0};
        }
    }
    if (g->triangles.empty())
        return [](Vec3) { return std::optional<double>{}; };
    // About 1 triangle per cell: speed only.
    const double side = std::sqrt(double(g->triangles.size()));
    g->x = low.x, g->y = low.y;
    g->cell = std::max(high.x - low.x, high.y - low.y) / std::ceil(side);
    const auto at = [](double v, double from, double cell, std::int64_t count) {
        return std::clamp<std::int64_t>(std::int64_t(std::floor((v - from) / cell)), 0, count - 1);
    };
    g->columns = std::int64_t((high.x - low.x) / g->cell) + 1, g->rows = std::int64_t((high.y - low.y) / g->cell) + 1;
    g->cells.resize(std::size_t(g->columns * g->rows));
    for (std::size_t i = 0; i < g->triangles.size(); ++i)
    {
        const auto &t = g->triangles[i];
        const auto x0 = at(std::min({t.a.x, t.b.x, t.c.x}), g->x, g->cell, g->columns),
                   x1 = at(std::max({t.a.x, t.b.x, t.c.x}), g->x, g->cell, g->columns),
                   y0 = at(std::min({t.a.y, t.b.y, t.c.y}), g->y, g->cell, g->rows),
                   y1 = at(std::max({t.a.y, t.b.y, t.c.y}), g->y, g->cell, g->rows);
        for (auto y = y0; y <= y1; ++y)
            for (auto x = x0; x <= x1; ++x)
                g->cells[std::size_t(y * g->columns + x)].push_back(std::uint32_t(i));
    }
    return [g = std::shared_ptr<const Grid>(std::move(g)), at](Vec3 from) {
        std::optional<double> best;
        const auto x = at(from.x, g->x, g->cell, g->columns), y = at(from.y, g->y, g->cell, g->rows);
        for (const auto i : g->cells[std::size_t(y * g->columns + x)])
        {
            const auto &t = g->triangles[i];
            const auto edge = [&](Vec3 p, Vec3 q) {
                return (q.x - p.x) * (from.y - p.y) - (q.y - p.y) * (from.x - p.x);
            };
            const double area = cross(t.b - t.a, t.c - t.a).z, a = edge(t.b, t.c) / area, b = edge(t.c, t.a) / area,
                         c = 1 - a - b, slack = 1e-9; // rounding on a shared edge
            if (a < -slack || b < -slack || c < -slack)
                continue;
            const double z = a * t.a.z + b * t.b.z + c * t.c.z;
            if (z <= from.z && (!best || z > *best))
                best = z;
        }
        return best;
    };
}
std::optional<double> prop_gap(const PropFootprint &f, const PropGroundHeight &ground, double scale, Vec3 position,
                               Vec3 angles, double max_slope_degrees)
{
    double gap = -HUGE_VAL;
    for (const auto &b : f.base)
    {
        const auto p = position + rotate_prop(b, angles) * scale;
        const auto z = ground({p.x, p.y,
                               highest_start(position.z, f.height * scale, std::hypot(p.x - position.x, p.y - position.y),
                                             max_slope_degrees)});
        if (!z)
            return {};
        gap = std::max(gap, p.z - *z);
    }
    return f.base.empty() ? std::optional<double>{} : gap;
}
PropSeat seat_prop(const PropFootprint &f, const PropGroundHeight &ground, double scale, bool follow_ground,
                   double max_slope_degrees, Vec3 &position, Vec3 &angles)
{
    if (f.base.empty())
        return PropSeat::Seated;
    Vec3 seat = position, turned = angles;
    if ((f.lies || follow_ground) && f.base.size() > 2)
    {
        // Least squares plane through the ground under the base: z = a x + b y + c.
        double n = 0, x = 0, y = 0, z = 0, xx = 0, xy = 0, yy = 0, xz = 0, yz = 0;
        const Vec3 yaw{0, angles.y, 0};
        for (const auto &b : f.base)
        {
            const auto q = rotate_prop(b, yaw) * scale;
            const auto h = ground({position.x + q.x, position.y + q.y,
                                   highest_start(position.z, f.height * scale, std::hypot(q.x, q.y), max_slope_degrees)});
            if (!h)
                return PropSeat::NoGround;
            const double up = *h - position.z;
            ++n, x += q.x, y += q.y, z += up, xx += q.x * q.x, xy += q.x * q.y, yy += q.y * q.y, xz += q.x * up,
                yz += q.y * up;
        }
        xx -= x * x / n, xy -= x * y / n, yy -= y * y / n, xz -= x * z / n, yz -= y * z / n;
        if (const double det = xx * yy - xy * xy; det > 1e-9 * xx * yy) // the base is not a line
        {
            const double a = (xz * yy - yz * xy) / det, b = (yz * xx - xz * xy) / det;
            const auto on = prop_angles_on(normalized(Vec3{-a, -b, 1}), angles.y);
            turned = {on.x + angles.x, on.y, on.z + angles.z};
            seat.z = position.z + (z - a * x - b * y) / n;
        }
    }
    seat = seat - rotate_prop({0, 0, f.line}, turned) * scale;
    const auto gap = prop_gap(f, ground, scale, seat, turned, max_slope_degrees);
    if (!gap)
        return PropSeat::NoGround;
    if (*gap > 0 && *gap >= f.height * scale)
        return PropSeat::Buried;
    seat.z -= std::max(0., *gap);
    position = seat, angles = turned;
    return PropSeat::Seated;
}
}
