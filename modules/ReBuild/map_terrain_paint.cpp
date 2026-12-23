// Original brush-stroke rasterization into a sparse, indexed terrain layer.
// CPU geometry generation is source authoring; rendering remains GPU-owned.
#include "formats/map_terrain_paint.hpp"
#include "formats/rb_ai_navigation.hpp"
#include "foundation/map_parallel.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <unordered_map>
#include <type_traits>
#include <unordered_set>

namespace rsr::map
{
namespace
{
// TerrainTriangle indices are u32 and every cell emits two triangles; stamps, work and
// memory are bounded only by the caller's budgets.
constexpr std::size_t hard_vertices = std::size_t((std::numeric_limits<std::uint32_t>::max)()),
                      hard_triangles = hard_vertices, hard_cells = hard_triangles / 2;
constexpr double uv_units = 256.;
double coordinate_limit()
{
    return ai_navigation_profile().extent;
}
void need(bool good, const char *why)
{
    if (!good)
        throw std::runtime_error(why);
}
bool finite(TerrainPoint p)
{
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z) &&
           std::max({std::abs(p.x), std::abs(p.y), std::abs(p.z)}) <= coordinate_limit();
}
struct Key
{
    std::int64_t x, y;
    bool operator==(const Key &) const = default;
};
struct Hash
{
    std::size_t operator()(Key value) const noexcept
    {
        auto mix = [](std::uint64_t v) {
            v ^= v >> 30;
            v *= 0xbf58476d1ce4e5b9ull;
            v ^= v >> 27;
            v *= 0x94d049bb133111ebull;
            return v ^ (v >> 31);
        };
        return std::size_t(mix(std::uint64_t(value.x)) ^ (mix(std::uint64_t(value.y)) << 1));
    }
};
using Cells = std::unordered_set<Key, Hash>;
void memory_check(std::size_t cells, std::size_t base_vertices, const TerrainPaintOptions &options)
{
    // Conservative retained allocation accounting: hash nodes/buckets, sorted
    // cells, vertex interning, worst-case four vertices/two triangles per cell,
    // and base-validation keys. This is an admission estimate, not process RSS.
    need(base_vertices <= options.memory_budget / sizeof(Key),
         "Terrain paint base validation exceeds its memory budget");
    const auto remaining = options.memory_budget - base_vertices * sizeof(Key);
    need(cells <= remaining / 864, "Terrain paint memory estimate exceeds its budget");
}
void insert_cell(Cells &cells, Key key, std::size_t base_vertices, const TerrainPaintOptions &options)
{
    if (cells.contains(key))
        return;
    need(cells.size() < options.max_cells && cells.size() < options.max_triangles / 2,
         "Terrain paint cell/triangle budget exceeded");
    memory_check(cells.size() + 1, base_vertices, options);
    cells.insert(key);
}
Key vertex_key(const TerrainVertex &vertex, const TerrainPaintOptions &options)
{
    need(finite(vertex.position), "Terrain paint base has invalid coordinates");
    const double x = std::round(vertex.position.x / options.cell_size),
                 y = std::round(vertex.position.y / options.cell_size);
    need(std::abs(x) < 1e12 && std::abs(y) < 1e12, "Terrain paint base grid coordinate is outside its profile");
    Key key{static_cast<std::int64_t>(x), static_cast<std::int64_t>(y)};
    need(vertex.position.x == x * options.cell_size && vertex.position.y == y * options.cell_size &&
             vertex.position.z == options.height,
         "Terrain paint can extend only the same unsculpted flat grid layer");
    need(vertex.uv[0] == vertex.position.x / uv_units && vertex.uv[1] == vertex.position.y / uv_units &&
             vertex.normal.x == 0 && vertex.normal.y == 0 && vertex.normal.z == 1,
         "Terrain paint base has incompatible UVs or normals");
    return key;
}
void read_base(const TerrainMesh &base, const TerrainPaintOptions &options, Cells &cells,
               std::unordered_map<Key, std::array<GameplayContents, 2>, Hash> &gameplay)
{
    need(base.materials.size() == 1 && base.materials[0] == options.material,
         "Terrain paint base must use the same single material");
    need(base.vertices.size() <= options.max_vertices && base.triangles.size() <= options.max_triangles &&
             base.triangles.size() % 2 == 0,
         "Terrain paint base exceeds vertex/triangle budgets or contains partial cells");
    need(base.triangles.size() / 2 <= options.max_cells, "Terrain paint base exceeds its cell budget");
    memory_check(base.triangles.size() / 2, base.vertices.size(), options);
    std::string error;
    need(validate_terrain(base, error), "Terrain paint base mesh is invalid");
    std::vector<Key> keys;
    keys.reserve(base.vertices.size());
    std::unordered_set<Key, Hash> vertices;
    for (auto &vertex : base.vertices)
    {
        auto key = vertex_key(vertex, options);
        need(vertices.insert(key).second, "Terrain paint base duplicates a grid vertex");
        keys.push_back(key);
    }
    std::unordered_map<Key, unsigned, Hash> masks;
    std::vector<bool> used(keys.size());
    for (auto &triangle : base.triangles)
    {
        need(triangle.material == 0, "Terrain paint base has incompatible material slots");
        std::array<Key, 3> points;
        for (std::size_t i = 0; i < 3; ++i)
        {
            points[i] = keys[triangle.indices[i]];
            used[triangle.indices[i]] = true;
        }
        auto x = std::min({points[0].x, points[1].x, points[2].x}),
             y = std::min({points[0].y, points[1].y, points[2].y});
        std::array<Key, 3> a = {Key{x, y}, Key{x + 1, y}, Key{x + 1, y + 1}},
                           b = {Key{x, y}, Key{x + 1, y + 1}, Key{x, y + 1}};
        auto cyclic = [&](const std::array<Key, 3> &expected) {
            for (std::size_t shift = 0; shift < 3; ++shift)
                if (points[0] == expected[shift] && points[1] == expected[(shift + 1) % 3] &&
                    points[2] == expected[(shift + 2) % 3])
                    return true;
            return false;
        };
        unsigned kind = cyclic(a) ? 1u : cyclic(b) ? 2u : 0u;
        need(kind != 0, "Terrain paint base uses incompatible grid cells, diagonals or winding");
        auto &mask = masks[{x, y}];
        need((mask & kind) == 0, "Terrain paint base duplicates a grid triangle");
        mask |= kind;
        if (triangle.gameplay_contents != GameplayContents::None)
            gameplay[{x, y}][kind == 1 ? 0 : 1] = triangle.gameplay_contents;
    }
    need(std::all_of(used.begin(), used.end(), [](bool value) { return value; }),
         "Terrain paint base contains unused grid vertices");
    for (auto [key, mask] : masks)
    {
        need(mask == 3, "Terrain paint base contains an incomplete grid cell");
        insert_cell(cells, key, base.vertices.size(), options);
    }
}
}
bool generate_terrain_paint(std::span<const TerrainPoint> stroke, const TerrainPaintOptions &requested,
                            TerrainMesh &output, std::string &error, const TerrainMesh *base, TerrainPaintStats *stats)
{
    error.clear();
    try
    {
        need(!requested.memory_budget || requested.memory_budget >= 1024 * 1024,
             "Invalid terrain paint memory budget (0 = available RAM, otherwise at least 1 MiB)");
        auto options = requested;
        options.memory_budget = map_memory_budget(requested.memory_budget);
        need(!stroke.empty(), "Terrain paint needs at least 1 stroke point");
        need(std::isfinite(options.radius) && std::isfinite(options.cell_size) && std::isfinite(options.height) &&
                 options.radius >= 1. / 64 && options.cell_size >= 1. / 64 && options.radius <= coordinate_limit() &&
                 options.cell_size <= coordinate_limit() && std::abs(options.height) <= coordinate_limit(),
             "Invalid terrain paint radius, cell size or height (must lie within the world extent)");
        need(options.shape == TerrainBrushShape::Circle || options.shape == TerrainBrushShape::Square,
             "Unknown terrain paint brush shape");
        need(!options.material.empty() &&
                 options.material.find_first_of("\r\n\0", 0, 3) == std::string::npos,
             "Invalid terrain paint material name");
        need(options.max_cells && options.max_cells <= hard_cells && options.max_vertices >= 4 &&
                 options.max_vertices <= hard_vertices && options.max_triangles >= 2 &&
                 options.max_triangles <= hard_triangles && options.max_stamps &&
                 options.max_tested_cells,
             "Invalid terrain paint allocation/work budgets");
        for (auto point : stroke)
            need(finite(point), "Terrain paint stroke has nonfinite or out-of-range coordinates");
        Cells cells;
        std::unordered_map<Key, std::array<GameplayContents, 2>, Hash> gameplay;
        if (base)
            read_base(*base, options, cells, gameplay);
        const auto original_cells = cells.size();
        const auto base_vertices = base ? base->vertices.size() : 0;
        TerrainPaintStats work;
        work.input_points = stroke.size();
        // Cells already covered top-down by another surface inside the brush slab are
        // never generated: the stroke paints that surface's material instead.
        Cells blocked, blocked_hits;
        if (!options.occupied.empty())
        {
            double low_x = stroke.front().x, high_x = low_x, low_y = stroke.front().y, high_y = low_y,
                   low_z = options.height, high_z = low_z;
            for (auto point : stroke)
            {
                low_x = std::min(low_x, point.x);
                high_x = std::max(high_x, point.x);
                low_y = std::min(low_y, point.y);
                high_y = std::max(high_y, point.y);
                low_z = std::min(low_z, point.z);
                high_z = std::max(high_z, point.z);
            }
            const auto key_low_x = static_cast<std::int64_t>(std::floor((low_x - options.radius) / options.cell_size)),
                       key_high_x = static_cast<std::int64_t>(std::floor((high_x + options.radius) / options.cell_size)),
                       key_low_y = static_cast<std::int64_t>(std::floor((low_y - options.radius) / options.cell_size)),
                       key_high_y = static_cast<std::int64_t>(std::floor((high_y + options.radius) / options.cell_size));
            // The brush volume spans from the stroke (which follows the surface under the cursor) to the
            // new-ground plane: a surface anywhere in between is painted, never stacked under or over.
            const double slab_low = low_z - options.radius, slab_high = high_z + options.radius;
            for (const auto *mesh : options.occupied)
            {
                if (!mesh || mesh == base || mesh->kind != TerrainMeshKind::Surface)
                    continue;
                for (const auto &triangle : mesh->triangles)
                {
                    std::array<TerrainPoint, 3> p;
                    for (std::size_t i = 0; i < 3; ++i)
                    {
                        need(triangle.indices[i] < mesh->vertices.size(), "Occupied terrain has an invalid index");
                        p[i] = mesh->vertices[triangle.indices[i]].position;
                    }
                    const double z_low = std::min({p[0].z, p[1].z, p[2].z}),
                                 z_high = std::max({p[0].z, p[1].z, p[2].z});
                    if (z_high < slab_low || z_low > slab_high)
                        continue;
                    // Top-down area: vertical faces stack nothing.
                    const double area = (p[1].x - p[0].x) * (p[2].y - p[0].y) - (p[2].x - p[0].x) * (p[1].y - p[0].y);
                    if (area == 0 || !std::isfinite(area))
                        continue;
                    const double tx0 = std::min({p[0].x, p[1].x, p[2].x}), tx1 = std::max({p[0].x, p[1].x, p[2].x}),
                                 ty0 = std::min({p[0].y, p[1].y, p[2].y}), ty1 = std::max({p[0].y, p[1].y, p[2].y});
                    auto cx0 = std::max(key_low_x, static_cast<std::int64_t>(std::floor(tx0 / options.cell_size))),
                         cx1 = std::min(key_high_x, static_cast<std::int64_t>(std::floor(tx1 / options.cell_size))),
                         cy0 = std::max(key_low_y, static_cast<std::int64_t>(std::floor(ty0 / options.cell_size))),
                         cy1 = std::min(key_high_y, static_cast<std::int64_t>(std::floor(ty1 / options.cell_size)));
                    if (cx0 > cx1 || cy0 > cy1)
                        continue;
                    const auto width = std::size_t(cx1 - cx0 + 1), rows = std::size_t(cy1 - cy0 + 1);
                    need(width <= options.max_tested_cells - work.tested_cells &&
                             rows <= (options.max_tested_cells - work.tested_cells) / width,
                         "Terrain paint occupancy test exceeds its work budget");
                    work.tested_cells += width * rows;
                    for (auto y = cy0; y <= cy1; ++y)
                        for (auto x = cx0; x <= cx1; ++x)
                        {
                            const double x0 = x * options.cell_size, x1 = (x + 1) * options.cell_size,
                                         y0 = y * options.cell_size, y1 = (y + 1) * options.cell_size;
                            // Separating axes: cell axes, then the three triangle edge normals.
                            // Touching edges/corners do not overlap (adjacent surfaces stay adjacent).
                            bool separated = tx1 <= x0 || tx0 >= x1 || ty1 <= y0 || ty0 >= y1;
                            for (std::size_t e = 0; e < 3 && !separated; ++e)
                            {
                                const auto &a = p[e], &b = p[(e + 1) % 3];
                                const double nx = -(b.y - a.y), ny = b.x - a.x;
                                auto project = [&](double px, double py) { return nx * px + ny * py; };
                                double t0 = project(p[0].x, p[0].y), t1 = t0;
                                for (std::size_t k = 1; k < 3; ++k)
                                {
                                    const double v = project(p[k].x, p[k].y);
                                    t0 = std::min(t0, v);
                                    t1 = std::max(t1, v);
                                }
                                const double c0 = project(x0, y0), c1 = project(x1, y0), c2 = project(x0, y1),
                                             c3 = project(x1, y1);
                                const double s0 = std::min({c0, c1, c2, c3}), s1 = std::max({c0, c1, c2, c3});
                                separated = t1 <= s0 || t0 >= s1;
                            }
                            if (!separated)
                                blocked.insert({x, y});
                        }
                }
            }
        }
        auto stamp = [&](TerrainPoint point) {
            need(work.stamps < options.max_stamps, "Terrain paint resampled stamp budget exceeded");
            ++work.stamps;
            auto low_x = static_cast<std::int64_t>(std::floor((point.x - options.radius) / options.cell_size));
            auto high_x = static_cast<std::int64_t>(std::floor((point.x + options.radius) / options.cell_size));
            auto low_y = static_cast<std::int64_t>(std::floor((point.y - options.radius) / options.cell_size));
            auto high_y = static_cast<std::int64_t>(std::floor((point.y + options.radius) / options.cell_size));
            const auto width = std::size_t(high_x - low_x + 1), height = std::size_t(high_y - low_y + 1);
            need(width <= options.max_tested_cells && height <= (options.max_tested_cells - work.tested_cells) / width,
                 "Terrain paint local stamp work budget exceeded");
            work.tested_cells += width * height;
            for (auto y = low_y; y <= high_y; ++y)
                for (auto x = low_x; x <= high_x; ++x)
                {
                    double dx = point.x - std::clamp(point.x, x * options.cell_size, (x + 1) * options.cell_size),
                           dy = point.y - std::clamp(point.y, y * options.cell_size, (y + 1) * options.cell_size);
                    // Zero-area tangencies do not paint a cell. This also keeps
                    // exact grid-boundary stamps symmetric on both sides.
                    if (terrain_brush_reach(dx, dy, 0, options.shape) < options.radius)
                    {
                        if (blocked.contains({x, y}) && !cells.contains({x, y}))
                            blocked_hits.insert({x, y});
                        else
                            insert_cell(cells, {x, y}, base_vertices, options);
                    }
                }
        };
        stamp(stroke.front());
        const double step = std::min(options.radius * .5, options.cell_size * .5);
        for (std::size_t index = 1; index < stroke.size(); ++index)
        {
            auto a = stroke[index - 1], b = stroke[index];
            double distance = std::hypot(b.x - a.x, b.y - a.y);
            if (distance == 0)
                continue;
            double requested = std::ceil(distance / step);
            need(requested <= double(options.max_stamps - work.stamps),
                 "Terrain paint stroke exceeds its resampling budget");
            auto count = static_cast<std::size_t>(requested);
            for (std::size_t i = 1; i <= count; ++i)
            {
                double t = double(i) / count;
                stamp({a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, options.height});
            }
        }
        work.blocked_cells = blocked_hits.size();
        if (cells.empty() && !blocked_hits.empty())
        {
            // The whole footprint lies on existing surfaces: no new geometry.
            output = TerrainMesh{};
            if (stats)
                *stats = work;
            return true;
        }
        need(!cells.empty(), "Terrain paint footprint is empty");
        std::vector<Key> order(cells.begin(), cells.end());
        std::sort(order.begin(), order.end(), [](Key a, Key b) { return a.y == b.y ? a.x < b.x : a.y < b.y; });
        TerrainMesh staged;
        staged.id = base ? base->id : 0;
        staged.materials = {options.material};
        staged.uv_projection = base ? base->uv_projection : UVProjection{};
        staged.triangles.reserve(order.size() * 2);
        std::unordered_map<Key, std::uint32_t, Hash> indices;
        // Existing vertices retain authored blend weights/UV/color. New grid
        // coverage starts in layer0; no material-paint data is regenerated.
        if (base)
        {
            staged.material_layers = base->material_layers;
            staged.vertices = base->vertices;
            for (std::uint32_t i = 0; i < base->vertices.size(); ++i)
                indices.emplace(vertex_key(base->vertices[i], options), i);
        }
        auto vertex = [&](Key key) {
            auto found = indices.find(key);
            if (found != indices.end())
                return found->second;
            need(staged.vertices.size() < options.max_vertices && staged.vertices.size() < UINT32_MAX,
                 "Terrain paint vertex budget exceeded");
            TerrainPoint point{key.x * options.cell_size, key.y * options.cell_size, options.height};
            need(finite(point), "Terrain paint footprint extends beyond the coordinate limit");
            auto index = static_cast<std::uint32_t>(staged.vertices.size());
            staged.vertices.push_back({point, {point.x / uv_units, point.y / uv_units}, {0, 0, 1}});
            indices.emplace(key, index);
            return index;
        };
        for (auto key : order)
        {
            auto a = vertex(key), b = vertex({key.x + 1, key.y}), c = vertex({key.x, key.y + 1}),
                 d = vertex({key.x + 1, key.y + 1});
            std::array<GameplayContents, 2> contents{};
            if (auto found = gameplay.find(key); found != gameplay.end())
                contents = found->second;
            staged.triangles.push_back({{a, b, d}, 0, contents[0]});
            staged.triangles.push_back({{a, d, c}, 0, contents[1]});
        }
        std::string reason;
        need(validate_terrain(staged, reason), "Generated terrain paint layer failed validation");
        work.total_cells = cells.size();
        work.added_cells = cells.size() - original_cells;
        output = std::move(staged);
        if (stats)
            *stats = work;
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool generate_terrain_paint(std::span<const TerrainPoint> stroke, double radius, double cell_size, double height,
                            std::string material, TerrainMesh &output, std::string &error, const TerrainMesh *base)
{
    TerrainPaintOptions options;
    options.radius = radius;
    options.cell_size = cell_size;
    options.height = height;
    options.material = std::move(material);
    return generate_terrain_paint(stroke, options, output, error, base);
}
bool terrain_paint_reaches(const TerrainMesh &mesh, std::span<const TerrainPoint> stroke, double radius)
{
    if (stroke.empty() || !(radius > 0) || mesh.kind != TerrainMeshKind::Surface)
        return false;
    const double r2 = radius * radius;
    for (const auto &vertex : mesh.vertices)
    {
        const auto &p = vertex.position;
        for (std::size_t i = 0; i < stroke.size(); ++i)
        {
            // Distance to the stroke segment (a single point when the stroke has one sample).
            const auto &a = stroke[i], &b = stroke[i + 1 < stroke.size() ? i + 1 : i];
            const double ux = b.x - a.x, uy = b.y - a.y, uz = b.z - a.z, wx = p.x - a.x, wy = p.y - a.y,
                         wz = p.z - a.z, length = ux * ux + uy * uy + uz * uz;
            const double t = length > 0 ? std::clamp((wx * ux + wy * uy + wz * uz) / length, 0., 1.) : 0.;
            const double dx = wx - ux * t, dy = wy - uy * t, dz = wz - uz * t;
            if (dx * dx + dy * dy + dz * dz < r2)
                return true;
        }
    }
    return false;
}
namespace
{
// Top-down triangle bins of one surface: point lookup for coplanar coverage.
struct FlatIndex
{
    const TerrainMesh *mesh{};
    std::vector<std::uint32_t> triangles; // subset of mesh triangles indexed
    double x0{}, y0{}, cell{};
    std::unordered_map<Key, std::vector<std::uint32_t>, Hash> bins;
    Key key(double x, double y) const
    {
        return {static_cast<std::int64_t>(std::floor((x - x0) / cell)),
                static_cast<std::int64_t>(std::floor((y - y0) / cell))};
    }
};
std::array<TerrainPoint, 3> corners(const TerrainMesh &mesh, const TerrainTriangle &t)
{
    return {mesh.vertices[t.indices[0]].position, mesh.vertices[t.indices[1]].position,
            mesh.vertices[t.indices[2]].position};
}
double top_area(const std::array<TerrainPoint, 3> &p)
{
    return (p[1].x - p[0].x) * (p[2].y - p[0].y) - (p[2].x - p[0].x) * (p[1].y - p[0].y);
}
bool build_index(const TerrainMesh &mesh, const std::vector<std::uint32_t> &subset, FlatIndex &index)
{
    index = {};
    index.mesh = &mesh;
    double x1 = -std::numeric_limits<double>::infinity(), y1 = x1;
    index.x0 = index.y0 = std::numeric_limits<double>::infinity();
    for (auto t : subset)
    {
        const auto p = corners(mesh, mesh.triangles[t]);
        if (top_area(p) == 0)
            continue;
        index.triangles.push_back(t);
        for (const auto &q : p)
        {
            index.x0 = std::min(index.x0, q.x);
            index.y0 = std::min(index.y0, q.y);
            x1 = std::max(x1, q.x);
            y1 = std::max(y1, q.y);
        }
    }
    if (index.triangles.empty())
        return false;
    // About one triangle per bin over the surface's top-down extent.
    index.cell = std::max(x1 - index.x0, y1 - index.y0) / std::sqrt(double(index.triangles.size()));
    if (!(index.cell > 0) || !std::isfinite(index.cell))
        return false;
    for (auto t : index.triangles)
    {
        const auto p = corners(mesh, mesh.triangles[t]);
        const auto low = index.key(std::min({p[0].x, p[1].x, p[2].x}), std::min({p[0].y, p[1].y, p[2].y})),
                   high = index.key(std::max({p[0].x, p[1].x, p[2].x}), std::max({p[0].y, p[1].y, p[2].y}));
        for (auto y = low.y; y <= high.y; ++y)
            for (auto x = low.x; x <= high.x; ++x)
                index.bins[{x, y}].push_back(t);
    }
    return true;
}
// The surface triangle under p whose plane p lies in. Coplanar means equal at the
// float32 resolution the GPU renders positions with (identical depth, so it fights).
bool locate(const FlatIndex &index, TerrainPoint p, std::uint32_t &triangle, std::array<double, 3> &w)
{
    auto found = index.bins.find(index.key(p.x, p.y));
    if (found == index.bins.end())
        return false;
    const double magnitude = std::max({std::abs(p.x), std::abs(p.y), std::abs(p.z), 1.});
    const double tolerance = magnitude * double(std::numeric_limits<float>::epsilon()) * 4;
    for (auto t : found->second)
    {
        const auto q = corners(*index.mesh, index.mesh->triangles[t]);
        const double area = top_area(q);
        std::array<double, 3> b{((q[1].x - p.x) * (q[2].y - p.y) - (q[2].x - p.x) * (q[1].y - p.y)) / area,
                                ((q[2].x - p.x) * (q[0].y - p.y) - (q[0].x - p.x) * (q[2].y - p.y)) / area, 0};
        b[2] = 1 - b[0] - b[1];
        // Barycentric rounding on shared edges/corners only.
        constexpr double edge = 1e-9;
        if (b[0] < -edge || b[1] < -edge || b[2] < -edge)
            continue;
        const double z = b[0] * q[0].z + b[1] * q[1].z + b[2] * q[2].z;
        if (std::abs(z - p.z) > tolerance)
            continue;
        triangle = t;
        w = b;
        return true;
    }
    return false;
}
struct Box
{
    TerrainPoint low{}, high{};
};
Box mesh_box(const TerrainMesh &m)
{
    Box box{m.vertices.front().position, m.vertices.front().position};
    for (const auto &v : m.vertices)
    {
        box.low = {std::min(box.low.x, v.position.x), std::min(box.low.y, v.position.y),
                   std::min(box.low.z, v.position.z)};
        box.high = {std::max(box.high.x, v.position.x), std::max(box.high.y, v.position.y),
                    std::max(box.high.z, v.position.z)};
    }
    return box;
}
bool boxes_meet(const Box &a, const Box &b)
{
    return a.low.x <= b.high.x && b.low.x <= a.high.x && a.low.y <= b.high.y && b.low.y <= a.high.y &&
           a.low.z <= b.high.z && b.low.z <= a.high.z;
}
// Upper triangle names/weights at each of its corners.
std::vector<std::pair<std::string, std::array<float, 3>>> triangle_materials(const TerrainMesh &mesh,
                                                                              const TerrainTriangle &t)
{
    std::vector<std::pair<std::string, std::array<float, 3>>> result;
    if (mesh.material_layers.empty())
    {
        result.push_back({mesh.materials.at(t.material), {1, 1, 1}});
        return result;
    }
    for (std::size_t layer = 0; layer < mesh.material_layers.size(); ++layer)
    {
        std::array<float, 3> w{};
        for (std::size_t i = 0; i < 3; ++i)
            w[i] = mesh.vertices[t.indices[i]].material_weights[layer];
        if (w[0] > 0 || w[1] > 0 || w[2] > 0)
            result.push_back({mesh.material_layers[layer], w});
    }
    return result;
}
// Terrains is const for detection (no writes compile) and mutable for the merge.
template <class Terrains> bool overlap_pass(Terrains &terrains, TerrainOverlapReport &report)
{
    std::vector<std::uint8_t> removed(terrains.size());
    // Bounds once per mesh; a merge only shrinks the upper mesh, so stale boxes stay conservative.
    std::vector<Box> boxes(terrains.size());
    for (std::size_t i = 0; i < terrains.size(); ++i)
        if (!terrains[i].vertices.empty())
            boxes[i] = mesh_box(terrains[i]);
    auto touch = [&](std::uint64_t id) {
        if (std::find(report.touched.begin(), report.touched.end(), id) == report.touched.end())
            report.touched.push_back(id);
    };
    for (std::size_t upper = 1; upper < terrains.size(); ++upper)
        for (std::size_t lower = 0; lower < upper; ++lower)
        {
            auto &top = terrains[upper];
            auto &bottom = terrains[lower];
            if (removed[upper] || removed[lower] || top.kind != TerrainMeshKind::Surface ||
                bottom.kind != TerrainMeshKind::Surface || top.triangles.empty() || bottom.triangles.empty() ||
                top.vertices.empty() || bottom.vertices.empty() || !boxes_meet(boxes[upper], boxes[lower]))
                continue;
            std::vector<std::uint32_t> all(bottom.triangles.size());
            for (std::uint32_t i = 0; i < all.size(); ++i)
                all[i] = i;
            FlatIndex below;
            if (!build_index(bottom, all, below))
                continue;
            // An upper triangle is covered when its corners, edge midpoints and centroid
            // all lie on the lower surface.
            std::vector<std::uint32_t> covered;
            std::vector<std::uint32_t> centre_triangle;
            for (std::uint32_t t = 0; t < top.triangles.size(); ++t)
            {
                const auto p = corners(top, top.triangles[t]);
                if (top_area(p) == 0)
                    continue;
                const TerrainPoint centre{(p[0].x + p[1].x + p[2].x) / 3, (p[0].y + p[1].y + p[2].y) / 3,
                                          (p[0].z + p[1].z + p[2].z) / 3};
                std::array<TerrainPoint, 7> samples{
                    centre, p[0], p[1], p[2],
                    TerrainPoint{(p[0].x + p[1].x) / 2, (p[0].y + p[1].y) / 2, (p[0].z + p[1].z) / 2},
                    TerrainPoint{(p[1].x + p[2].x) / 2, (p[1].y + p[2].y) / 2, (p[1].z + p[2].z) / 2},
                    TerrainPoint{(p[2].x + p[0].x) / 2, (p[2].y + p[0].y) / 2, (p[2].z + p[0].z) / 2}};
                std::uint32_t under{}, first{};
                std::array<double, 3> w{};
                bool all_on = true;
                for (std::size_t i = 0; i < samples.size() && all_on; ++i)
                {
                    all_on = locate(below, samples[i], under, w);
                    if (i == 0)
                        first = under;
                }
                if (!all_on)
                    continue;
                covered.push_back(t);
                centre_triangle.push_back(first);
            }
            if (covered.empty())
                continue;
            report.overlapping_triangles += covered.size();
            touch(top.id);
            touch(bottom.id);
            if constexpr (!std::is_const_v<Terrains>)
            {
            constexpr std::size_t max_layers = std::tuple_size_v<decltype(TerrainVertex::material_weights)>;
            // Lower blend layers: explicit layers, or its single material as the base layer.
            std::vector<std::string> layers = bottom.material_layers;
            if (layers.empty())
            {
                if (bottom.materials.size() != 1)
                {
                    report.kept_triangles += covered.size();
                    report.problems.push_back("Terrain " + std::to_string(bottom.id) + " uses " +
                                              std::to_string(bottom.materials.size()) +
                                              " per-triangle materials, so terrain " + std::to_string(top.id) +
                                              " cannot become its blend layer; overlap kept");
                    continue;
                }
                layers.push_back(bottom.materials.front());
            }
            std::vector<std::uint32_t> movable;
            const auto kept_before = report.kept_triangles;
            for (std::size_t i = 0; i < covered.size(); ++i)
            {
                const auto &triangle = top.triangles[covered[i]];
                if (triangle.gameplay_contents != bottom.triangles[centre_triangle[i]].gameplay_contents)
                {
                    ++report.kept_triangles;
                    continue;
                }
                auto names = triangle_materials(top, triangle);
                auto next = layers;
                for (const auto &[name, w] : names)
                    if (std::find(next.begin(), next.end(), name) == next.end())
                        next.push_back(name);
                if (next.size() > max_layers)
                {
                    ++report.kept_triangles;
                    continue;
                }
                layers = std::move(next);
                movable.push_back(covered[i]);
            }
            if (report.kept_triangles != kept_before)
                report.problems.push_back("Terrain " + std::to_string(top.id) + " over terrain " +
                                          std::to_string(bottom.id) +
                                          ": triangles with other gameplay contents or more than " +
                                          std::to_string(max_layers) + " blend materials were kept");
            if (movable.empty())
                continue;
            // Without layers every weight is already {1,0,0,0}: the single material is layer 0.
            bottom.material_layers = layers;
            // Lower vertices inside the moved area take the upper surface's material
            // weights there; the blend fades across the lower surface's next edge.
            FlatIndex above;
            if (build_index(top, movable, above))
                for (auto &vertex : bottom.vertices)
                {
                    std::uint32_t t{};
                    std::array<double, 3> w{};
                    if (!locate(above, vertex.position, t, w))
                        continue;
                    std::array<float, 4> weights{};
                    for (const auto &[name, corner] : triangle_materials(top, top.triangles[t]))
                    {
                        const auto slot = std::size_t(std::find(layers.begin(), layers.end(), name) - layers.begin());
                        weights[slot] += float(w[0] * corner[0] + w[1] * corner[1] + w[2] * corner[2]);
                    }
                    float sum = 0;
                    for (auto &value : weights)
                        sum += value = std::clamp(value, 0.f, 1.f);
                    if (sum > 0)
                    {
                        for (auto &value : weights)
                            value /= sum;
                        vertex.material_weights = weights;
                    }
                }
            // Remove the moved triangles and their now-unused vertices from the upper mesh.
            std::vector<std::uint8_t> drop(top.triangles.size());
            for (auto t : movable)
                drop[t] = 1;
            std::vector<TerrainTriangle> kept;
            for (std::size_t t = 0; t < top.triangles.size(); ++t)
                if (!drop[t])
                    kept.push_back(top.triangles[t]);
            std::vector<std::uint32_t> remap(top.vertices.size(), UINT32_MAX);
            std::vector<TerrainVertex> vertices;
            for (auto &triangle : kept)
                for (auto &index : triangle.indices)
                {
                    if (remap[index] == UINT32_MAX)
                    {
                        remap[index] = std::uint32_t(vertices.size());
                        vertices.push_back(top.vertices[index]);
                    }
                    index = remap[index];
                }
            top.triangles = std::move(kept);
            top.vertices = std::move(vertices);
            report.merged_triangles += movable.size();
            if (top.triangles.empty())
                removed[upper] = 1;
            }
        }
    if constexpr (!std::is_const_v<Terrains>)
    {
        std::vector<TerrainMesh> result;
        result.reserve(terrains.size());
        for (std::size_t i = 0; i < terrains.size(); ++i)
            if (removed[i])
                ++report.removed_meshes;
            else
                result.push_back(std::move(terrains[i]));
        terrains = std::move(result);
    }
    return true;
}
}
bool find_terrain_overlaps(const std::vector<TerrainMesh> &terrains, TerrainOverlapReport &report, std::string &error)
{
    error.clear();
    report = {};
    try
    {
        return overlap_pass(terrains, report);
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool merge_terrain_overlaps(std::vector<TerrainMesh> &terrains, TerrainOverlapReport &report, std::string &error)
{
    error.clear();
    report = {};
    try
    {
        auto staged = terrains;
        TerrainOverlapReport work;
        overlap_pass(staged, work);
        for (const auto &mesh : staged)
            if (std::find(work.touched.begin(), work.touched.end(), mesh.id) != work.touched.end())
            {
                std::string reason;
                need(validate_terrain(mesh, reason), "Merged terrain failed validation");
            }
        terrains = std::move(staged);
        report = std::move(work);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
