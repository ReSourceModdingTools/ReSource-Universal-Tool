#include "visibility.hpp"

namespace npci::spatial
{
std::uint64_t VisibilityMap::pair(PolyKey a, PolyKey b)
{
    return static_cast<std::uint64_t>(std::min(a, b)) << 32 | std::max(a, b);
}

Sight VisibilityMap::known(PolyKey from, PolyKey to) const
{
    if (from == to)
        return Sight::full; // a polygon is flat and convex
    const auto found = pairs_.find(pair(from, to));
    return found == pairs_.end() ? Sight::unknown : found->second;
}

void VisibilityMap::put(PolyKey from, PolyKey to, Sight sight)
{
    if (from == to || sight == Sight::unknown || !pairs_.emplace(pair(from, to), sight).second)
        return;
    for (const PolyKey key : {from, to})
    {
        auto& [seen, all] = counts_[key];
        seen += sight != Sight::none ? 1u : 0u;
        ++all;
    }
}

Sight VisibilityMap::look(const NavSource& nav, TraceSource& traces, const Body& body, PolyKey from, PolyKey to)
{
    const Sight before = known(from, to);
    if (before != Sight::unknown)
        return before;
    const NavPolygon* const a = nav.polygon(from);
    const NavPolygon* const b = nav.polygon(to);
    if (!a || !b)
        return Sight::unknown;
    // Middle to middle, and from each middle to the 2 rims of the other polygon across the line between them.
    const Vec3 across = left_of(normalized(flat(b->centre - a->centre)));
    const auto rim = [&](const NavPolygon& polygon, float sign) {
        return closest_on_polygon(polygon.centre + across * (polygon.radius * sign), polygon);
    };
    const std::pair<Vec3, Vec3> lines[] = {{a->centre, b->centre},
                                           {a->centre, rim(*b, 1)},
                                           {a->centre, rim(*b, -1)},
                                           {rim(*a, 1), b->centre},
                                           {rim(*a, -1), b->centre}};
    int clear = 0, count = 0;
    for (const auto& [start, end] : lines)
    {
        ++count;
        if (traces.clear(raised(start, body.standing_eye), raised(end, body.standing_eye), Ray::sight))
            ++clear;
    }
    const Sight sight = clear == 0 ? Sight::none : (clear == count ? Sight::full : Sight::some);
    put(from, to, sight);
    return sight;
}

void VisibilityMap::forget(const NavSource& nav, const Vec3& centre, float radius)
{
    for (auto it = pairs_.begin(); it != pairs_.end();)
    {
        const PolyKey low = static_cast<PolyKey>(it->first >> 32), high = static_cast<PolyKey>(it->first);
        const NavPolygon* const a = nav.polygon(low);
        const NavPolygon* const b = nav.polygon(high);
        const bool touched = !a || !b ||
                             distance_2d(centre, closest_on_segment(centre, a->centre, b->centre)) <=
                                 radius + std::max(a->radius, b->radius);
        if (!touched)
        {
            ++it;
            continue;
        }
        for (const PolyKey key : {low, high})
        {
            auto& [seen, all] = counts_[key];
            seen -= it->second != Sight::none ? 1u : 0u;
            --all;
        }
        it = pairs_.erase(it);
    }
}

void VisibilityMap::clear()
{
    pairs_.clear();
    counts_.clear();
}

std::size_t VisibilityMap::size() const
{
    return pairs_.size();
}

std::vector<VisibilityMap::Row> VisibilityMap::rows() const
{
    std::vector<Row> result;
    result.reserve(pairs_.size());
    for (const auto& [key, sight] : pairs_)
        result.push_back({static_cast<PolyKey>(key >> 32), static_cast<PolyKey>(key), sight});
    std::sort(result.begin(), result.end(),
              [](const Row& x, const Row& y) { return x.a != y.a ? x.a < y.a : x.b < y.b; });
    return result;
}

float VisibilityMap::openness(PolyKey polygon) const
{
    const auto found = counts_.find(polygon);
    return found == counts_.end() || found->second.second == 0
               ? 0.0f
               : static_cast<float>(found->second.first) / static_cast<float>(found->second.second);
}

std::vector<Reveal> reveals(ExposureTracer& exposure, const std::vector<Vec3>& way, const std::vector<Vec3>& points,
                            const Body& body, const More& more)
{
    std::vector<Reveal> result;
    std::vector<char> seen(points.size(), 0);
    const float total = polyline_length(way);
    if (body.radius <= 0 || way.empty())
        return result;
    for (float at = 0;; at = std::min(at + body.radius * 2, total))
    {
        const Vec3 feet = along_polyline(way, at);
        for (std::size_t i = 0; i < points.size(); ++i)
        {
            if (seen[i])
                continue;
            if (!go_on(more))
                return result;
            if (!exposure.clear_line(raised(feet, body.standing_eye), raised(points[i], body.crouched_eye),
                                     Ray::sight))
                continue;
            seen[i] = 1;
            result.push_back({at, feet, points[i]});
        }
        if (at >= total)
            return result;
    }
}
} // namespace npci::spatial
