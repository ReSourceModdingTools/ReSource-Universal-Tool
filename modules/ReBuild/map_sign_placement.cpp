#include "modules/ReBuild/map_sign_placement.hpp"
#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
namespace rsr::map
{
namespace
{
constexpr double touching = 1e-6; // rounding of sums of map coordinates, not a distance
bool apart(double low_a, double high_a, double low_b, double high_b)
{
    return high_a <= low_b + touching || high_b <= low_a + touching;
}
// Every sign asks this of all the land of a map, so it ends at the first side that decides and calls nothing.
bool clear_of(const ScatterSurfaceTriangle &t, double x0, double y0, double x1, double y1)
{
    const auto beside = [](double a, double b, double c, double low, double high) {
        return std::max(std::max(a, b), c) <= low + touching || high <= std::min(std::min(a, b), c) + touching;
    };
    return beside(t.a.x, t.b.x, t.c.x, x0, x1) || beside(t.a.y, t.b.y, t.c.y, y0, y1);
}
// Highest point of the part of a triangle inside the square.
std::optional<double> top_inside(const ScatterSurfaceTriangle &t, double x0, double y0, double x1, double y1)
{
    if (clear_of(t, x0, y0, x1, y1))
        return {};
    std::vector<Vec3> shape{t.a, t.b, t.c};
    const auto cut = [&](auto inside) { // `inside`: signed distance to an edge of the square, positive in it
        std::vector<Vec3> out;
        for (std::size_t i = 0; i < shape.size(); ++i)
        {
            const Vec3 a = shape[i], b = shape[(i + 1) % shape.size()];
            const double da = inside(a), db = inside(b);
            if (da >= 0)
                out.push_back(a);
            if ((da >= 0) != (db >= 0))
                out.push_back(a + (b - a) * (da / (da - db)));
        }
        shape = std::move(out);
    };
    cut([&](const Vec3 &p) { return p.x - x0; });
    cut([&](const Vec3 &p) { return x1 - p.x; });
    cut([&](const Vec3 &p) { return p.y - y0; });
    cut([&](const Vec3 &p) { return y1 - p.y; });
    std::optional<double> top;
    for (const auto &p : shape)
        top = std::max(top.value_or(p.z), p.z);
    return top;
}
SignScene near_part(const SignScene &all, double x0, double y0, double x1, double y1)
{
    SignScene out;
    out.floor = all.floor;
    for (const auto &b : all.solid)
        if (!apart(b.low.x, b.high.x, x0, x1) && !apart(b.low.y, b.high.y, y0, y1))
            out.solid.push_back(b);
    for (const auto &t : all.land)
        if (!clear_of(t, x0, y0, x1, y1))
            out.land.push_back(t);
    return out;
}
struct Square
{
    SignScene scene;
    double highest{}; // of its land
};
// True when a solid cuts the sign wherever the ground is between the floor and the highest land.
bool blocked_at_any_height(const Square &square, const SignPanel &p, double x, double y)
{
    const auto &[s, highest] = square;
    const double half = p.width / 2;
    return std::any_of(s.solid.begin(), s.solid.end(), [&](const SignBox &b) {
        return !apart(b.low.x, b.high.x, x - half, x + half) && !apart(b.low.y, b.high.y, y - half, y + half) &&
               b.low.z < square.scene.floor + p.top - touching && b.high.z > square.highest + p.bottom + touching;
    });
}
} // namespace
double sign_ground(const SignScene &s, const SignPanel &p, double x, double y)
{
    const double half = p.width / 2;
    std::optional<double> top;
    for (const auto &t : s.land)
        if (const auto z = top_inside(t, x - half, y - half, x + half, y + half))
            top = std::max(top.value_or(*z), *z);
    return std::max(top.value_or(s.floor), s.floor);
}
std::vector<std::size_t> sign_overlaps(const SignScene &s, const SignPanel &p, Vec3 at)
{
    const double half = p.width / 2;
    std::vector<std::size_t> out;
    for (std::size_t i = 0; i < s.solid.size(); ++i)
    {
        const auto &b = s.solid[i];
        if (!apart(b.low.x, b.high.x, at.x - half, at.x + half) && !apart(b.low.y, b.high.y, at.y - half, at.y + half) &&
            !apart(b.low.z, b.high.z, at.z + p.bottom, at.z + p.top))
            out.push_back(i);
    }
    return out;
}
bool sign_buried(const SignScene &s, const SignPanel &p, Vec3 at)
{
    return sign_ground(s, p, at.x, at.y) > at.z + p.bottom + touching;
}
Vec3 place_sign_at(const SignScene &all, const SignPanel &p, const SignBox &content)
{
    const double half = p.width / 2, room = p.reach + p.width;
    const auto s = near_part(all, content.low.x - room, content.low.y - room, content.high.x + room, content.high.y + room);
    const Vec3 want{(content.low.x + content.high.x) / 2, content.low.y - half, 0};
    // Only the part of the scene a sign in 1 square of the ground can touch is looked at.
    std::map<std::pair<double, double>, Square> squares;
    const auto around = [&](double x, double y) -> const Square & {
        const double column = std::floor(x / p.width), row = std::floor(y / p.width);
        const auto [found, added] = squares.try_emplace({column, row});
        if (added)
        {
            auto &[scene, highest] = found->second;
            scene = near_part(s, column * p.width - half, row * p.width - half, (column + 1) * p.width + half,
                              (row + 1) * p.width + half);
            highest = scene.floor;
            for (const auto &t : scene.land)
                highest = std::max({highest, t.a.z, t.b.z, t.c.z});
        }
        return found->second;
    };
    // The nearest free place touches something, or lies straight in front of or beside the wanted one.
    std::vector<double> xs{want.x, content.low.x - half, content.high.x + half}, ys{want.y, content.high.y + half};
    for (const auto &b : s.solid)
    {
        xs.insert(xs.end(), {b.low.x - half, b.high.x + half});
        ys.insert(ys.end(), {b.low.y - half, b.high.y + half});
    }
    const auto by_distance = [&](std::vector<double> &v, double from, double low, double high) {
        std::erase_if(v, [&](double a) { return a < low - p.reach || a > high + p.reach; });
        std::sort(v.begin(), v.end(), [&](double a, double b) { return std::abs(a - from) < std::abs(b - from); });
        v.erase(std::unique(v.begin(), v.end()), v.end());
    };
    by_distance(xs, want.x, content.low.x, content.high.x);
    by_distance(ys, want.y, content.low.y, content.high.y);
    for (const bool front : {true, false})
    {
        std::optional<Vec3> best;
        double nearest = HUGE_VAL;
        for (const double y : ys)
        {
            const double dy = std::abs(y - want.y);
            if (dy >= nearest)
                break;
            if (front && y > want.y + touching)
                continue;
            for (const double x : xs)
            {
                const double away = std::hypot(x - want.x, dy);
                if (away >= nearest)
                    break;
                // Readable from the content itself.
                const double gap = std::hypot(std::max({content.low.x - x, x - content.high.x, 0.}),
                                              std::max({content.low.y - y, y - content.high.y, 0.}));
                if (gap > p.reach)
                    continue;
                // Its own content is in the scene too, but a volume that is not drawn is only in `content`.
                if (!apart(content.low.x, content.high.x, x - half, x + half) &&
                    !apart(content.low.y, content.high.y, y - half, y + half))
                    continue;
                const auto &square = around(x, y);
                const auto &close = square.scene;
                if (blocked_at_any_height(square, p, x, y))
                    continue; // no need to measure the ground
                const Vec3 at{x, y, sign_ground(close, p, x, y)};
                if (sign_overlaps(close, p, at).empty())
                    best = at, nearest = away;
            }
        }
        if (best)
            return *best;
    }
    // Everything around is taken: above the content, and above whatever hangs over it. No ground hides its lower part there.
    Vec3 at{want.x, (content.low.y + content.high.y) / 2, 0};
    auto whole = p;
    if (whole.sunk > 0)
        whole.bottom = -whole.sunk;
    at.z = std::max(sign_ground(all, p, at.x, at.y), content.high.z - whole.bottom);
    for (auto hit = sign_overlaps(all, whole, at); !hit.empty(); hit = sign_overlaps(all, whole, at))
        for (const auto i : hit)
            at.z = std::max(at.z, all.solid[i].high.z - whole.bottom);
    return at;
}
} // namespace rsr::map
