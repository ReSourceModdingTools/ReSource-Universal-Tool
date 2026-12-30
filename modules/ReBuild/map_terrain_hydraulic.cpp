#include "modules/ReBuild/map_terrain_hydraulic.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <utility>

namespace rsr::map
{
namespace
{
constexpr auto absent = std::numeric_limits<std::uint32_t>::max();
struct Cell
{
    std::uint8_t count{}, missing{};
};
struct Edge
{
    std::uint32_t a{}, b{};
    bool operator<(const Edge &r) const { return a < r.a || (a == r.a && b < r.b); }
    bool operator==(const Edge &) const = default;
};
struct Node
{
    double height{}, water{}, sediment{}, water_next{}, sediment_next{}, flow{}, slope{};
    bool editable{};
};
bool finite(double v, double lo, double hi)
{
    return std::isfinite(v) && v >= lo && v <= hi;
}
std::uint64_t random_word(std::uint64_t &state)
{
    state += 0x9e3779b97f4a7c15ull;
    auto x = state;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}
bool uniform(const std::vector<double> &axis)
{
    if (axis.size() < 3)
        return false;
    double step = axis[1] - axis[0];
    if (!finite(step, 1e-6, HUGE_VAL))
        return false;
    for (std::size_t i = 2; i < axis.size(); ++i)
        if (std::abs((axis[i] - axis[i - 1]) - step) > step * 1e-8)
            return false;
    return true;
}
}
bool erode_terrain_hydraulic(const TerrainMesh &input, const HydraulicErosionOptions &o, TerrainMesh &output,
                             HydraulicErosionStats &stats, std::string &error)
{
    error.clear();
    auto fail = [&](const char *why) {
        error = why;
        return false;
    };
    if (!o.iterations || !finite(o.rainfall, 0, HUGE_VAL) || !finite(o.flow_rate, .001, .95) ||
        !finite(o.evaporation, 0, 1) ||
        !finite(o.sediment_capacity, HydraulicErosionLimits::min_sediment_capacity, HUGE_VAL) ||
        !finite(o.erosion_rate, .001, 1) || !finite(o.deposition_rate, .001, 1) ||
        !finite(o.max_height_change, HydraulicErosionLimits::min_height_change, HUGE_VAL) || !o.work_budget ||
        !o.memory_budget)
        return fail("Hydraulic settings exceed admitted iteration, physical parameter or work/memory limits.");
    if (o.footprint && (!finite(o.center.x, -HUGE_VAL, HUGE_VAL) || !finite(o.center.y, -HUGE_VAL, HUGE_VAL) ||
                        !finite(o.radius, .001, HUGE_VAL)))
        return fail("Hydraulic footprint requires a finite XY center and positive bounded radius.");
    const auto n = input.vertices.size(), t = input.triangles.size();
    if (input.kind != TerrainMeshKind::Surface || n < 9 || t < 8)
        return fail("Hydraulic erosion requires a bounded Surface heightfield with at least 3 by 3 vertices.");
    // Deliberately conservative simultaneous input/output/scratch accounting. No
    // source-sized allocations occur before this preflight.
    std::size_t memory = n * (2 * sizeof(TerrainVertex) + sizeof(Node) + 160) +
                         t * (2 * sizeof(TerrainTriangle) + 3 * sizeof(Edge) + 16);
    for (const auto &name : input.materials)
    {
        if (memory > SIZE_MAX - name.size())
            return fail("Hydraulic material text exceeds memory limits.");
        memory += name.size();
    }
    if (memory > o.memory_budget)
        return fail("Hydraulic heightfield exceeds the configured scratch/output memory budget.");
    const std::size_t estimate = n * (std::size_t(o.iterations) * 16 + 96) + t * 96;
    if (estimate > o.work_budget)
        return fail(
            "Hydraulic heightfield and iterations exceed the configured work budget; reduce iterations or terrain "
            "resolution.");
    auto canceled = [&]() {
        return o.cancel && o.cancel->load(std::memory_order_relaxed);
    };
    if (canceled())
        return fail("Hydraulic erosion canceled before changing terrain.");
    if (!validate_terrain(input, error))
        return false;
    std::vector<double> xs, ys;
    xs.reserve(n);
    ys.reserve(n);
    for (std::size_t i = 0; i < n; ++i)
    {
        const auto &p = input.vertices[i].position;
        if (!finite(p.x, -HUGE_VAL, HUGE_VAL) || !finite(p.y, -HUGE_VAL, HUGE_VAL) || !finite(p.z, -HUGE_VAL, HUGE_VAL))
            return fail("Hydraulic vertex coordinates exceed editor limits.");
        xs.push_back(p.x);
        ys.push_back(p.y);
    }
    auto ordered = [](std::vector<double> &a) {
        std::sort(a.begin(), a.end());
        a.erase(std::unique(a.begin(), a.end()), a.end());
    };
    ordered(xs);
    ordered(ys);
    if (!uniform(xs) || !uniform(ys))
        return fail("Hydraulic erosion requires uniformly spaced, axis-aligned XY heightfield coordinates.");
    const auto nx = xs.size(), ny = ys.size();
    std::vector<std::uint32_t> grid(nx * ny, absent), gx(n), gy(n);
    for (std::size_t i = 0; i < n; ++i)
    {
        const auto &p = input.vertices[i].position;
        auto x = std::lower_bound(xs.begin(), xs.end(), p.x) - xs.begin(),
             y = std::lower_bound(ys.begin(), ys.end(), p.y) - ys.begin();
        auto &slot = grid[y * nx + x];
        if (slot != absent)
            return fail(
                "Hydraulic heightfield has duplicate XY vertices or an ambiguous overhang; seams are not welded.");
        slot = std::uint32_t(i);
        gx[i] = std::uint32_t(x);
        gy[i] = std::uint32_t(y);
    }
    std::vector<Cell> cells((nx - 1) * (ny - 1));
    std::vector<Edge> edges;
    edges.reserve(t * 3);
    std::vector<std::uint8_t> boundary(n), used(n);
    for (std::size_t j = 0; j < t; ++j)
    {
        if (!(j & 255) && canceled())
            return fail("Hydraulic erosion canceled during heightfield validation.");
        const auto &tri = input.triangles[j];
        auto a = tri.indices[0], b = tri.indices[1], c = tri.indices[2];
        auto lx = std::min({gx[a], gx[b], gx[c]}), hx = std::max({gx[a], gx[b], gx[c]}),
             ly = std::min({gy[a], gy[b], gy[c]}), hy = std::max({gy[a], gy[b], gy[c]});
        if (hx != lx + 1 || hy != ly + 1)
            return fail(
                "Hydraulic heightfield contains non-cell triangles; refine or rebuild a regular terrain grid first.");
        unsigned mask = 0;
        for (auto id : tri.indices)
        {
            mask |= 1u << ((gx[id] - lx) + 2 * (gy[id] - ly));
            used[id] = 1;
        }
        unsigned missing = 0;
        while (missing < 4 && (mask & (1u << missing)))
            ++missing;
        if (missing == 4)
            return fail("Hydraulic cell triangle has repeated corners.");
        const auto &p = input.vertices[a].position;
        const auto &q = input.vertices[b].position;
        const auto &r = input.vertices[c].position;
        if ((q.x - p.x) * (r.y - p.y) - (q.y - p.y) * (r.x - p.x) <= 0)
            return fail("Hydraulic heightfield requires consistently upward-facing cell triangles.");
        auto &cell = cells[ly * (nx - 1) + lx];
        if (cell.count >= 2)
            return fail("Hydraulic heightfield has duplicate or overlapping cell triangles.");
        if (cell.count && ((cell.missing ^ missing) != 3))
            return fail("Hydraulic cell halves do not form one complete square.");
        cell.missing = std::uint8_t(missing);
        ++cell.count;
        for (unsigned k = 0; k < 3; ++k)
        {
            auto u = tri.indices[k], v = tri.indices[(k + 1) % 3];
            if (u > v)
                std::swap(u, v);
            edges.push_back({u, v});
        }
    }
    for (const auto &cell : cells)
        if (cell.count == 1)
            return fail("Hydraulic heightfield has a partial cell; only complete-cell holes are supported.");
    for (auto u : used)
        if (!u)
            return fail("Hydraulic heightfield contains unused vertices with ambiguous water connectivity.");
    std::sort(edges.begin(), edges.end());
    for (std::size_t i = 0; i < edges.size();)
    {
        auto end = i + 1;
        while (end < edges.size() && edges[end] == edges[i])
            ++end;
        if (end - i > 2)
            return fail("Hydraulic heightfield has a nonmanifold edge.");
        if (end - i == 1)
            boundary[edges[i].a] = boundary[edges[i].b] = 1;
        i = end;
    }
    std::vector<std::array<std::uint32_t, 4>> neighbours(n);
    for (auto &row : neighbours)
        row.fill(absent);
    std::vector<Node> nodes(n);
    HydraulicErosionStats result;
    result.work = estimate;
    const double spacing[] = {xs[1] - xs[0], xs[1] - xs[0], ys[1] - ys[0], ys[1] - ys[0]};
    for (std::size_t i = 0; i < n; ++i)
    {
        const auto &p = input.vertices[i].position;
        nodes[i].height = p.z;
        nodes[i].editable =
            !boundary[i] && (!o.footprint || std::hypot(p.x - o.center.x, p.y - o.center.y) <= o.radius);
        result.boundary_vertices += boundary[i] != 0;
        result.editable_vertices += nodes[i].editable;
    }
    // An indexed edge is required, not just nearby XY coordinates. Thus water
    // never bridges a hole or disconnected tile, even when coordinates touch.
    for (const auto &edge : edges)
    {
        auto a = edge.a, b = edge.b;
        if (!nodes[a].editable || !nodes[b].editable)
            continue;
        if (gy[a] == gy[b])
        {
            if (gx[a] > gx[b])
                std::swap(a, b);
            neighbours[a][1] = b;
            neighbours[b][0] = a;
        }
        else if (gx[a] == gx[b])
        {
            if (gy[a] > gy[b])
                std::swap(a, b);
            neighbours[a][3] = b;
            neighbours[b][2] = a;
        }
    }
    std::uint64_t rng = o.seed;
    for (unsigned iteration = 0; iteration < o.iterations; ++iteration)
    {
        if (canceled())
            return fail("Hydraulic erosion canceled; original terrain retained.");
        for (auto &node : nodes)
        {
            if (node.editable)
            {
                double rain = .5 + double(random_word(rng) >> 11) * 0x1.0p-53;
                node.water += o.rainfall * rain;
                result.max_water = std::max(result.max_water, node.water);
            }
            node.water_next = node.water;
            node.sediment_next = node.sediment;
            node.flow = node.slope = 0;
        }
        for (std::size_t i = 0; i < n; ++i)
        {
            if (!(i & 255) && canceled())
                return fail("Hydraulic erosion canceled during water transport.");
            auto &node = nodes[i];
            if (!node.editable || node.water <= 0)
                continue;
            double drops[4]{}, total = 0;
            for (unsigned k = 0; k < 4; ++k)
                if (neighbours[i][k] != absent)
                {
                    const auto &dest = nodes[neighbours[i][k]];
                    drops[k] = std::max(0., node.height + node.water - dest.height - dest.water);
                    total += drops[k];
                    node.slope = std::max(node.slope, std::max(0., node.height - dest.height) / spacing[k]);
                }
            if (total <= 1e-15)
                continue;
            double sent = std::min(node.water * o.flow_rate, total * .25);
            node.flow = sent;
            node.water_next -= sent;
            double sediment_sent = node.sediment * (sent / node.water);
            node.sediment_next -= sediment_sent;
            for (unsigned k = 0; k < 4; ++k)
                if (drops[k] > 0)
                {
                    auto &dest = nodes[neighbours[i][k]];
                    double fraction = drops[k] / total;
                    dest.water_next += sent * fraction;
                    dest.sediment_next += sediment_sent * fraction;
                }
        }
        for (std::size_t i = 0; i < n; ++i)
        {
            auto &node = nodes[i];
            if (!node.editable)
                continue;
            node.water = std::max(0., node.water_next) * (1 - o.evaporation);
            node.sediment = std::max(0., node.sediment_next);
            double capacity = o.sediment_capacity * node.flow * node.slope;
            if (node.sediment > capacity)
            {
                double deposit = (node.sediment - capacity) * o.deposition_rate;
                node.height += deposit;
                node.sediment -= deposit;
                result.deposited += deposit;
            }
            else
            {
                double available = std::max(0., node.height - (input.vertices[i].position.z - o.max_height_change));
                double erosion = std::min((capacity - node.sediment) * o.erosion_rate, available);
                node.height -= erosion;
                node.sediment += erosion;
                result.eroded += erosion;
            }
            if (!finite(node.height, -HUGE_VAL, HUGE_VAL) || !finite(node.water, 0, HUGE_VAL) ||
                !finite(node.sediment, 0, HUGE_VAL))
                return fail("Hydraulic simulation exceeded numeric limits; reduce rainfall, capacity or iterations.");
        }
        result.iterations = iteration + 1;
    }
    long double before = 0, after = 0;
    for (std::size_t i = 0; i < n; ++i)
    {
        auto &node = nodes[i];
        if (node.editable)
        {
            node.height += node.sediment;
            result.deposited += node.sediment;
            node.sediment = 0;
        }
        double old = input.vertices[i].position.z;
        if (!finite(node.height, -HUGE_VAL, HUGE_VAL) || std::abs(node.height - old) > o.max_height_change + 1e-8)
            return fail(
                "Hydraulic result exceeds maximum height change; reduce iterations, rainfall or sediment capacity.");
        before += old;
        after += node.height;
        if (node.height != old)
            ++result.changed_vertices;
    }
    result.height_sum_error = double(after - before);
    if (std::abs(result.height_sum_error) > 1e-7 * std::max(1., result.eroded))
        return fail("Hydraulic sediment conservation check failed; terrain was not changed.");
    if (canceled())
        return fail("Hydraulic erosion canceled before publishing terrain.");
    TerrainMesh next = input;
    for (std::size_t i = 0; i < n; ++i)
        next.vertices[i].position.z = nodes[i].height;
    if (result.changed_vertices)
    {
        std::vector<Vec3> normals(n);
        for (const auto &tri : next.triangles)
        {
            const auto &p = next.vertices[tri.indices[0]].position;
            const auto &q = next.vertices[tri.indices[1]].position;
            const auto &r = next.vertices[tri.indices[2]].position;
            auto normal = cross(Vec3{q.x - p.x, q.y - p.y, q.z - p.z}, Vec3{r.x - p.x, r.y - p.y, r.z - p.z});
            for (auto id : tri.indices)
                normals[id] = normals[id] + normal;
        }
        for (std::size_t i = 0; i < n; ++i)
        {
            double size = length(normals[i]);
            if (!finite(size, 1e-20, 1e30))
                return fail("Hydraulic result has an invalid derived normal.");
            auto normal = normals[i] * (1 / size);
            next.vertices[i].normal = {normal.x, normal.y, normal.z};
        }
    }
    if (canceled())
        return fail("Hydraulic erosion canceled before publishing terrain.");
    if (!validate_terrain(next, error))
        return false;
    output = std::move(next);
    stats = result;
    return true;
}
bool erode_selected_terrain_hydraulic(Editor &editor, const HydraulicErosionOptions &options,
                                      HydraulicErosionStats &stats, std::string &error)
{
    error.clear();
    if (editor.selection().size() != 1)
    {
        error = "Select exactly one Surface terrain layer for hydraulic erosion.";
        return false;
    }
    auto id = editor.selection().front();
    const auto &layers = editor.document().terrains;
    auto found = std::find_if(layers.begin(), layers.end(), [&](const auto &t) { return t.id == id; });
    if (found == layers.end())
    {
        error = "Hydraulic erosion selection is not a terrain layer.";
        return false;
    }
    // Paint that ends at a face edge gives a point 1 vertex per side. Water runs over the point, so the copies are
    // 1 vertex while it erodes.
    TerrainMesh welded = *found;
    std::vector<std::uint32_t> vertex_of(welded.vertices.size());
    {
        std::map<std::array<double, 8>, std::uint32_t> points;
        std::vector<TerrainVertex> kept;
        for (std::size_t i = 0; i < welded.vertices.size(); ++i)
        {
            const auto &v = welded.vertices[i];
            const auto [at, made] = points.try_emplace({v.position.x, v.position.y, v.position.z, v.normal.x, v.normal.y,
                                                        v.normal.z, v.uv[0], v.uv[1]},
                                                       std::uint32_t(kept.size()));
            if (made)
                kept.push_back(v);
            vertex_of[i] = at->second;
        }
        if (kept.size() != welded.vertices.size())
        {
            welded.vertices = std::move(kept);
            for (auto &triangle : welded.triangles)
                for (auto &index : triangle.indices)
                    index = vertex_of[index];
        }
    }
    TerrainMesh result;
    HydraulicErosionStats next;
    if (!erode_terrain_hydraulic(welded, options, result, next, error))
        return false;
    if (result.vertices.size() != found->vertices.size())
    {
        TerrainMesh split = *found;
        for (std::size_t i = 0; i < split.vertices.size(); ++i)
        {
            split.vertices[i].position = result.vertices[vertex_of[i]].position;
            split.vertices[i].normal = result.vertices[vertex_of[i]].normal;
        }
        result = std::move(split);
    }
    if (next.changed_vertices)
    {
        if (options.cancel && options.cancel->load(std::memory_order_relaxed))
        {
            error = "Hydraulic erosion canceled before document commit.";
            return false;
        }
        if (!editor.replace_terrain(std::move(result), error))
            return false;
    }
    stats = next;
    return true;
}
}
