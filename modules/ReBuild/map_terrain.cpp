// Original ReSource indexed terrain editing and spatial cache implementation.
#include "formats/map_terrain.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <span>
#include <utility>
#include <numeric>
#include <stdexcept>
#include <unordered_map>
namespace rsr::map
{
namespace
{
// Triangle indices and material ids are stored as uint32 (TerrainTriangle).
constexpr std::size_t max_vertices = (std::numeric_limits<std::uint32_t>::max)(), max_triangles = SIZE_MAX,
                      max_materials = std::size_t((std::numeric_limits<std::uint32_t>::max)()) + 1;
TerrainPoint add(TerrainPoint a, TerrainPoint b)
{
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}
TerrainPoint sub(TerrainPoint a, TerrainPoint b)
{
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}
TerrainPoint mul(TerrainPoint a, double s)
{
    return {a.x * s, a.y * s, a.z * s};
}
double dotp(TerrainPoint a, TerrainPoint b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
TerrainPoint crossp(TerrainPoint a, TerrainPoint b)
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
bool finite(TerrainPoint p)
{
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
}
bool bounded(TerrainPoint p)
{
    return finite(p) && std::max({std::abs(p.x), std::abs(p.y), std::abs(p.z)}) <= 1e9;
}
bool equal(TerrainPoint a, TerrainPoint b)
{
    return a.x == b.x && a.y == b.y && a.z == b.z;
}
TerrainBounds empty_bounds()
{
    const auto n = std::numeric_limits<double>::infinity();
    return {{n, n, n}, {-n, -n, -n}};
}
void extend(TerrainBounds &b, TerrainPoint p)
{
    b.minimum = {std::min(b.minimum.x, p.x), std::min(b.minimum.y, p.y), std::min(b.minimum.z, p.z)};
    b.maximum = {std::max(b.maximum.x, p.x), std::max(b.maximum.y, p.y), std::max(b.maximum.z, p.z)};
}
TerrainBounds joined(TerrainBounds a, const TerrainBounds &b)
{
    extend(a, b.minimum);
    extend(a, b.maximum);
    return a;
}
bool intersects(const TerrainBounds &b, TerrainPoint p, double r)
{
    double sum = 0;
    for (auto d :
         {std::max({b.minimum.x - p.x, 0.0, p.x - b.maximum.x}), std::max({b.minimum.y - p.y, 0.0, p.y - b.maximum.y}),
          std::max({b.minimum.z - p.z, 0.0, p.z - b.maximum.z})})
        sum += d * d;
    return sum <= r * r;
}
bool intersects_xy(const TerrainBounds &b, TerrainPoint p, double r)
{
    const double dx = std::max({b.minimum.x - p.x, 0.0, p.x - b.maximum.x}),
                 dy = std::max({b.minimum.y - p.y, 0.0, p.y - b.maximum.y});
    return dx * dx + dy * dy <= r * r;
}
TerrainPoint area(TerrainPoint a, TerrainPoint b, TerrainPoint c)
{
    return crossp(sub(b, a), sub(c, a));
}
bool valid_area(TerrainPoint a)
{
    return finite(a) && dotp(a, a) > 1e-20;
}
void unique(std::vector<std::uint32_t> &v)
{
    std::sort(v.begin(), v.end());
    v.erase(std::unique(v.begin(), v.end()), v.end());
}
}
std::vector<std::string> terrain_surface_layers(const TerrainMesh &mesh)
{
    if (!mesh.material_layers.empty())
        return mesh.material_layers;
    std::vector<std::uint8_t> used(mesh.materials.size());
    std::size_t left = used.size();
    for (auto triangle = mesh.triangles.begin(); left && triangle != mesh.triangles.end(); ++triangle)
        if (triangle->material < used.size() && !std::exchange(used[triangle->material], std::uint8_t{1}))
            --left;
    std::vector<std::string> layers;
    for (std::size_t i = 0; i < used.size(); ++i)
        if (used[i] && std::find(layers.begin(), layers.end(), mesh.materials[i]) == layers.end())
            layers.push_back(mesh.materials[i]);
    if (layers.empty() && !mesh.materials.empty())
        layers.push_back(mesh.materials.front());
    return layers;
}
void make_terrain_layers(TerrainMesh &mesh)
{
    if (!mesh.material_layers.empty())
        return;
    auto layers = terrain_surface_layers(mesh);
    std::vector<std::vector<std::uint32_t>> triangles(layers.size());
    for (std::uint32_t t = 0; t < mesh.triangles.size(); ++t)
        if (const auto material = mesh.triangles[t].material; material < mesh.materials.size())
            triangles[std::size_t(std::find(layers.begin(), layers.end(), mesh.materials[material]) - layers.begin())]
                .push_back(t);
    mesh.material_layers = std::move(layers);
    for (std::size_t layer = 1; layer < triangles.size(); ++layer) // every vertex starts with all of layer 0
        if (!triangles[layer].empty())
            fill_terrain_layer(mesh, triangles[layer], layer);
}
bool fill_terrain_layer(TerrainMesh &mesh, std::span<const std::uint32_t> triangles, std::size_t layer)
{
    const auto full = TerrainLayerWeights::only(layer);
    if (std::ranges::all_of(triangles, [&](std::uint32_t t) {
            return std::ranges::all_of(mesh.triangles[t].indices,
                                       [&](std::uint32_t i) { return mesh.vertices[i].material_weights == full; });
        }))
        return false;
    std::vector<std::uint8_t> filled(mesh.triangles.size()), shared(mesh.vertices.size());
    for (auto t : triangles)
        filled[t] = 1;
    for (std::size_t t = 0; t < mesh.triangles.size(); ++t)
        if (!filled[t])
            for (auto i : mesh.triangles[t].indices)
                shared[i] = 1;
    std::unordered_map<std::uint32_t, std::uint32_t> copies;
    for (auto t : triangles)
        for (auto &i : mesh.triangles[t].indices)
        {
            if (mesh.vertices[i].material_weights == full)
                continue;
            if (i < shared.size() && shared[i])
            {
                const auto [copy, made] = copies.try_emplace(i, std::uint32_t(mesh.vertices.size()));
                if (made)
                {
                    const auto vertex = mesh.vertices[i];
                    mesh.vertices.push_back(vertex);
                }
                i = copy->second;
            }
            mesh.vertices[i].material_weights = full;
        }
    return true;
}
bool validate_terrain(const TerrainMesh &m, std::string &error)
{
    error.clear();
    auto fail = [&](const char *s) {
        error = s;
        return false;
    };
    if (m.kind != TerrainMeshKind::Surface && m.kind != TerrainMeshKind::Decal)
        return fail("Unknown native mesh kind");
    if (m.vertices.empty() || m.triangles.empty() || m.materials.empty())
        return fail("Terrain needs vertices, triangles and materials");
    if (m.vertices.size() > max_vertices || m.triangles.size() > max_triangles || m.materials.size() > max_materials)
        return fail("Terrain allocation limit exceeded");
    for (const auto &material : m.materials)
        if (material.empty() || material.find_first_of("\r\n\0", 0, 3) != std::string::npos)
            return fail("Invalid terrain material name");
    if (!m.material_layers.empty() && m.kind != TerrainMeshKind::Surface)
        return fail("Only terrain surfaces blend materials");
    for (std::size_t i = 0; i < m.material_layers.size(); ++i)
    {
        const auto &name = m.material_layers[i];
        if (name.empty() || name.find_first_of("\r\n\0", 0, 3) != std::string::npos)
            return fail("Invalid terrain blend material name");
        for (std::size_t j = 0; j < i; ++j)
            if (m.material_layers[j] == name)
                return fail("Terrain blend layer materials must be distinct");
    }
    for (const auto &v : m.vertices)
    {
        double sum = 0;
        for (const auto &[layer, weight] : v.material_weights.shares())
        {
            if (!std::isfinite(weight) || weight < 0 || weight > 1)
                return fail("Invalid terrain material weight");
            if (!m.material_layers.empty() && layer >= m.material_layers.size() && weight != 0)
                return fail("Terrain weight references a missing material layer");
            sum += weight;
        }
        if (std::abs(sum - 1) > 1e-5)
            return fail("Terrain material weights must sum to one");
    }
    if (m.material_layers.empty())
        for (const auto &v : m.vertices)
            if (v.material_weights != TerrainLayerWeights{})
                return fail("Material weights require configured terrain layers");
    for (const auto &v : m.vertices)
        if (!bounded(v.position) || !finite(v.normal) || dotp(v.normal, v.normal) < 1e-20 || !std::isfinite(v.uv[0]) ||
            !std::isfinite(v.uv[1]) || !std::isfinite(v.tangent[0]) || !std::isfinite(v.tangent[1]) ||
            !std::isfinite(v.tangent[2]) || !std::isfinite(v.tangent[3]))
            return fail("Nonfinite, unbounded or zero terrain vertex attribute");
    for (const auto &t : m.triangles)
    {
        if (!valid_gameplay_contents(t.gameplay_contents))
            return fail("Unsupported authored gameplay contents");
        if (m.kind == TerrainMeshKind::Decal && t.gameplay_contents != GameplayContents::None)
            return fail("Decals have no solid gameplay collision");
        if (t.material >= m.materials.size())
            return fail("Terrain material slot out of range");
        for (auto i : t.indices)
            if (i >= m.vertices.size())
                return fail("Terrain index out of range");
        if (!valid_area(area(m.vertices[t.indices[0]].position, m.vertices[t.indices[1]].position,
                             m.vertices[t.indices[2]].position)))
            return fail("Degenerate terrain triangle");
    }
    return true;
}
TerrainMesh make_flat_terrain_grid(std::uint32_t columns, std::uint32_t rows, double spacing, std::string material)
{
    if (!columns || !rows || !std::isfinite(spacing) || spacing <= 0 ||
        std::uint64_t(columns + std::uint64_t(1)) * (std::uint64_t(rows) + 1) > max_vertices ||
        std::uint64_t(columns) * rows * 2 > max_triangles || std::max(columns, rows) * spacing > 1e9)
        throw std::invalid_argument("Invalid terrain grid dimensions");
    TerrainMesh m;
    m.materials.push_back(std::move(material));
    m.vertices.reserve((std::size_t(columns) + 1) * (rows + 1));
    m.triangles.reserve(std::size_t(columns) * rows * 2);
    for (std::uint32_t y = 0; y <= rows; ++y)
        for (std::uint32_t x = 0; x <= columns; ++x)
            m.vertices.push_back({{x * spacing, y * spacing, 0}, {double(x) / columns, double(y) / rows}, {0, 0, 1}});
    for (std::uint32_t y = 0; y < rows; ++y)
        for (std::uint32_t x = 0; x < columns; ++x)
        {
            auto a = y * (columns + 1) + x, b = a + 1, c = a + columns + 1, d = c + 1;
            m.triangles.push_back({{a, b, d}, 0});
            m.triangles.push_back({{a, d, c}, 0});
        }
    std::string error;
    if (!validate_terrain(m, error))
        throw std::invalid_argument(error);
    return m;
}
void fit_terrain_grid_diagonals(TerrainMesh &mesh)
{
    auto &triangles = mesh.triangles;
    using Corners = decltype(TerrainTriangle::indices);
    const auto key = [](std::uint32_t from, std::uint32_t to) { return std::uint64_t(from) << 32 | to; };
    std::unordered_map<std::uint64_t, std::size_t> edges; // directed edge -> triangle
    edges.reserve(triangles.size() * 3);
    const auto link = [&](std::size_t t) {
        const auto &i = triangles[t].indices;
        for (std::size_t k = 0; k < 3; ++k)
            edges[key(i[k], i[(k + 1) % 3])] = t;
    };
    for (std::size_t t = 0; t < triangles.size(); ++t)
        link(t);
    const auto facing = [&](const Corners &i) {
        const auto a = mesh.vertices[i[0]].position;
        return crossp(sub(mesh.vertices[i[1]].position, a), sub(mesh.vertices[i[2]].position, a));
    };
    const auto fold = [](TerrainPoint a, TerrainPoint b) {
        const auto c = crossp(a, b);
        return std::atan2(std::sqrt(dotp(c, c)), dotp(a, b));
    };
    // Folds along the outer edges of the cell of triangles t and t + 1, when it is split into a and b.
    const auto folds = [&](std::size_t t, const Corners &a, const Corners &b) {
        double sum = fold(facing(a), facing(b));
        for (const auto *side : {&a, &b})
            for (std::size_t k = 0; k < 3; ++k)
                if (const auto it = edges.find(key((*side)[(k + 1) % 3], (*side)[k]));
                    it != edges.end() && it->second != t && it->second != t + 1)
                    sum += fold(facing(*side), facing(triangles[it->second].indices));
        return sum;
    };
    // Each turn lowers the total fold by more than rounding, so this ends.
    for (bool changed = true; changed;)
    {
        changed = false;
        for (std::size_t t = 0; t + 1 < triangles.size(); t += 2)
        {
            const auto a = triangles[t].indices, b = triangles[t + 1].indices;
            if (triangles[t].material != triangles[t + 1].material ||
                triangles[t].gameplay_contents != triangles[t + 1].gameplay_contents)
                continue;
            for (std::size_t i = 0; i < 3; ++i)
            {
                const auto from = a[i], to = a[(i + 1) % 3], left = a[(i + 2) % 3];
                std::size_t j = 0;
                while (j < 3 && (b[j] != to || b[(j + 1) % 3] != from))
                    ++j;
                if (j == 3)
                    continue;
                const auto right = b[(j + 2) % 3];
                const Corners c{right, to, left}, d{left, from, right};
                const auto up = facing(a), other = facing(b), up_c = facing(c), up_d = facing(d);
                if (dotp(up_c, up) > 0 && dotp(up_c, other) > 0 && dotp(up_d, up) > 0 && dotp(up_d, other) > 0 &&
                    folds(t, c, d) < folds(t, a, b) - 1e-9)
                {
                    edges.erase(key(from, to));
                    edges.erase(key(to, from));
                    triangles[t].indices = c;
                    triangles[t + 1].indices = d;
                    link(t);
                    link(t + 1);
                    changed = true;
                }
                break;
            }
        }
    }
}
std::uint32_t TerrainSurface::build(std::vector<std::uint32_t> &order, std::size_t begin, std::size_t end,
                                    std::size_t size, std::uint32_t parent)
{
    auto index = static_cast<std::uint32_t>(nodes_.size());
    nodes_.push_back({empty_bounds(), 0, 0, parent, 0, false});
    auto b = empty_bounds();
    for (auto p = begin; p < end; ++p)
        for (auto v : mesh_.triangles[order[p]].indices)
            extend(b, mesh_.vertices[v].position);
    nodes_[index].bounds = b;
    if (end - begin <= size)
    {
        auto ci = static_cast<std::uint32_t>(chunks_.size());
        chunks_.push_back({b, {}, revision_});
        auto &chunk = chunks_.back();
        chunk.triangles.assign(order.begin() + begin, order.begin() + end);
        for (auto t : chunk.triangles)
            triangle_chunk_[t] = ci;
        chunk_node_.push_back(index);
        nodes_[index].leaf = true;
        nodes_[index].chunk = ci;
        return index;
    }
    auto extent = sub(b.maximum, b.minimum);
    int axis = extent.x >= extent.y && extent.x >= extent.z ? 0 : extent.y >= extent.z ? 1 : 2;
    auto center = [&](std::uint32_t t) {
        double s = 0;
        for (auto v : mesh_.triangles[t].indices)
        {
            auto p = mesh_.vertices[v].position;
            s += axis == 0 ? p.x : axis == 1 ? p.y : p.z;
        }
        return s;
    };
    auto middle = begin + (end - begin) / 2;
    std::nth_element(order.begin() + begin, order.begin() + middle, order.begin() + end, [&](auto a, auto c) {
        auto x = center(a), y = center(c);
        return x == y ? a < c : x < y;
    });
    auto left = build(order, begin, middle, size, index), right = build(order, middle, end, size, index);
    nodes_[index].left = left;
    nodes_[index].right = right;
    return index;
}
bool TerrainSurface::reset(TerrainMesh mesh, std::string &error, std::size_t chunk_triangles)
{
    if (chunk_triangles < 1)
    {
        error = "Terrain chunk size must be at least 1 triangle";
        return false;
    }
    if (!validate_terrain(mesh, error))
        return false;
    TerrainSurface next;
    next.mesh_ = std::move(mesh);
    next.revision_ = revision_ + 1;
    next.adjacency_.resize(next.mesh_.vertices.size());
    next.marks_.resize(next.mesh_.vertices.size());
    next.triangle_chunk_.resize(next.mesh_.triangles.size());
    for (std::uint32_t i = 0; i < next.mesh_.triangles.size(); ++i)
        for (auto v : next.mesh_.triangles[i].indices)
            next.adjacency_[v].push_back(i);
    // Topology does not change during height edits. Cache the indexed open rim
    // once, using at most three 64-bit edge keys per admitted triangle. Sorting
    // avoids a hash table whose per-entry overhead would dominate large tiles.
    next.boundary_vertices_.resize(next.mesh_.vertices.size());
    {
        std::vector<std::uint64_t> edges;
        edges.reserve(next.mesh_.triangles.size() * 3);
        for (const auto &triangle : next.mesh_.triangles)
            for (unsigned j = 0; j < 3; ++j)
            {
                auto a = triangle.indices[j], b = triangle.indices[(j + 1) % 3];
                if (a > b)
                    std::swap(a, b);
                edges.push_back((std::uint64_t(a) << 32) | b);
            }
        std::sort(edges.begin(), edges.end());
        for (std::size_t first = 0; first < edges.size();)
        {
            auto end = first + 1;
            while (end < edges.size() && edges[end] == edges[first])
                ++end;
            if (end - first == 1)
            {
                next.boundary_vertices_[std::uint32_t(edges[first] >> 32)] = 1;
                next.boundary_vertices_[std::uint32_t(edges[first])] = 1;
            }
            first = end;
        }
    }
    // Exact-position rings, by one sort (same cost class as the rim pass above).
    next.weld_next_.resize(next.mesh_.vertices.size());
    {
        std::vector<std::uint32_t> sorted(next.mesh_.vertices.size());
        std::iota(sorted.begin(), sorted.end(), 0);
        const auto &v = next.mesh_.vertices;
        auto less = [&](std::uint32_t a, std::uint32_t b) {
            const auto &p = v[a].position, &q = v[b].position;
            return p.x != q.x ? p.x < q.x : p.y != q.y ? p.y < q.y : p.z != q.z ? p.z < q.z : a < b;
        };
        std::sort(sorted.begin(), sorted.end(), less);
        for (std::size_t first = 0; first < sorted.size();)
        {
            auto end = first + 1;
            while (end < sorted.size() && equal(v[sorted[end]].position, v[sorted[first]].position))
                ++end;
            for (auto n = first; n < end; ++n)
                next.weld_next_[sorted[n]] = sorted[n + 1 < end ? n + 1 : first];
            first = end;
        }
    }
    std::vector<std::uint32_t> order(next.mesh_.triangles.size());
    std::iota(order.begin(), order.end(), 0);
    next.build(order, 0, order.size(), chunk_triangles, 0);
    *this = std::move(next);
    return true;
}
std::vector<std::uint32_t> TerrainSurface::query_sphere(TerrainPoint center, double radius, TerrainWork &work) const
{
    std::vector<std::uint32_t> result;
    if (nodes_.empty() || !bounded(center) || !std::isfinite(radius) || radius <= 0 || radius > 1e9)
        return result;
    std::vector<std::uint32_t> pending{0};
    while (!pending.empty())
    {
        auto i = pending.back();
        pending.pop_back();
        ++work.visited_nodes;
        const auto &n = nodes_[i];
        if (!intersects(n.bounds, center, radius))
            continue;
        if (n.leaf)
        {
            result.push_back(n.chunk);
            ++work.candidate_chunks;
        }
        else
        {
            pending.push_back(n.right);
            pending.push_back(n.left);
        }
    }
    return result;
}
std::vector<std::uint32_t> TerrainSurface::query_circle_xy(TerrainPoint center, double radius, TerrainWork &work) const
{
    std::vector<std::uint32_t> result;
    if (nodes_.empty() || !bounded(center) || !std::isfinite(radius) || radius <= 0 || radius > 1e9)
        return result;
    std::vector<std::uint32_t> pending{0};
    while (!pending.empty())
    {
        auto i = pending.back();
        pending.pop_back();
        ++work.visited_nodes;
        const auto &n = nodes_[i];
        if (!intersects_xy(n.bounds, center, radius))
            continue;
        if (n.leaf)
        {
            result.push_back(n.chunk);
            ++work.candidate_chunks;
        }
        else
        {
            pending.push_back(n.right);
            pending.push_back(n.left);
        }
    }
    return result;
}
void TerrainSurface::normal(std::uint32_t index)
{
    TerrainPoint sum{};
    for (auto t : adjacency_[index])
    {
        const auto &tri = mesh_.triangles[t];
        sum = add(sum, area(mesh_.vertices[tri.indices[0]].position, mesh_.vertices[tri.indices[1]].position,
                            mesh_.vertices[tri.indices[2]].position));
    }
    auto size = std::sqrt(dotp(sum, sum));
    if (size > 1e-10 && std::isfinite(size))
        mesh_.vertices[index].normal = mul(sum, 1 / size);
}
bool TerrainSurface::sculpt(TerrainPoint center, double radius, TerrainPoint displacement, TerrainEdit &edit,
                            std::string &error)
{
    if (mesh_.kind == TerrainMeshKind::Decal)
    {
        error = "Decal stamps cannot be sculpted as terrain";
        return false;
    }
    edit = {};
    error.clear();
    if (!bounded(center) || !bounded(displacement) || !std::isfinite(radius) || radius <= 0 || radius > 1e9)
    {
        error = "Invalid sculpt sphere/displacement";
        return false;
    }
    auto chunks = query_sphere(center, radius, edit.work);
    if (++stamp_ == 0)
    {
        std::fill(marks_.begin(), marks_.end(), 0);
        stamp_ = 1;
    }
    std::vector<TerrainVertexChange> changes;
    for (auto chunk : chunks)
        for (auto triangle : chunks_[chunk].triangles)
            for (auto i : mesh_.triangles[triangle].indices)
            {
                if (marks_[i] == stamp_)
                    continue;
                marks_[i] = stamp_;
                ++edit.work.tested_vertices;
                auto p = mesh_.vertices[i].position;
                auto distance = std::sqrt(dotp(sub(p, center), sub(p, center)));
                if (distance >= radius)
                    continue;
                double u = 1 - distance / radius, weight = u * u * (3 - 2 * u);
                auto next = add(p, mul(displacement, weight));
                if (!equal(p, next))
                    changes.push_back({i, p, next});
            }
    return commit(changes, edit, error);
}
bool TerrainSurface::apply_positions(const std::vector<TerrainVertexChange> &changes, bool forward, TerrainEdit &edit,
                                     std::string &error)
{
    edit = {};
    error.clear();
    std::vector<TerrainVertexChange> actual;
    actual.reserve(changes.size());
    for (const auto &c : changes)
        actual.push_back(forward ? c : TerrainVertexChange{c.index, c.after, c.before});
    return commit(actual, edit, error);
}
bool TerrainSurface::commit(const std::vector<TerrainVertexChange> &changes, TerrainEdit &edit, std::string &error)
{
    if (changes.empty())
        return true;
    std::unordered_map<std::uint32_t, TerrainPoint> replacements;
    std::vector<std::uint32_t> triangles;
    for (const auto &c : changes)
    {
        if (c.index >= mesh_.vertices.size() || !bounded(c.after) ||
            !equal(c.before, mesh_.vertices[c.index].position) || !replacements.emplace(c.index, c.after).second)
        {
            error = "Invalid, duplicate or stale terrain change";
            return false;
        }
        triangles.insert(triangles.end(), adjacency_[c.index].begin(), adjacency_[c.index].end());
    }
    unique(triangles);
    auto position = [&](std::uint32_t i) {
        auto found = replacements.find(i);
        return found == replacements.end() ? mesh_.vertices[i].position : found->second;
    };
    for (auto t : triangles)
    {
        ++edit.work.checked_triangles;
        const auto &tri = mesh_.triangles[t];
        if (!valid_area(area(position(tri.indices[0]), position(tri.indices[1]), position(tri.indices[2]))))
        {
            error = "Sculpt would create degenerate triangle";
            return false;
        }
    }
    std::vector<std::uint32_t> normals, dirty;
    for (auto t : triangles)
        for (auto i : mesh_.triangles[t].indices)
            normals.push_back(i);
    unique(normals);
    for (auto i : normals)
        for (auto t : adjacency_[i])
            dirty.push_back(triangle_chunk_[t]);
    unique(dirty);
    for (const auto &c : changes)
        mesh_.vertices[c.index].position = c.after;
    for (auto i : normals)
        normal(i);
    ++revision_;
    // Update local chunk bounds, then their ancestors in reverse preorder.
    std::vector<std::uint32_t> affected_nodes;
    for (auto c : dirty)
    {
        auto &chunk = chunks_[c];
        chunk.bounds = empty_bounds();
        chunk.revision = revision_;
        for (auto t : chunk.triangles)
        {
            ++edit.work.bounds_triangles;
            for (auto v : mesh_.triangles[t].indices)
                extend(chunk.bounds, mesh_.vertices[v].position);
        }
    }
    for (auto c : dirty)
    {
        auto i = chunk_node_[c];
        nodes_[i].bounds = chunks_[c].bounds;
        auto p = i;
        while (p)
        {
            p = nodes_[p].parent;
            affected_nodes.push_back(p);
        }
    }
    unique(affected_nodes);
    for (auto it = affected_nodes.rbegin(); it != affected_nodes.rend(); ++it)
    {
        auto &n = nodes_[*it];
        n.bounds = joined(nodes_[n.left].bounds, nodes_[n.right].bounds);
    }
    edit.vertices = changes;
    edit.dirty_chunks = std::move(dirty);
    edit.work.changed_vertices = changes.size();
    edit.work.normal_vertices = normals.size();
    return true;
}
}
