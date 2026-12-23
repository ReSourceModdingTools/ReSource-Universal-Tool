// Original six-halfspace byte encoder and independent traversal validator.
#include "modules/ReBuild/map_cell_box_classifier.hpp"
#include "foundation/map_parallel.hpp"
#include <algorithm>
#include <limits>
#include <array>
#include <bit>
#include <cmath>
#include <stdexcept>
namespace rsr::map
{
namespace
{
void need(bool good, const char *why)
{
    if (!good)
        throw std::runtime_error(why);
}
std::array<double, 3> xyz(Vec3 p)
{
    return {p.x, p.y, p.z};
}
std::uint32_t word(std::span<const std::uint8_t> b, std::size_t p)
{
    need(p <= b.size() && b.size() - p >= 4, "Truncated cell-box DWORD");
    return std::uint32_t(b[p]) | std::uint32_t(b[p + 1]) << 8 | std::uint32_t(b[p + 2]) << 16 |
           std::uint32_t(b[p + 3]) << 24;
}
float scalar(std::span<const std::uint8_t> b, std::size_t p)
{
    return std::bit_cast<float>(word(b, p));
}
void append(std::vector<std::uint8_t> &b, std::uint32_t n)
{
    for (unsigned i = 0; i < 4; ++i)
        b.push_back(std::uint8_t(n >> (i * 8)));
}
void put(std::vector<std::uint8_t> &b, std::size_t p, std::uint32_t n)
{
    for (unsigned i = 0; i < 4; ++i)
        b.at(p + i) = std::uint8_t(n >> (i * 8));
}
void real(std::vector<std::uint8_t> &b, float n)
{
    append(b, std::bit_cast<std::uint32_t>(n == 0 ? 0.f : n));
}
void bounds(CompileBounds b, bool positive)
{
    const auto lo = xyz(b.minimum), hi = xyz(b.maximum);
    for (unsigned a = 0; a < 3; ++a)
        need(std::isfinite(lo[a]) && std::isfinite(hi[a]) && std::abs(lo[a]) <= std::numeric_limits<float>::max() && std::abs(hi[a]) <= std::numeric_limits<float>::max() &&
                 double(float(lo[a])) == lo[a] && double(float(hi[a])) == hi[a] &&
                 (positive ? lo[a] < hi[a] : lo[a] <= hi[a]),
             "Cell-box bounds must be ordered finite native float32 coordinates");
}
void options(std::span<const std::uint8_t> existing, const CellBoxClassifierOptions &o)
{
    const auto budget = map_memory_budget(o.byte_budget);
    need(budget >= 4096 && existing.size() % 16 == 0 && existing.size() <= budget &&
             96 + 104 <= budget - existing.size(),
         "Cell-box plane/node bytes exceed their admitted profile");
    for (std::size_t p = 0; p < existing.size(); p += 4)
        need(std::isfinite(scalar(existing, p)), "Existing cell-box plane prefix contains nonfinite fields");
    bounds(o.world_bounds, false);
    bounds(o.box_bounds, true);
    need(o.inside_cell <= 65535 && o.outside_cell <= 65535 && o.inside_cell != o.outside_cell,
         "Cell-box identities must be distinct bounded cell IDs");
    const auto a = xyz(o.world_bounds.minimum), b = xyz(o.world_bounds.maximum), lo = xyz(o.box_bounds.minimum),
               hi = xyz(o.box_bounds.maximum), camera = xyz(o.box_camera);
    // The six halfspaces route only box points inside; everything else stays in the outside
    // cell, so the world root may touch, overlap or enclose the box. It must keep some
    // region outside the box, or the outside cell would own no space at all.
    bool outside = false;
    for (unsigned i = 0; i < 3; ++i)
    {
        outside |= a[i] < lo[i] || hi[i] < b[i];
        need(std::isfinite(camera[i]) && std::abs(camera[i]) <= std::numeric_limits<float>::max() && double(float(camera[i])) > lo[i] &&
                 double(float(camera[i])) < hi[i],
             "Cell-box camera must stay strictly inside after float32 packing");
    }
    need(outside, "Cell-box box encloses the whole world region; the outside cell would own no space");
}
}
bool make_cell_box_classifier(std::span<const std::uint8_t> existing, const CellBoxClassifierOptions &o,
                              CellBoxClassifier &output, std::string &error)
{
    error.clear();
    try
    {
        options(existing, o);
        CellBoxClassifier next;
        next.options = o;
        next.first_appended_plane = std::uint32_t(existing.size() / 16);
        next.planes.assign(existing.begin(), existing.end());
        next.planes.reserve(existing.size() + 96);
        const auto lo = xyz(o.box_bounds.minimum), hi = xyz(o.box_bounds.maximum);
        for (unsigned face = 0; face < 6; ++face)
        {
            const unsigned axis = face / 2;
            const float sign = face & 1 ? -1.f : 1.f;
            for (unsigned a = 0; a < 3; ++a)
                real(next.planes, a == axis ? sign : 0.f);
            real(next.planes, float((face & 1 ? -hi[axis] : lo[axis])));
        }
        next.nodes.resize(13 * 8);
        std::size_t node = 0;
        for (unsigned face = 0; face < 6; ++face)
        {
            const auto child = face * 2 + 1;
            put(next.nodes, node * 8, next.first_appended_plane + face);
            put(next.nodes, node * 8 + 4, child);
            put(next.nodes, (child + 1) * 8, 0xffffffff);
            put(next.nodes, (child + 1) * 8 + 4, o.outside_cell);
            node = child;
        }
        put(next.nodes, node * 8, 0xffffffff);
        put(next.nodes, node * 8 + 4, o.inside_cell);
        if (!validate_cell_box_classifier(existing, next, error))
            return false;
        output = std::move(next);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool validate_cell_box_classifier(std::span<const std::uint8_t> existing, const CellBoxClassifier &plan,
                                  std::string &error)
{
    error.clear();
    try
    {
        options(existing, plan.options);
        need(plan.first_appended_plane == existing.size() / 16 && plan.planes.size() == existing.size() + 96 &&
                 std::equal(existing.begin(), existing.end(), plan.planes.begin()) && plan.nodes.size() == 104,
             "Cell-box plan changed the plane prefix or bounded record counts");
        const auto lo = xyz(plan.options.box_bounds.minimum), hi = xyz(plan.options.box_bounds.maximum);
        std::array<bool, 13> visited{};
        std::array<bool, 6> used{};
        std::uint32_t index = 0;
        for (unsigned depth = 0; depth < 6; ++depth)
        {
            need(index < 13 && !visited[index], "Cell-box classifier repeats an internal node");
            visited[index] = true;
            const auto plane = word(plan.nodes, index * 8), child = word(plan.nodes, index * 8 + 4);
            need(plane >= plan.first_appended_plane && plane - plan.first_appended_plane < 6 && child < 12 &&
                     child != index && child + 1 != index,
                 "Cell-box internal plane/paired children invalid");
            const auto face = plane - plan.first_appended_plane;
            need(!used[face], "Cell-box classifier repeats or omits a halfspace");
            used[face] = true;
            for (unsigned axis = 0; axis < 3; ++axis)
                need(scalar(plan.planes, std::size_t(plane) * 16 + axis * 4) ==
                         (axis == face / 2 ? (face & 1 ? -1.f : 1.f) : 0.f),
                     "Cell-box plane normal differs from its explicit AABB");
            need(scalar(plan.planes, std::size_t(plane) * 16 + 12) == float(face & 1 ? -hi[face / 2] : lo[face / 2]),
                 "Cell-box plane distance/sign differs from its explicit AABB");
            need(!visited[child + 1] && word(plan.nodes, (child + 1) * 8) == 0xffffffff &&
                     word(plan.nodes, (child + 1) * 8 + 4) == plan.options.outside_cell,
                 "Cell-box negative halfspace does not terminate outside");
            visited[child + 1] = true;
            index = child;
        }
        need(index < 13 && !visited[index] && word(plan.nodes, index * 8) == 0xffffffff &&
                 word(plan.nodes, index * 8 + 4) == plan.options.inside_cell,
             "Cell-box positive intersection lacks its inside terminal");
        visited[index] = true;
        need(std::all_of(visited.begin(), visited.end(), [](bool p) { return p; }),
             "Cell-box classifier has unreachable rows");
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool query_cell_box_classifier(std::span<const std::uint8_t> planes, std::span<const std::uint8_t> nodes, Vec3 point,
                               std::uint32_t &output, std::string &error)
{
    error.clear();
    try
    {
        need(planes.size() % 16 == 0 && planes.size() <= 64u * 1024u * 1024u && nodes.size() % 8 == 0 && nodes.size() &&
                 nodes.size() <= 4096 * 8,
             "Cell-box query plane/node extent exceeds bounded profile");
        auto p = xyz(point);
        for (auto &v : p)
        {
            need(std::isfinite(v) && std::abs(v) <= std::numeric_limits<float>::max(), "Cell-box query position is nonfinite or outside float32 range");
            v = double(float(v));
        }
        std::array<bool, 4096> seen{};
        std::uint32_t index = 0;
        for (unsigned depth = 0; depth < 64; ++depth)
        {
            need(index < nodes.size() / 8 && !seen[index], "Cell-box query cycle, depth or node extent invalid");
            seen[index] = true;
            const auto plane = word(nodes, index * 8), child = word(nodes, index * 8 + 4);
            if (plane == 0xffffffff)
            {
                output = child;
                return true;
            }
            need(plane < planes.size() / 16, "Cell-box query plane index exceeds table");
            double distance = -double(scalar(planes, std::size_t(plane) * 16 + 12));
            for (unsigned axis = 0; axis < 3; ++axis)
                distance += double(scalar(planes, std::size_t(plane) * 16 + axis * 4)) * p[axis];
            need(std::isfinite(distance) && child < nodes.size() / 8 && nodes.size() / 8 - child >= 2,
                 "Cell-box query plane/paired children invalid");
            index = child + (distance < 0 ? 1u : 0u);
        }
        throw std::runtime_error("Cell-box query depth budget exceeded");
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
