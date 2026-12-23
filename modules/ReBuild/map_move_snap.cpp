// Original aggregate movement snapping. No document edits or allocations.
#include "modules/ReBuild/map_move_snap.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#include <tuple>

namespace rsr::map
{
namespace
{
double component(Vec3 p, int axis)
{
    return axis == 0 ? p.x : axis == 1 ? p.y : p.z;
}
void component(Vec3 &p, int axis, double value)
{
    if (axis == 0)
        p.x = value;
    else if (axis == 1)
        p.y = value;
    else
        p.z = value;
}
bool coordinate(double v)
{
    return std::isfinite(v);
}
bool point(Vec3 p)
{
    return coordinate(p.x) && coordinate(p.y) && coordinate(p.z);
}
bool bounds(const MoveSnapBounds &b)
{
    return point(b.minimum) && point(b.maximum) && b.minimum.x <= b.maximum.x && b.minimum.y <= b.maximum.y &&
           b.minimum.z <= b.maximum.z;
}
bool options(const MoveSnapOptions &o, std::string &error)
{
    if (!std::isfinite(o.grid_size) || o.grid_size < 1e-6)
    {
        error = "Move grid size must be finite and at least 0.000001.";
        return false;
    }
    if (!std::isfinite(o.tolerance) || o.tolerance < 0)
    {
        error = "Move snap tolerance must be finite and not negative.";
        return false;
    }
    if (!o.work_budget)
    {
        error = "Move snap work budget must admit at least one step.";
        return false;
    }
    return true;
}
std::array<double, 3> anchors(const MoveSnapBounds &b, int axis)
{
    double lo = component(b.minimum, axis), hi = component(b.maximum, axis);
    return {lo, std::midpoint(lo, hi), hi};
}
bool shifted(const MoveSnapBounds &source, Vec3 delta, MoveSnapBounds &out)
{
    out = {source.id, source.minimum + delta, source.maximum + delta};
    return point(delta) && bounds(out);
}
bool source_valid(const MoveSnapBounds &b, Vec3 d, const MoveSnapOptions &o, std::string &error)
{
    if (!bounds(b) || b.id > max_object_id || !point(d))
    {
        error = "Move source bounds, ID or delta are invalid or not finite.";
        return false;
    }
    return options(o, error);
}
}
bool solve_move_snap(const MoveSnapBounds &selection, Vec3 desired_delta, std::span<const MoveSnapBounds> targets,
                     const MoveSnapOptions &o, Vec3 &result, std::string &error)
{
    if (!source_valid(selection, desired_delta, o, error))
        return false;
    const std::size_t estimated = 32 + targets.size() * (o.objects ? 40u : 1u);
    if (estimated > o.work_budget)
    {
        error = "Move snapping exceeds its work budget.";
        return false;
    }
    for (const auto &target : targets)
        if (!target.id || target.id > max_object_id || !bounds(target))
        {
            error = "Move target bounds or ID are invalid or not finite.";
            return false;
        }
    Vec3 delta = desired_delta;
    if (o.grid)
        for (int axis = 0; axis < 3; ++axis)
            if (o.axes[axis])
            {
                double origin = component(selection.minimum, axis), desired = origin + component(delta, axis);
                double snapped = std::round(desired / o.grid_size) * o.grid_size;
                component(delta, axis, snapped - origin);
            }
    MoveSnapBounds candidate;
    if (!shifted(selection, delta, candidate))
    {
        error = "Grid-snapped move exceeds coordinate limits.";
        return false;
    }
    if (o.objects)
        for (int axis = 0; axis < 3; ++axis)
            if (o.axes[axis])
            {
                bool found = false;
                double best_correction{};
                std::tuple<double, ObjectId, int, int, double> best{};
                auto selected = anchors(candidate, axis);
                for (const auto &target : targets)
                {
                    if (selection.id && selection.id == target.id)
                        continue;
                    bool overlap = true;
                    for (int other = 0; other < 3; ++other)
                        if (other != axis)
                        {
                            if (component(candidate.maximum, other) < component(target.minimum, other) - o.tolerance ||
                                component(target.maximum, other) < component(candidate.minimum, other) - o.tolerance)
                            {
                                overlap = false;
                                break;
                            }
                        }
                    if (!overlap)
                        continue;
                    auto positions = anchors(target, axis);
                    for (int a = 0; a < 3; ++a)
                        for (int b = 0; b < 3; ++b)
                        {
                            double correction = positions[b] - selected[a];
                            if (std::abs(correction) > o.tolerance)
                                continue;
                            auto key = std::tuple{std::abs(correction), target.id, a, b, correction};
                            if (!found || key < best)
                            {
                                found = true;
                                best = key;
                                best_correction = correction;
                            }
                        }
                }
                if (found)
                    component(delta, axis, component(delta, axis) + best_correction);
            }
    MoveSnapBounds final;
    if (!shifted(selection, delta, final))
    {
        error = "Object-snapped move exceeds coordinate limits.";
        return false;
    }
    result = delta;
    error.clear();
    return true;
}
bool align_move_to_plane(const MoveSnapBounds &selection, Vec3 desired_delta, Vec3 normal, double distance,
                         const MoveSnapOptions &o, Vec3 &result, std::string &error)
{
    if (!source_valid(selection, desired_delta, o, error))
        return false;
    if (o.work_budget < 64)
    {
        error = "Plane move exceeds its work budget.";
        return false;
    }
    if (!point(normal) || !std::isfinite(distance))
    {
        error = "Move contact plane must be finite.";
        return false;
    }
    double largest = std::max({std::abs(normal.x), std::abs(normal.y), std::abs(normal.z)});
    if (largest == 0)
    {
        error = "Move contact plane normal cannot be zero.";
        return false;
    }
    normal = {normal.x / largest, normal.y / largest, normal.z / largest};
    double norm = std::sqrt(dot(normal, normal));
    normal = normal * (1 / norm);
    distance = (distance / largest) / norm;
    if (!coordinate(distance))
    {
        error = "Move contact plane exceeds coordinate limits.";
        return false;
    }
    MoveSnapBounds candidate;
    if (!shifted(selection, desired_delta, candidate))
    {
        error = "Move contact candidate exceeds coordinate limits.";
        return false;
    }
    Vec3 center{std::midpoint(candidate.minimum.x, candidate.maximum.x),
                std::midpoint(candidate.minimum.y, candidate.maximum.y),
                std::midpoint(candidate.minimum.z, candidate.maximum.z)};
    Vec3 half = (candidate.maximum - candidate.minimum) * .5;
    double support = std::abs(normal.x) * half.x + std::abs(normal.y) * half.y + std::abs(normal.z) * half.z;
    Vec3 delta = desired_delta + normal * (distance + support - dot(normal, center));
    if (o.grid)
    {
        int reference = 0;
        if (std::abs(normal.y) < std::abs(normal.x))
            reference = 1;
        if (std::abs(normal.z) < std::abs(component(normal, reference)))
            reference = 2;
        Vec3 seed{};
        component(seed, reference, 1);
        Vec3 u = cross(seed, normal);
        u = u * (1 / std::sqrt(dot(u, u)));
        Vec3 v = cross(normal, u);
        center = center + normal * (distance + support - dot(normal, center));
        double a = dot(center, u), b = dot(center, v);
        delta = delta + u * (std::round(a / o.grid_size) * o.grid_size - a) +
                v * (std::round(b / o.grid_size) * o.grid_size - b);
    }
    MoveSnapBounds final;
    if (!shifted(selection, delta, final))
    {
        error = "Plane-snapped move exceeds coordinate limits.";
        return false;
    }
    result = delta;
    error.clear();
    return true;
}
}
