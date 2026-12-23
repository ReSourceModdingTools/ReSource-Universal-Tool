#include "modules/ReBuild/map_stair_ramp.hpp"
#include "formats/map_spawn_markers.hpp"
#include "modules/ReBuild/map_tool_contents.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>

namespace rsr::map
{
namespace
{
double &axis_of(Vec3 &v, int axis)
{
    return axis ? v.y : v.x;
}
double axis_of(const Vec3 &v, int axis)
{
    return axis ? v.y : v.x;
}
// A box whose top slopes from high.z down to low.z at its start.
Brush ramp_brush(Vec3 low, Vec3 high, int axis, bool upward)
{
    auto brush = make_box(0, low, high, stair_rules().ramp_material);
    if (brush.faces.size() != 6)
        return {};
    // Faces of make_box: low x, high x, low y, high y, bottom, top.
    const double start = axis_of(upward ? low : high, axis);
    for (auto &p : brush.faces.back().points)
        if (axis_of(p, axis) == start)
            p.z = low.z;
    brush.faces.erase(brush.faces.begin() + axis * 2 + (upward ? 0 : 1));
    return brush;
}
} // namespace
std::vector<Brush> stair_ramps(std::span<const CompileBounds> boxes, bool walkable_steps)
{
    std::vector<Brush> out;
    const auto &rules = stair_rules();
    const double floor_normal = spawn_markers::profile().check.min_floor_normal;
    if (rules.ramp_material.empty() || !(floor_normal > 0))
        return out;
    // Positions end up as float32 in the map file, so values closer than its rounding are the same place.
    double extent = 1;
    for (const auto &box : boxes)
        for (const double v : {box.minimum.x, box.minimum.y, box.minimum.z, box.maximum.x, box.maximum.y, box.maximum.z})
            extent = std::max(extent, std::abs(v));
    const double slack = 8 * double(std::numeric_limits<float>::epsilon()) * extent;
    const auto same = [&](double a, double b) { return std::abs(a - b) <= slack; };
    const auto below = [&](double a, double b) { return a < b - slack; };
    constexpr auto none = (std::numeric_limits<std::size_t>::max)();
    for (const int axis : {0, 1})
        for (const bool upward : {true, false})
        {
            const int across = 1 - axis;
            // Distance along the climb.
            const auto front = [&](std::size_t i) {
                return upward ? axis_of(boxes[i].minimum, axis) : -axis_of(boxes[i].maximum, axis);
            };
            const auto back = [&](std::size_t i) {
                return upward ? axis_of(boxes[i].maximum, axis) : -axis_of(boxes[i].minimum, axis);
            };
            const auto top = [&](std::size_t i) { return boxes[i].maximum.z; };
            const auto depth = [&](std::size_t i) { return back(i) - front(i); };
            std::vector<std::size_t> order(boxes.size());
            for (std::size_t i = 0; i < order.size(); ++i)
                order[i] = i;
            std::stable_sort(order.begin(), order.end(), [&](auto a, auto b) { return front(a) < front(b); });
            // The box each one steps up to: it starts where this one ends and is at least as wide.
            std::vector<std::size_t> next(boxes.size(), none);
            for (std::size_t i = 0; i < boxes.size(); ++i)
            {
                const double end = back(i);
                auto at = std::partition_point(order.begin(), order.end(),
                                               [&](auto j) { return below(front(j), end); });
                for (; at != order.end() && same(front(*at), end); ++at)
                {
                    const auto j = *at;
                    if (j != i && below(top(i), top(j)) && !below(top(i), boxes[j].minimum.z) &&
                        !(walkable_steps && below(rules.step_height, top(j) - top(i))) &&
                        !below(axis_of(boxes[i].minimum, across), axis_of(boxes[j].minimum, across)) &&
                        !below(axis_of(boxes[j].maximum, across), axis_of(boxes[i].maximum, across)) &&
                        (next[i] == none || top(j) < top(next[i])))
                        next[i] = j;
                }
            }
            std::vector<char> climbed(boxes.size()), landing(boxes.size());
            for (const auto start : order)
            {
                if (climbed[start] || next[start] == none)
                    continue;
                // The end of a flight is the floor of the next one, not its first step.
                auto first = landing[start] ? next[start] : start;
                if (next[first] == none)
                    continue;
                if (first == start && next[next[first]] != none && below(depth(next[first]), depth(first)))
                    continue; // a platform in front of the first step
                const double tread = depth(first), rise = top(next[first]) - top(first);
                if (first != start && !same(rise, top(first) - top(start)))
                    continue;
                auto last = first;
                climbed[start] = 1;
                do
                {
                    climbed[last] = 1;
                    last = next[last];
                } while (next[last] != none && same(depth(last), tread) && same(top(next[last]) - top(last), rise));
                landing[last] = 1;
                // Boxes that were not made as stairs are only taken for a flight when the rise repeats.
                if (walkable_steps && next[first] == last)
                    continue;
                if (tread / std::hypot(tread, rise) <= floor_normal)
                    continue;
                Vec3 low = boxes[first].minimum, high = boxes[first].maximum;
                low.z = top(first) - rise;
                high.z = top(last);
                const double toe = front(first) - tread, end = front(last);
                axis_of(low, axis) = upward ? toe : -end;
                axis_of(high, axis) = upward ? end : -toe;
                if (auto brush = ramp_brush(low, high, axis, upward); !brush.faces.empty())
                    out.push_back(std::move(brush));
            }
        }
    return out;
}
} // namespace rsr::map
