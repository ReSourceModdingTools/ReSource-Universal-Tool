// Original terrain solidify: underside shell plus skirt walls on open edges. No external implementation copied.
#include "formats/map_terrain.hpp"
#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <numeric>
#include <unordered_map>
namespace rsr::map
{
namespace
{
TerrainPoint sub(TerrainPoint a, TerrainPoint b)
{
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}
TerrainPoint cross(TerrainPoint a, TerrainPoint b)
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
double dot(TerrainPoint a, TerrainPoint b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
TerrainPoint scaled(TerrainPoint a, double s)
{
    return {a.x * s, a.y * s, a.z * s};
}
TerrainPoint sum(TerrainPoint a, TerrainPoint b)
{
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}
TerrainPoint face(const TerrainMesh &m, const TerrainTriangle &t)
{
    const auto &a = m.vertices[t.indices[0]].position;
    return cross(sub(m.vertices[t.indices[1]].position, a), sub(m.vertices[t.indices[2]].position, a));
}
bool unit(TerrainPoint &p)
{
    const auto size = std::sqrt(dot(p, p));
    if (!(size > 1e-10) || !std::isfinite(size))
        return false;
    p = scaled(p, 1 / size);
    return true;
}
}
bool thicken_terrain(const TerrainMesh &input, double thickness, TerrainMesh &output, TerrainThickenStats &stats,
                     std::string &error)
{
    error.clear();
    stats = {};
    if (input.kind != TerrainMeshKind::Surface)
    {
        error = "Only ground surfaces can be thickened, not decals.";
        return false;
    }
    if (!std::isfinite(thickness) || thickness <= 0)
    {
        error = "Thickness must be a positive number.";
        return false;
    }
    if (!validate_terrain(input, error))
        return false;
    const auto vertex_count = input.vertices.size();
    // Weld by exact position so UV seams share one normal and one boundary.
    std::vector<std::uint32_t> weld(vertex_count);
    {
        std::vector<std::uint32_t> sorted(vertex_count);
        std::iota(sorted.begin(), sorted.end(), 0);
        const auto &v = input.vertices;
        std::sort(sorted.begin(), sorted.end(), [&](std::uint32_t a, std::uint32_t b) {
            const auto &p = v[a].position, &q = v[b].position;
            return p.x != q.x ? p.x < q.x : p.y != q.y ? p.y < q.y : p.z != q.z ? p.z < q.z : a < b;
        });
        for (std::size_t first = 0; first < sorted.size();)
        {
            auto end = first + 1;
            const auto &p = v[sorted[first]].position;
            while (end < sorted.size() && v[sorted[end]].position.x == p.x && v[sorted[end]].position.y == p.y &&
                   v[sorted[end]].position.z == p.z)
                ++end;
            for (auto n = first; n < end; ++n)
                weld[sorted[n]] = sorted[first];
            first = end;
        }
    }
    std::vector<TerrainPoint> normals(vertex_count);
    for (const auto &t : input.triangles)
    {
        const auto n = face(input, t);
        for (auto i : t.indices)
            normals[weld[i]] = sum(normals[weld[i]], n);
    }
    for (std::size_t i = 0; i < vertex_count; ++i)
    {
        auto n = normals[weld[i]];
        if (!unit(n))
        {
            n = input.vertices[i].normal;
            if (!unit(n))
            {
                error = "A terrain point has no usable surface direction.";
                return false;
            }
        }
        normals[i] = n;
    }
    // Open edges on the welded surface, kept with the winding of their one triangle.
    struct Edge
    {
        std::uint32_t a, b, triangle;
    };
    std::vector<Edge> open;
    {
        std::vector<std::pair<std::uint64_t, std::uint32_t>> keys;
        keys.reserve(input.triangles.size() * 3);
        for (std::uint32_t t = 0; t < input.triangles.size(); ++t)
            for (unsigned j = 0; j < 3; ++j)
            {
                auto a = weld[input.triangles[t].indices[j]], b = weld[input.triangles[t].indices[(j + 1) % 3]];
                if (a > b)
                    std::swap(a, b);
                keys.push_back({(std::uint64_t(a) << 32) | b, t * 3 + j});
            }
        std::sort(keys.begin(), keys.end());
        for (std::size_t first = 0; first < keys.size();)
        {
            auto end = first + 1;
            while (end < keys.size() && keys[end].first == keys[first].first)
                ++end;
            if (end - first == 1)
            {
                const auto t = keys[first].second / 3, j = keys[first].second % 3;
                const auto &tri = input.triangles[t];
                open.push_back({tri.indices[j], tri.indices[(j + 1) % 3], t});
            }
            first = end;
        }
    }
    const auto limit = std::size_t((std::numeric_limits<std::uint32_t>::max)());
    if (vertex_count * 2 + open.size() * 4 > limit)
    {
        error = "The thickened terrain would exceed the terrain vertex index range.";
        return false;
    }
    TerrainMesh next = input;
    next.vertices.reserve(vertex_count * 2 + open.size() * 4);
    next.triangles.reserve(input.triangles.size() * 2 + open.size() * 2);
    auto bottom_of = [&](std::uint32_t i) {
        return sub(input.vertices[i].position, scaled(normals[i], thickness));
    };
    for (std::size_t i = 0; i < vertex_count; ++i)
    {
        auto v = input.vertices[i];
        v.position = bottom_of(std::uint32_t(i));
        v.normal = scaled(normals[i], -1);
        v.lightmap_uv = {-1.f, -1.f};
        v.water_depth = -1.f;
        v.tangent = {}; // the underside faces the other way: derived again from its own triangles
        next.vertices.push_back(v);
    }
    for (const auto &t : input.triangles)
    {
        auto flipped = t;
        flipped.indices = {t.indices[0] + std::uint32_t(vertex_count), t.indices[2] + std::uint32_t(vertex_count),
                           t.indices[1] + std::uint32_t(vertex_count)};
        // A fold flips the underside triangle to face the same way as the top it copies.
        if (dot(face(next, flipped), face(input, t)) > 0)
            ++stats.folded_triangles;
        next.triangles.push_back(flipped);
    }
    // Walls at the top's own texel density (world units per texture repeat).
    double world_area = 0, uv_area = 0, edge_length = 0;
    for (const auto &t : input.triangles)
    {
        const auto n = face(input, t);
        world_area += std::sqrt(dot(n, n));
        const auto &a = input.vertices[t.indices[0]].uv, &b = input.vertices[t.indices[1]].uv,
                   &c = input.vertices[t.indices[2]].uv;
        uv_area += std::abs((b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]));
        for (unsigned j = 0; j < 3; ++j)
        {
            const auto e = sub(input.vertices[t.indices[(j + 1) % 3]].position, input.vertices[t.indices[j]].position);
            edge_length += std::sqrt(dot(e, e));
        }
    }
    double density = uv_area > 0 && std::isfinite(uv_area) ? std::sqrt(world_area / uv_area) : 0;
    if (!(density > 0) || !std::isfinite(density))
        density = edge_length / double(input.triangles.size() * 3); // no UVs: one repeat per average edge
    // Chain open edges head to tail so neighbouring wall pieces share vertices (smooth rim, continuous U).
    std::unordered_multimap<std::uint32_t, std::size_t> outgoing;
    outgoing.reserve(open.size());
    for (std::size_t e = 0; e < open.size(); ++e)
        outgoing.emplace(weld[open[e].a], e);
    std::vector<std::uint8_t> used(open.size());
    std::vector<TerrainPoint> wall_normal(open.size());
    for (std::size_t e = 0; e < open.size(); ++e)
    {
        const auto ta = input.vertices[open[e].a].position, tb = input.vertices[open[e].b].position;
        const auto ba = bottom_of(open[e].a), bb = bottom_of(open[e].b);
        wall_normal[e] = sum(cross(sub(ba, ta), sub(tb, ta)), cross(sub(ba, tb), sub(bb, tb)));
    }
    auto add_pair = [&](std::uint32_t source, double u, TerrainPoint normal) {
        if (!unit(normal))
            normal = scaled(normals[source], -1);
        const auto top = std::uint32_t(next.vertices.size());
        auto v = input.vertices[source];
        v.normal = normal;
        v.lightmap_uv = {-1.f, -1.f};
        v.water_depth = -1.f;
        v.tangent = {}; // a wall has its own UVs
        v.uv = {u, 0};
        next.vertices.push_back(v);
        v.position = bottom_of(source);
        v.uv = {u, thickness / density};
        next.vertices.push_back(v);
        return top;
    };
    auto wall = [&](std::size_t e, std::uint32_t a, std::uint32_t b) {
        auto t = input.triangles[open[e].triangle];
        t.indices = {a, a + 1, b};
        next.triangles.push_back(t);
        t.indices = {b, a + 1, b + 1};
        next.triangles.push_back(t);
    };
    std::unordered_multimap<std::uint32_t, std::size_t> incoming;
    incoming.reserve(open.size());
    for (std::size_t e = 0; e < open.size(); ++e)
        incoming.emplace(weld[open[e].b], e);
    auto single = [](const std::unordered_multimap<std::uint32_t, std::size_t> &map, std::uint32_t key,
                     std::size_t &out) {
        const auto range = map.equal_range(key);
        if (range.first == range.second || std::next(range.first) != range.second)
            return false;
        out = range.first->second;
        return true;
    };
    for (std::size_t start = 0; start < open.size(); ++start)
    {
        if (used[start])
            continue;
        // Walk back to the chain head so an open chain starts at its real end (a closed loop stops at start).
        auto head = start;
        for (std::size_t steps = 0; steps < open.size(); ++steps)
        {
            std::size_t previous{}, check{};
            const auto joint = weld[open[head].a];
            if (!single(incoming, joint, previous) || used[previous] || previous == start ||
                !single(outgoing, joint, check) || check != head)
                break;
            head = previous;
        }
        std::vector<std::size_t> chain{head};
        used[head] = 1;
        for (;;)
        {
            std::size_t following{}, check{};
            const auto end = weld[open[chain.back()].b];
            if (!single(outgoing, end, following) || used[following] || !single(incoming, end, check) ||
                check != chain.back())
                break;
            used[following] = 1;
            chain.push_back(following);
        }
        std::size_t closing{}, check{};
        const bool closed = single(outgoing, weld[open[chain.back()].b], closing) && closing == chain.front() &&
                            single(incoming, weld[open[chain.front()].a], check) && check == chain.back();
        auto length = [&](std::size_t e) {
            const auto d = sub(input.vertices[open[e].b].position, input.vertices[open[e].a].position);
            return std::sqrt(dot(d, d)) / density;
        };
        double u = 0;
        auto first_normal = wall_normal[chain.front()];
        if (closed)
            first_normal = sum(first_normal, wall_normal[chain.back()]);
        auto current = add_pair(open[chain.front()].a, u, first_normal);
        for (std::size_t k = 0; k < chain.size(); ++k)
        {
            const auto e = chain[k];
            u += length(e);
            std::uint32_t after;
            if (k + 1 < chain.size())
                after = add_pair(open[e].b, u, sum(wall_normal[e], wall_normal[chain[k + 1]]));
            else
                after = add_pair(open[e].b, u, closed ? first_normal : wall_normal[e]);
            wall(e, current, after);
            current = after;
        }
    }
    stats.boundary_edges = open.size();
    if (!validate_terrain(next, error))
    {
        error = "Thickened terrain is invalid (" + error + "). Try a different thickness.";
        return false;
    }
    output = std::move(next);
    return true;
}
}
