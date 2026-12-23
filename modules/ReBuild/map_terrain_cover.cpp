// SPDX-License-Identifier: MIT
#include "formats/map_terrain_cover.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <tuple>
#include <utility>
namespace rsr::map
{
namespace
{
using Polygon = std::vector<Vec3>;
// Points this close are 1 point in the float32 positions the game draws with (the terrain overlap check uses the same).
double tolerance_at(const Polygon &points)
{
    double magnitude = 1;
    for (const auto &p : points)
        magnitude = std::max({magnitude, std::abs(p.x), std::abs(p.y), std::abs(p.z)});
    return magnitude * double(std::numeric_limits<float>::epsilon()) * 4;
}
double distance_to_line(Vec3 p, Vec3 a, Vec3 b)
{
    const auto along = b - a;
    const double size = length(along);
    return size > 0 ? length(cross(along, p - a)) / size : length(p - a);
}
// Joins the triangles of 1 plane, wound around `normal`, into few convex polygons.
std::vector<Polygon> convex_parts(const std::vector<std::array<Vec3, 3>> &triangles, Vec3 normal, double tolerance)
{
    using Ring = std::vector<std::uint32_t>;
    std::map<std::tuple<double, double, double>, std::uint32_t> ids;
    std::vector<Vec3> points;
    std::vector<Ring> rings;
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::size_t> edges; // directed edge -> ring
    const auto link = [&](std::size_t ring) {
        const auto &r = rings[ring];
        for (std::size_t i = 0; i < r.size(); ++i)
            edges[{r[i], r[(i + 1) % r.size()]}] = ring;
    };
    const auto unlink = [&](std::size_t ring) {
        const auto &r = rings[ring];
        for (std::size_t i = 0; i < r.size(); ++i)
            if (const auto it = edges.find({r[i], r[(i + 1) % r.size()]}); it != edges.end() && it->second == ring)
                edges.erase(it);
    };
    for (const auto &t : triangles)
    {
        Ring ring;
        for (const auto &p : t)
        {
            const auto [it, added] = ids.emplace(std::tuple{p.x, p.y, p.z}, std::uint32_t(points.size()));
            if (added)
                points.push_back(p);
            ring.push_back(it->second);
        }
        rings.push_back(std::move(ring));
        link(rings.size() - 1);
    }
    // Both rings around the edge a[i] -> a[i + 1], which b holds the other way at j; empty when that is not convex.
    const auto joined = [&](const Ring &a, std::size_t i, const Ring &b, std::size_t j) {
        Ring out;
        for (std::size_t n = 1; n <= a.size(); ++n)
            out.push_back(a[(i + n) % a.size()]);
        for (std::size_t n = 2; n < b.size(); ++n)
            out.push_back(b[(j + n) % b.size()]);
        // The seam's ends are the only corners that changed: a[i + 1] is out[0], a[i] is out[a.size() - 1].
        for (const auto at : {a.size() - 1, std::size_t(0)})
        {
            const auto p = points[out[(at + out.size() - 1) % out.size()]], q = points[out[at]],
                       r = points[out[(at + 1) % out.size()]];
            if (length(r - p) <= tolerance)
                return Ring{};
            if (distance_to_line(q, p, r) <= tolerance)
                out.erase(out.begin() + std::ptrdiff_t(at));
            else if (dot(cross(q - p, r - q), normal) <= 0)
                return Ring{};
        }
        return out.size() < 3 ? Ring{} : out;
    };
    for (bool changed = true; changed;)
    {
        changed = false;
        for (std::size_t ring = 0; ring < rings.size(); ++ring)
            for (std::size_t i = 0; i < rings[ring].size();)
            {
                const auto from = rings[ring][i], to = rings[ring][(i + 1) % rings[ring].size()];
                const auto other = edges.find({to, from});
                Ring both;
                if (other != edges.end() && other->second != ring)
                {
                    const auto &b = rings[other->second];
                    both = joined(rings[ring], i, b, std::size_t(std::find(b.begin(), b.end(), to) - b.begin()));
                }
                if (both.empty())
                {
                    ++i;
                    continue;
                }
                const auto gone = other->second;
                unlink(gone);
                unlink(ring);
                rings[gone].clear();
                rings[ring] = std::move(both);
                link(ring);
                changed = true;
                i = 0;
            }
    }
    std::vector<Polygon> out;
    for (const auto &ring : rings)
        if (!ring.empty())
        {
            auto &polygon = out.emplace_back();
            for (const auto id : ring)
                polygon.push_back(points[id]);
        }
    return out;
}
// Takes the convex `cover` out of the convex `piece`; what is left goes to `rest`. False: they do not overlap.
bool subtract(const Polygon &piece, const Polygon &cover, Vec3 normal, double tolerance, std::vector<Polygon> &rest)
{
    std::vector<Polygon> outside;
    auto inside = piece;
    for (std::size_t i = 0; i < cover.size(); ++i)
    {
        const auto a = cover[i], out = normalized(cross(cover[(i + 1) % cover.size()] - a, normal));
        std::vector<double> d(inside.size());
        bool in = false, over = false;
        for (std::size_t k = 0; k < inside.size(); ++k)
        {
            d[k] = dot(out, inside[k] - a);
            if (std::abs(d[k]) <= tolerance)
                d[k] = 0;
            in |= d[k] < 0;
            over |= d[k] > 0;
        }
        if (!in)
            return false;
        if (!over)
            continue;
        Polygon keep, left;
        for (std::size_t k = 0; k < inside.size(); ++k)
        {
            const auto next = (k + 1) % inside.size();
            if (d[k] <= 0)
                keep.push_back(inside[k]);
            if (d[k] >= 0)
                left.push_back(inside[k]);
            if ((d[k] < 0 && d[next] > 0) || (d[k] > 0 && d[next] < 0))
            {
                const auto p = inside[k] + (inside[next] - inside[k]) * (d[k] / (d[k] - d[next]));
                keep.push_back(p);
                left.push_back(p);
            }
        }
        outside.push_back(std::move(left));
        inside = std::move(keep);
    }
    for (auto &polygon : outside)
        rest.push_back(std::move(polygon));
    return true;
}
}
TerrainCovers::Box TerrainCovers::box_of(const Vec3 *points, std::size_t count)
{
    constexpr double infinity = std::numeric_limits<double>::infinity();
    Box box{{infinity, infinity, infinity}, {-infinity, -infinity, -infinity}};
    for (std::size_t i = 0; i < count; ++i)
    {
        const std::array<double, 3> p{points[i].x, points[i].y, points[i].z};
        for (std::size_t axis = 0; axis < 3; ++axis)
        {
            box.low[axis] = std::min(box.low[axis], p[axis]);
            box.high[axis] = std::max(box.high[axis], p[axis]);
        }
    }
    return box;
}
TerrainCovers::TerrainCovers(const std::vector<TerrainMesh> &terrains,
                             const std::function<bool(const std::string &)> &opaque)
{
    for (const auto &terrain : terrains)
    {
        if (terrain.kind != TerrainMeshKind::Surface)
            continue;
        std::vector<char> solid;
        for (const auto &name : terrain.materials)
            solid.push_back(opaque(name));
        const bool layered = !terrain.material_layers.empty(),
                   layers_solid = std::all_of(terrain.material_layers.begin(), terrain.material_layers.end(), opaque);
        for (const auto &t : terrain.triangles)
        {
            if (layered ? !layers_solid : t.material >= solid.size() || !solid[t.material])
                continue;
            auto &corners = triangles_.emplace_back();
            for (std::size_t i = 0; i < 3; ++i)
            {
                const auto &p = terrain.vertices[t.indices[i]].position;
                corners[i] = {p.x, p.y, p.z};
            }
        }
    }
    if (triangles_.empty())
        return;
    nodes_.push_back({{}, 0, std::uint32_t(triangles_.size())});
    for (std::size_t n = 0; n < nodes_.size(); ++n)
    {
        const auto begin = nodes_[n].begin, end = nodes_[n].end;
        const auto box = nodes_[n].box = box_of(triangles_[begin].data(), std::size_t(end - begin) * 3);
        std::size_t axis = 0;
        for (std::size_t i = 1; i < 3; ++i)
            if (box.high[i] - box.low[i] > box.high[axis] - box.low[axis])
                axis = i;
        if (end - begin <= 8) // triangles per leaf: speed only
            continue;
        const auto key = [&](const std::array<Vec3, 3> &t) {
            const auto of = [&](Vec3 p) { return axis == 0 ? p.x : axis == 1 ? p.y : p.z; };
            return of(t[0]) + of(t[1]) + of(t[2]);
        };
        const auto middle = begin + (end - begin) / 2;
        std::nth_element(triangles_.begin() + begin, triangles_.begin() + middle, triangles_.begin() + end,
                         [&](const auto &a, const auto &b) { return key(a) < key(b); });
        nodes_[n].left = std::uint32_t(nodes_.size());
        nodes_[n].right = nodes_[n].left + 1;
        nodes_.push_back({{}, begin, middle});
        nodes_.push_back({{}, middle, end});
    }
}
bool TerrainCovers::cut(const std::vector<Vec3> &face, Vec3 normal, std::vector<std::array<Vec3, 3>> &rest) const
{
    if (nodes_.empty() || face.size() < 3)
        return false;
    const double tolerance = tolerance_at(face), plane = dot(normal, face[0]);
    const auto box = box_of(face.data(), face.size());
    std::vector<std::array<Vec3, 3>> flat;
    std::vector<std::uint32_t> pending{0};
    while (!pending.empty())
    {
        const auto &node = nodes_[pending.back()];
        pending.pop_back();
        bool apart = false;
        for (std::size_t axis = 0; axis < 3; ++axis)
            apart |= node.box.low[axis] > box.high[axis] + tolerance || node.box.high[axis] < box.low[axis] - tolerance;
        if (apart)
            continue;
        if (node.left)
        {
            pending.push_back(node.left);
            pending.push_back(node.right);
            continue;
        }
        for (auto i = node.begin; i < node.end; ++i)
        {
            const auto &t = triangles_[i];
            if (std::all_of(t.begin(), t.end(),
                            [&](Vec3 p) { return std::abs(dot(normal, p) - plane) <= tolerance; }) &&
                dot(cross(t[1] - t[0], t[2] - t[0]), normal) > 0)
                flat.push_back(t);
        }
    }
    if (flat.empty())
        return false;
    std::vector<Polygon> pieces{face};
    bool covered = false;
    for (const auto &cover : convex_parts(flat, normal, tolerance))
    {
        std::vector<Polygon> next;
        for (auto &piece : pieces)
            if (subtract(piece, cover, normal, tolerance, next))
                covered = true;
            else
                next.push_back(std::move(piece));
        pieces = std::move(next);
    }
    if (!covered)
        return false;
    // Every point on an edge of a piece becomes a corner of it, so neighbours share their whole border.
    Polygon points;
    for (const auto &t : flat)
        points.insert(points.end(), t.begin(), t.end());
    for (const auto &piece : pieces)
        points.insert(points.end(), piece.begin(), piece.end());
    const auto order = [](Vec3 a, Vec3 b) { return std::tie(a.x, a.y, a.z) < std::tie(b.x, b.y, b.z); };
    std::sort(points.begin(), points.end(), order);
    points.erase(std::unique(points.begin(), points.end(),
                             [](Vec3 a, Vec3 b) { return a.x == b.x && a.y == b.y && a.z == b.z; }),
                 points.end());
    std::vector<std::array<Vec3, 3>> made;
    for (const auto &piece : pieces)
    {
        Polygon ring;
        for (std::size_t i = 0; i < piece.size(); ++i)
        {
            const auto a = piece[i], b = piece[(i + 1) % piece.size()];
            const double size = length(b - a);
            ring.push_back(a);
            if (size <= tolerance)
                continue;
            const auto along = (b - a) * (1 / size);
            std::vector<std::pair<double, Vec3>> on;
            for (const auto &p : points)
                if (const double at = dot(p - a, along);
                    at > tolerance && at < size - tolerance && distance_to_line(p, a, b) <= tolerance)
                    on.push_back({at, p});
            std::sort(on.begin(), on.end(), [](const auto &x, const auto &y) { return x.first < y.first; });
            double last = 0;
            for (const auto &[at, p] : on)
                if (at - last > tolerance)
                {
                    ring.push_back(p);
                    last = at;
                }
        }
        const auto add = [&](Vec3 a, Vec3 b, Vec3 c) {
            const double longest = std::max({length(b - a), length(c - b), length(a - c)});
            // Thinner than the positions the game stores: nothing would be drawn.
            if (length(cross(b - a, c - a)) > tolerance * longest)
                made.push_back({a, b, c});
        };
        if (ring.size() == piece.size())
        {
            for (std::size_t k = 1; k + 1 < ring.size(); ++k)
                add(ring[0], ring[k], ring[k + 1]);
            continue;
        }
        Vec3 middle{};
        for (const auto &p : piece)
            middle = middle + p * (1. / double(piece.size()));
        for (std::size_t k = 0; k < ring.size(); ++k)
            add(middle, ring[k], ring[(k + 1) % ring.size()]);
    }
    rest = std::move(made);
    return true;
}
}
