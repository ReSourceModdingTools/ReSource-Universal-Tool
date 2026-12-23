// Original bounded two-tile seam matching. No external stitching code used.
#include "modules/ReBuild/map_terrain_stitch.hpp"
#include "foundation/map_parallel.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <compare>
#include <new>
#include <limits>
#include <numeric>
#include <stdexcept>

namespace rsr::map
{
namespace
{
// TerrainTriangle indices are u32; memory and work are bounded by the caller's budgets.
constexpr std::size_t max_vertices = std::size_t((std::numeric_limits<std::uint32_t>::max)()),
                      max_triangles = max_vertices;
constexpr auto absent = std::numeric_limits<std::uint32_t>::max();
struct Budget
{
    const TerrainStitchOptions &options;
    std::size_t bytes{}, work{};
    void charge(std::size_t count, std::size_t width)
    {
        if (count > (options.memory_budget - bytes) / width)
            throw std::runtime_error(
                "Terrain stitching exceeds its document staging and scratch memory budget; select smaller tiles");
        bytes += count * width;
    }
    void tick()
    {
        if (work >= options.work_budget)
            throw std::runtime_error(
                "Terrain stitching work budget exceeded; reduce tolerance or use simpler tile boundaries");
        ++work;
        if ((work & 255) == 0 && options.cancel && options.cancel->load(std::memory_order_relaxed))
            throw std::runtime_error("Terrain stitching cancelled");
    }
    void cancel() const
    {
        if (options.cancel && options.cancel->load(std::memory_order_relaxed))
            throw std::runtime_error("Terrain stitching cancelled");
    }
};
void document_budget(const Document &d, Budget &budget)
{
    budget.charge(1, sizeof(Document) + 4096);
    budget.charge(d.entities.capacity(), sizeof(Entity));
    budget.charge(d.terrains.capacity(), sizeof(TerrainMesh));
    for (const auto &e : d.entities)
    {
        budget.charge(e.properties.capacity(), sizeof(std::pair<std::string, std::string>));
        budget.charge(e.brushes.capacity(), sizeof(Brush));
        for (const auto &p : e.properties)
        {
            budget.charge(p.first.capacity() + 1, 1);
            budget.charge(p.second.capacity() + 1, 1);
            budget.charge(1, 128);
        }
        for (const auto &b : e.brushes)
        {
            budget.charge(b.faces.capacity(), sizeof(Face));
            for (const auto &f : b.faces)
            {
                budget.charge(f.material.capacity() + 1, 1);
                budget.charge(1, 64);
            }
        }
    }
    for (const auto &t : d.terrains)
    {
        budget.charge(t.vertices.capacity(), sizeof(TerrainVertex));
        budget.charge(t.triangles.capacity(), sizeof(TerrainTriangle));
        budget.charge(t.materials.capacity(), sizeof(std::string));
        for (const auto &m : t.materials)
        {
            budget.charge(m.capacity() + 1, 1);
            budget.charge(1, 64);
        }
    }
}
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
TerrainPoint midpoint(TerrainPoint a, TerrainPoint b)
{
    return {std::midpoint(a.x, b.x), std::midpoint(a.y, b.y), std::midpoint(a.z, b.z)};
}
bool equal(TerrainPoint a, TerrainPoint b)
{
    return a.x == b.x && a.y == b.y && a.z == b.z;
}
TerrainPoint area(TerrainPoint a, TerrainPoint b, TerrainPoint c)
{
    return cross(sub(b, a), sub(c, a));
}
TerrainPoint packed(TerrainPoint p)
{
    return {double(float(p.x)), double(float(p.y)), double(float(p.z))};
}
std::uint64_t edge_key(std::uint32_t a, std::uint32_t b)
{
    if (a > b)
        std::swap(a, b);
    return (std::uint64_t(a) << 32) | b;
}
struct Edge
{
    std::uint32_t from{}, to{};
};
struct RawEdge
{
    std::uint64_t key{};
    Edge edge;
};
struct Boundary
{
    std::vector<Edge> edges;
    std::vector<std::uint32_t> vertices;
};
Boundary boundary(const TerrainMesh &mesh, Budget &budget)
{
    std::vector<RawEdge> raw;
    raw.reserve(mesh.triangles.size() * 3);
    for (const auto &triangle : mesh.triangles)
        for (unsigned j = 0; j < 3; ++j)
        {
            budget.tick();
            const auto a = triangle.indices[j], b = triangle.indices[(j + 1) % 3];
            raw.push_back({edge_key(a, b), {a, b}});
        }
    std::sort(raw.begin(), raw.end(), [](const auto &a, const auto &b) { return a.key < b.key; });
    Boundary result;
    result.edges.reserve(raw.size());
    std::vector<unsigned char> used(mesh.vertices.size());
    for (std::size_t i = 0; i < raw.size();)
    {
        budget.tick();
        auto end = i + 1;
        while (end < raw.size() && raw[end].key == raw[i].key)
            ++end;
        if (end - i == 1)
        {
            result.edges.push_back(raw[i].edge);
            if (++used[raw[i].edge.from] > 2 || ++used[raw[i].edge.to] > 2)
                throw std::runtime_error("Selected terrain has a branching boundary vertex");
        }
        else if (end - i != 2 || raw[i].edge.from != raw[i + 1].edge.to || raw[i].edge.to != raw[i + 1].edge.from)
            throw std::runtime_error("Selected terrain has a nonmanifold or inconsistently wound indexed edge");
        i = end;
    }
    result.vertices.reserve(mesh.vertices.size());
    for (std::uint32_t i = 0; i < used.size(); ++i)
        if (used[i])
        {
            if (used[i] != 2)
                throw std::runtime_error("Selected terrain has an incomplete boundary chain");
            result.vertices.push_back(i);
        }
    return result;
}
struct Cell
{
    std::int64_t x{}, y{}, z{};
    auto operator<=>(const Cell &) const = default;
};
struct BucketPoint
{
    Cell cell;
    std::uint32_t vertex{};
};
Cell cell(TerrainPoint p, double tolerance)
{
    return {std::int64_t(std::floor(p.x / tolerance)), std::int64_t(std::floor(p.y / tolerance)),
            std::int64_t(std::floor(p.z / tolerance))};
}
const Edge *find_edge(const Boundary &boundary, std::uint32_t a, std::uint32_t b)
{
    const auto key = edge_key(a, b);
    auto found = std::lower_bound(boundary.edges.begin(), boundary.edges.end(), key,
                                  [](const Edge &e, auto k) { return edge_key(e.from, e.to) < k; });
    return found != boundary.edges.end() && edge_key(found->from, found->to) == key ? &*found : nullptr;
}
struct Box
{
    TerrainPoint low, high;
};
Box empty_box()
{
    const double n = std::numeric_limits<double>::infinity();
    return {{n, n, n}, {-n, -n, -n}};
}
void extend(Box &b, TerrainPoint p)
{
    b.low = {std::min(b.low.x, p.x), std::min(b.low.y, p.y), std::min(b.low.z, p.z)};
    b.high = {std::max(b.high.x, p.x), std::max(b.high.y, p.y), std::max(b.high.z, p.z)};
}
struct Node
{
    Box box;
    std::uint32_t left{}, right{}, begin{}, end{};
};
struct EdgeSplit
{
    std::uint64_t key{};
    double t{};
};
// Match only open edges. Interior edges, UV islands and holes remain independent.
// Queries are explicitly charged; pathological rims stop before unbounded work.
std::vector<EdgeSplit> density_splits(const TerrainMesh &samples, const Boundary &sample_boundary,
                                      const TerrainMesh &target, const Boundary &target_boundary, Budget &budget)
{
    std::vector<EdgeSplit> result;
    budget.charge(sample_boundary.vertices.size(), sizeof(EdgeSplit));
    result.reserve(sample_boundary.vertices.size());
    const double squared = budget.options.tolerance * budget.options.tolerance;
    for (auto index : sample_boundary.vertices)
    {
        budget.cancel();
        const auto point = samples.vertices[index].position;
        bool existing = false;
        for (auto other : target_boundary.vertices)
        {
            budget.tick();
            const auto delta = sub(point, target.vertices[other].position);
            if (dot(delta, delta) <= squared)
            {
                existing = true;
                break;
            }
        }
        if (existing)
            continue;
        std::uint64_t candidate = ~std::uint64_t{0};
        double parameter{};
        for (const auto &edge : target_boundary.edges)
        {
            budget.tick();
            const auto a = target.vertices[edge.from].position, b = target.vertices[edge.to].position,
                       direction = sub(b, a);
            const auto length = dot(direction, direction);
            if (length <= 1e-20)
                throw std::runtime_error("Terrain resampling found a collapsed open edge");
            const auto t = dot(sub(point, a), direction) / length;
            if (t <= 0 || t >= 1)
                continue;
            const auto closest = TerrainPoint{a.x + direction.x * t, a.y + direction.y * t, a.z + direction.z * t},
                       delta = sub(point, closest);
            if (dot(delta, delta) > squared)
                continue;
            if (candidate != ~std::uint64_t{0})
                throw std::runtime_error(
                    "Ambiguous terrain resampling: a boundary sample matches multiple open edges; reduce tolerance");
            candidate = edge_key(edge.from, edge.to);
            parameter = edge.from < edge.to ? t : 1 - t;
        }
        if (candidate != ~std::uint64_t{0})
            result.push_back({candidate, parameter});
    }
    std::sort(result.begin(), result.end(),
              [](const auto &a, const auto &b) { return a.key == b.key ? a.t < b.t : a.key < b.key; });
    for (std::size_t i = 1; i < result.size(); ++i)
        if (result[i].key == result[i - 1].key)
        {
            budget.tick();
            const auto direction = sub(target.vertices[std::uint32_t(result[i].key)].position,
                                       target.vertices[std::uint32_t(result[i].key >> 32)].position);
            const auto separation = result[i].t - result[i - 1].t;
            if (separation * separation * dot(direction, direction) <= 4 * squared)
                throw std::runtime_error("Ambiguous terrain resampling: samples are too close for this tolerance");
        }
    return result;
}
TerrainVertex blend_vertex(const TerrainVertex &a, const TerrainVertex &b, double t)
{
    auto blend = [&](double x, double y) {
        return x + (y - x) * t;
    };
    TerrainVertex vertex;
    vertex.position = {blend(a.position.x, b.position.x), blend(a.position.y, b.position.y),
                       blend(a.position.z, b.position.z)};
    vertex.uv = {blend(a.uv[0], b.uv[0]), blend(a.uv[1], b.uv[1])};
    vertex.tangent = blended_tangent(a.tangent, b.tangent, t);
    const auto normal =
        TerrainPoint{blend(a.normal.x, b.normal.x), blend(a.normal.y, b.normal.y), blend(a.normal.z, b.normal.z)};
    const auto size = std::sqrt(dot(normal, normal));
    if (!std::isfinite(size) || size <= 1e-10)
        throw std::runtime_error("Terrain resampling produced an ambiguous interpolated normal");
    vertex.normal = {normal.x / size, normal.y / size, normal.z / size};
    for (unsigned c = 0; c < 4; ++c)
    {
        vertex.color[c] = std::uint8_t(std::clamp(std::lround(blend(a.color[c], b.color[c])), 0l, 255l));
        vertex.material_weights[c] = float(blend(a.material_weights[c], b.material_weights[c]));
    }
    if (!std::isfinite(float(vertex.uv[0])) || !std::isfinite(float(vertex.uv[1])))
        throw std::runtime_error("Terrain resampling UVs exceed engine float precision");
    return vertex;
}
TerrainMesh split_density(const TerrainMesh &source, const std::vector<EdgeSplit> &splits, Budget &budget,
                          TerrainStitchStats &stats)
{
    // At most one extra centroid per split parent, plus every boundary sample.
    const auto extra = splits.size();
    if (source.vertices.size() + extra * 2 > max_vertices || source.triangles.size() + extra * 3 > max_triangles)
        throw std::runtime_error("Terrain boundary resampling exceeds the u32 vertex/triangle index");
    budget.charge(source.vertices.size() + extra * 2, sizeof(TerrainVertex));
    budget.charge(source.triangles.size() + extra * 3, sizeof(TerrainTriangle));
    budget.charge(source.materials.capacity(), sizeof(std::string));
    for (const auto &material : source.materials)
        budget.charge(material.capacity() + 65, 1);
    budget.charge(extra + 3, sizeof(std::uint32_t));
    TerrainMesh output;
    output.id = source.id;
    output.kind = source.kind;
    output.materials = source.materials;
    output.material_layers = source.material_layers;
    output.uv_projection = source.uv_projection;
    output.vertices.reserve(source.vertices.size() + extra * 2);
    output.vertices.insert(output.vertices.end(), source.vertices.begin(), source.vertices.end());
    output.triangles.reserve(source.triangles.size() + extra * 3);
    std::vector<std::uint32_t> polygon;
    polygon.reserve(extra + 3);
    for (const auto &parent : source.triangles)
    {
        budget.tick();
        polygon.clear();
        bool changed = false;
        for (unsigned side = 0; side < 3; ++side)
        {
            const auto from = parent.indices[side], to = parent.indices[(side + 1) % 3];
            polygon.push_back(from);
            const auto key = edge_key(from, to);
            const auto begin = std::lower_bound(splits.begin(), splits.end(), key,
                                                [](const EdgeSplit &split, auto k) { return split.key < k; });
            auto end = begin;
            while (end != splits.end() && end->key == key)
                ++end;
            auto append = [&](const EdgeSplit &split) {
                budget.tick();
                const auto low = std::uint32_t(key >> 32), high = std::uint32_t(key);
                polygon.push_back(std::uint32_t(output.vertices.size()));
                output.vertices.push_back(blend_vertex(source.vertices[low], source.vertices[high], split.t));
                changed = true;
            };
            if (from < to)
            {
                for (auto at = begin; at != end; ++at)
                    append(*at);
            }
            else
            {
                for (auto at = end; at != begin;)
                    append(*--at);
            }
        }
        if (!changed)
        {
            output.triangles.push_back(parent);
            continue;
        }
        // An interior barycentric point lets every inserted collinear edge sample
        // participate without a fan rooted on that same edge (which would degenerate).
        auto center = blend_vertex(source.vertices[parent.indices[0]], source.vertices[parent.indices[1]], .5);
        center = blend_vertex(center, source.vertices[parent.indices[2]], 1. / 3.);
        // Quantize the barycentric color only once. Blending a rounded midpoint
        // again biases channels (including alpha): (0,1,0) must round to 0, not 1.
        for (unsigned channel = 0; channel < 4; ++channel)
        {
            unsigned sum = 0;
            for (auto index : parent.indices)
                sum += source.vertices[index].color[channel];
            center.color[channel] = std::uint8_t((sum + 1) / 3);
        }
        const auto center_index = std::uint32_t(output.vertices.size());
        output.vertices.push_back(center);
        const auto reference =
            area(source.vertices[parent.indices[0]].position, source.vertices[parent.indices[1]].position,
                 source.vertices[parent.indices[2]].position);
        for (std::size_t i = 0; i < polygon.size(); ++i)
        {
            budget.tick();
            const std::array<std::uint32_t, 3> indices = {polygon[i], polygon[(i + 1) % polygon.size()], center_index};
            const auto p = output.vertices[indices[0]].position, q = output.vertices[indices[1]].position,
                       r = center.position;
            const auto next = area(p, q, r), native = area(packed(p), packed(q), packed(r));
            const auto edge_square =
                std::max({dot(sub(q, p), sub(q, p)), dot(sub(r, p), sub(r, p)), dot(sub(r, q), sub(r, q))});
            if (!std::isfinite(dot(next, next)) || dot(next, reference) <= 0 ||
                std::sqrt(dot(next, next)) < edge_square * 1e-6 || dot(native, native) <= 1e-16 ||
                dot(native, reference) <= 0)
                throw std::runtime_error(
                    "Terrain resampling would create a sliver or collapse a triangle at engine float precision");
            output.triangles.push_back({indices, parent.material, parent.gameplay_contents});
        }
    }
    stats.inserted_vertices += output.vertices.size() - source.vertices.size();
    stats.added_triangles += output.triangles.size() - source.triangles.size();
    std::string error;
    if (!validate_terrain(output, error))
        throw std::runtime_error(error);
    return output;
}
void reject_t_junctions(const TerrainMesh &a, const TerrainMesh &b, const Boundary &ba, const Boundary &bb,
                        const std::vector<std::uint32_t> &ma, const std::vector<std::uint32_t> &mb,
                        std::vector<Edge> &seams, Budget &budget)
{
    auto target = [&](std::uint32_t i) {
        return midpoint(a.vertices[i].position, b.vertices[ma[i]].position);
    };
    std::vector<Node> nodes;
    nodes.reserve(seams.size() / 2 + 1);
    auto build = [&](auto &&self, std::uint32_t begin, std::uint32_t end) -> std::uint32_t {
        budget.tick();
        const auto index = std::uint32_t(nodes.size());
        nodes.push_back({empty_box(), 0, 0, begin, end});
        for (auto i = begin; i < end; ++i)
        {
            budget.tick();
            extend(nodes[index].box, target(seams[i].from));
            extend(nodes[index].box, target(seams[i].to));
        }
        if (end - begin <= 8)
            return index;
        const auto bounds = nodes[index].box;
        const auto extent = sub(bounds.high, bounds.low);
        const int axis = extent.x >= extent.y && extent.x >= extent.z ? 0 : extent.y >= extent.z ? 1 : 2;
        auto center = [&](const Edge &edge) {
            auto p = midpoint(target(edge.from), target(edge.to));
            return axis == 0 ? p.x : axis == 1 ? p.y : p.z;
        };
        const auto middle = begin + (end - begin) / 2;
        std::nth_element(seams.begin() + begin, seams.begin() + middle, seams.begin() + end,
                         [&](const auto &x, const auto &y) {
                             const auto cx = center(x), cy = center(y);
                             return cx == cy ? edge_key(x.from, x.to) < edge_key(y.from, y.to) : cx < cy;
                         });
        const auto left = self(self, begin, middle), right = self(self, middle, end);
        nodes[index].left = left;
        nodes[index].right = right;
        return index;
    };
    build(build, 0, std::uint32_t(seams.size()));
    const double radius = budget.options.tolerance, squared = radius * radius;
    auto query = [&](TerrainPoint p) {
        std::array<std::uint32_t, 64> stack{};
        std::size_t size = 1;
        while (size)
        {
            budget.tick();
            const auto &node = nodes[stack[--size]];
            const auto &box = node.box;
            if (p.x < box.low.x - radius || p.x > box.high.x + radius || p.y < box.low.y - radius ||
                p.y > box.high.y + radius || p.z < box.low.z - radius || p.z > box.high.z + radius)
                continue;
            if (node.left || node.right)
            {
                if (size + 2 > stack.size())
                    throw std::runtime_error("Terrain seam hierarchy depth exceeded");
                stack[size++] = node.left;
                stack[size++] = node.right;
                continue;
            }
            for (auto i = node.begin; i < node.end; ++i)
            {
                budget.tick();
                const auto x = target(seams[i].from), y = target(seams[i].to), direction = sub(y, x);
                const double length = dot(direction, direction);
                if (length <= 1e-20)
                    throw std::runtime_error("Stitch would collapse a seam edge");
                const double t = dot(sub(p, x), direction) / length;
                if (t <= 0 || t >= 1)
                    continue;
                const auto closest = TerrainPoint{x.x + direction.x * t, x.y + direction.y * t, x.z + direction.z * t};
                if (dot(sub(p, closest), sub(p, closest)) <= squared)
                    throw std::runtime_error(
                        "Stitch would create a boundary T-junction; refine tiles to compatible seam density first");
            }
        }
    };
    for (auto i : ba.vertices)
        if (ma[i] == absent)
            query(a.vertices[i].position);
    for (auto i : bb.vertices)
        if (mb[i] == absent)
            query(b.vertices[i].position);
}
void check_and_normals(const TerrainMesh &before, TerrainMesh &after, const std::vector<unsigned char> &moved,
                       Budget &budget)
{
    std::vector<unsigned char> affected(after.vertices.size());
    for (std::size_t i = 0; i < after.triangles.size(); ++i)
    {
        budget.tick();
        const auto &t = after.triangles[i];
        bool changed = false;
        for (auto v : t.indices)
            changed |= moved[v] != 0;
        if (!changed)
            continue;
        const auto old = area(before.vertices[t.indices[0]].position, before.vertices[t.indices[1]].position,
                              before.vertices[t.indices[2]].position),
                   p = after.vertices[t.indices[0]].position, q = after.vertices[t.indices[1]].position,
                   r = after.vertices[t.indices[2]].position;
        const auto next = area(p, q, r), native = area(packed(p), packed(q), packed(r));
        const double old_square = dot(old, old), next_square = dot(next, next), native_square = dot(native, native);
        const double edge_square =
            std::max({dot(sub(q, p), sub(q, p)), dot(sub(r, p), sub(r, p)), dot(sub(r, q), sub(r, q))});
        if (!std::isfinite(next_square) || next_square <= 1e-16 || dot(next, old) <= old_square * .05 ||
            std::sqrt(next_square) < edge_square * 1e-6)
            throw std::runtime_error("Stitch would invert or create a sliver terrain triangle");
        if (!std::isfinite(native_square) || native_square <= 1e-16 || dot(native, old) <= 0)
            throw std::runtime_error("Stitch would collapse or invert terrain at engine float precision");
        for (auto v : t.indices)
            affected[v] = 1;
    }
    std::vector<TerrainPoint> normals(after.vertices.size());
    for (const auto &t : after.triangles)
    {
        budget.tick();
        if (!affected[t.indices[0]] && !affected[t.indices[1]] && !affected[t.indices[2]])
            continue;
        const auto n = area(after.vertices[t.indices[0]].position, after.vertices[t.indices[1]].position,
                            after.vertices[t.indices[2]].position);
        for (auto v : t.indices)
            if (affected[v])
            {
                auto &sum = normals[v];
                sum = {sum.x + n.x, sum.y + n.y, sum.z + n.z};
            }
    }
    for (std::size_t i = 0; i < after.vertices.size(); ++i)
        if (affected[i])
        {
            const auto n = normals[i];
            const double size = std::sqrt(dot(n, n));
            if (!std::isfinite(size) || size <= 1e-10)
                throw std::runtime_error("Stitch would create an ambiguous terrain normal");
            after.vertices[i].normal = {n.x / size, n.y / size, n.z / size};
        }
    std::string error;
    if (!validate_terrain(after, error))
        throw std::runtime_error(error);
}
}
bool stitch_selected_terrain(Editor &editor, const TerrainStitchOptions &options, TerrainStitchStats &output,
                             std::string &error)
{
    error.clear();
    try
    {
        if (editor.selection().size() != 2)
            throw std::runtime_error("Select exactly two individual terrain tiles to stitch");
        if (!std::isfinite(options.tolerance) || options.tolerance < 1e-6 || options.tolerance > 16 ||
            (options.memory_budget && options.memory_budget < 1024 * 1024) || !options.work_budget)
            throw std::runtime_error("Invalid stitch tolerance or resource budget");
        auto resolved = options;
        resolved.memory_budget = map_memory_budget(options.memory_budget);
        Budget budget{resolved};
        budget.cancel();
        const auto ids = std::minmax(editor.selection()[0], editor.selection()[1]);
        const auto &document = editor.document();
        std::size_t ai = document.terrains.size(), bi = ai;
        for (std::size_t i = 0; i < document.terrains.size(); ++i)
        {
            if (document.terrains[i].id == ids.first)
                ai = i;
            if (document.terrains[i].id == ids.second)
                bi = i;
        }
        if (ai == document.terrains.size() || bi == document.terrains.size() || ai == bi ||
            document.terrains[ai].kind != TerrainMeshKind::Surface ||
            document.terrains[bi].kind != TerrainMeshKind::Surface)
            throw std::runtime_error(
                "Stitch accepts two Surface terrain tiles only; brushes, entities and decals are unchanged");
        const auto &source_a = document.terrains[ai];
        const auto &source_b = document.terrains[bi];
        if (source_a.vertices.size() + source_b.vertices.size() > max_vertices ||
            source_a.triangles.size() + source_b.triangles.size() > max_triangles)
            throw std::runtime_error("Selected terrain stitching exceeds the u32 vertex/triangle index");
        document_budget(document, budget);
        if (!validate_terrain(source_a, error) || !validate_terrain(source_b, error))
            return false;
        TerrainMesh resampled_a, resampled_b;
        const TerrainMesh *selected_a = &source_a;
        const TerrainMesh *selected_b = &source_b;
        TerrainStitchStats stats;
        if (options.resample_boundaries)
        {
            // Original boundary scratch coexists with both split plans and split meshes.
            const auto source_triangles = source_a.triangles.size() + source_b.triangles.size(),
                       source_vertices = source_a.vertices.size() + source_b.vertices.size();
            budget.charge(source_triangles * 3, sizeof(RawEdge) + sizeof(Edge));
            budget.charge(source_vertices, sizeof(std::uint32_t) + 1);
            const auto original_a = boundary(source_a, budget), original_b = boundary(source_b, budget);
            const auto splits_a = density_splits(source_b, original_b, source_a, original_a, budget),
                       splits_b = density_splits(source_a, original_a, source_b, original_b, budget);
            if (!splits_a.empty())
            {
                resampled_a = split_density(source_a, splits_a, budget, stats);
                selected_a = &resampled_a;
            }
            if (!splits_b.empty())
            {
                resampled_b = split_density(source_b, splits_b, budget, stats);
                selected_b = &resampled_b;
            }
        }
        const auto &a = *selected_a;
        const auto &b = *selected_b;
        const auto vertices = a.vertices.size() + b.vertices.size(),
                   triangles = a.triangles.size() + b.triangles.size();
        if (vertices > max_vertices || triangles > max_triangles)
            throw std::runtime_error("Resampled terrain stitching exceeds the u32 vertex/triangle index");
        if (stats.inserted_vertices)
        {
            budget.charge(vertices, sizeof(TerrainVertex));
            budget.charge(triangles, sizeof(TerrainTriangle));
        }
        budget.charge(std::max(a.triangles.size(), b.triangles.size()) * 3, sizeof(RawEdge));
        budget.charge(triangles * 3, sizeof(Edge));
        budget.charge(vertices, sizeof(std::uint32_t) * 2 + sizeof(TerrainPoint) + 3);
        budget.charge(b.vertices.size(), sizeof(BucketPoint));
        const auto edge_cap = triangles * 3;
        budget.charge(edge_cap, sizeof(Edge));
        budget.charge(edge_cap / 2 + 1, sizeof(Node));
        if (!validate_terrain(a, error) || !validate_terrain(b, error))
            return false;
        auto ba = boundary(a, budget), bb = boundary(b, budget);
        if (ba.edges.empty() || bb.edges.empty())
            throw std::runtime_error("Terrain stitching needs open tile boundaries");
        std::vector<BucketPoint> buckets;
        buckets.reserve(bb.vertices.size());
        for (auto i : bb.vertices)
            buckets.push_back({cell(b.vertices[i].position, options.tolerance), i});
        std::sort(buckets.begin(), buckets.end(), [](const auto &x, const auto &y) {
            return x.cell == y.cell ? x.vertex < y.vertex : x.cell < y.cell;
        });
        for (std::size_t i = 0; i < buckets.size();)
        {
            auto end = i + 1;
            while (end < buckets.size() && buckets[end].cell == buckets[i].cell)
                ++end;
            if (end - i > 128)
                throw std::runtime_error(
                    "Terrain seam spatial bucket is degenerate; simplify overlapping boundary vertices");
            i = end;
        }
        std::vector<std::uint32_t> ma(a.vertices.size(), absent), mb(b.vertices.size(), absent);
        const double squared = options.tolerance * options.tolerance;
        for (auto i : ba.vertices)
        {
            const auto p = a.vertices[i].position;
            const auto key = cell(p, options.tolerance);
            auto candidate = absent;
            for (int dz = -1; dz <= 1; ++dz)
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx)
                    {
                        budget.tick();
                        const Cell target{key.x + dx, key.y + dy, key.z + dz};
                        auto at = std::lower_bound(buckets.begin(), buckets.end(), target,
                                                   [](const BucketPoint &row, const Cell &k) { return row.cell < k; });
                        for (; at != buckets.end() && at->cell == target; ++at)
                        {
                            budget.tick();
                            const auto delta = sub(p, b.vertices[at->vertex].position);
                            if (dot(delta, delta) > squared)
                                continue;
                            if (candidate != absent)
                                throw std::runtime_error(
                                    "Ambiguous terrain seam: a boundary vertex matches multiple vertices; reduce "
                                    "tolerance");
                            candidate = at->vertex;
                        }
                    }
            if (candidate != absent)
            {
                if (mb[candidate] != absent)
                    throw std::runtime_error("Ambiguous terrain seam: multiple vertices match one boundary vertex");
                ma[i] = candidate;
                mb[candidate] = i;
                ++stats.matched_vertices;
                const auto joined = midpoint(a.vertices[i].position, b.vertices[candidate].position);
                stats.moved_vertices += !equal(joined, a.vertices[i].position);
                stats.moved_vertices += !equal(joined, b.vertices[candidate].position);
            }
        }
        if (stats.matched_vertices < 2)
            throw std::runtime_error("No complete compatible boundary edge found within stitch tolerance");
        std::vector<Edge> seams;
        seams.reserve(ba.edges.size());
        std::vector<unsigned char> used(a.vertices.size());
        for (const auto &e : ba.edges)
            if (ma[e.from] != absent && ma[e.to] != absent)
            {
                budget.tick();
                const auto *other = find_edge(bb, ma[e.from], ma[e.to]);
                if (!other)
                    throw std::runtime_error(
                        "Terrain seam edges have incompatible sampling; refine to matching boundary density first");
                if (other->from != ma[e.to] || other->to != ma[e.from])
                    throw std::runtime_error(
                        "Terrain boundary directions overlap or disagree; stitch does not merge overlapping surfaces");
                seams.push_back(e);
                used[e.from] = used[e.to] = 1;
            }
        for (const auto &e : bb.edges)
            if (mb[e.from] != absent && mb[e.to] != absent)
            {
                budget.tick();
                if (!find_edge(ba, mb[e.from], mb[e.to]))
                    throw std::runtime_error("Terrain seam has a T-junction or mismatched boundary density");
            }
        for (auto i : ba.vertices)
            if (ma[i] != absent && !used[i])
                throw std::runtime_error(
                    "Terrain boundaries touch at isolated vertices rather than compatible edge chains");
        if (seams.empty())
            throw std::runtime_error("No compatible terrain boundary edge chain found");
        stats.matched_edges = seams.size();
        reject_t_junctions(a, b, ba, bb, ma, mb, seams, budget);
        budget.cancel();
        if (!stats.moved_vertices && !stats.inserted_vertices)
            return false;
        // Only after every matching/topology check is complete do we copy source.
        auto staged = document;
        auto &next_a = staged.terrains[ai];
        auto &next_b = staged.terrains[bi];
        if (selected_a != &source_a)
            next_a = a;
        if (selected_b != &source_b)
            next_b = b;
        std::vector<unsigned char> moved_a(a.vertices.size()), moved_b(b.vertices.size());
        for (auto i : ba.vertices)
            if (ma[i] != absent)
            {
                budget.tick();
                const auto j = ma[i];
                const auto p = midpoint(a.vertices[i].position, b.vertices[j].position);
                if (!equal(p, a.vertices[i].position))
                {
                    next_a.vertices[i].position = p;
                    moved_a[i] = 1;
                }
                if (!equal(p, b.vertices[j].position))
                {
                    next_b.vertices[j].position = p;
                    moved_b[j] = 1;
                }
            }
        check_and_normals(a, next_a, moved_a, budget);
        check_and_normals(b, next_b, moved_b, budget);
        budget.cancel();
        stats.work_units = budget.work;
        if (!editor.apply_document(std::move(staged), error))
            return false;
        output = stats;
        return true;
    }
    catch (const std::bad_alloc &)
    {
        error = "Insufficient memory for bounded terrain stitching";
        return false;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
