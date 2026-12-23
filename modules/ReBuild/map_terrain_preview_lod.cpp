// Original bounded preview tessellation. No authored geometry is modified.
#include "modules/ReBuild/map_terrain_preview_lod.hpp"
#include "foundation/map_parallel.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>
namespace rsr::map
{
namespace
{
// Grid slots store u32 vertex ids; memory and work are bounded by the option budgets.
constexpr std::size_t mib = 1024u * 1024u, max_vertices = std::size_t((std::numeric_limits<std::uint32_t>::max)()),
                      max_triangles = max_vertices;
constexpr std::uint32_t absent = std::numeric_limits<std::uint32_t>::max();
void need(bool good, const char *why)
{
    if (!good)
        throw std::runtime_error(why);
}
struct Budget
{
    const TerrainPreviewLodOptions &o;
    std::size_t bytes{}, work{};
    void check() const
    {
        need(!o.cancel || !o.cancel->load(std::memory_order_relaxed), "Terrain preview LOD cancelled");
    }
    void charge(std::size_t count, std::size_t width)
    {
        need(width && bytes <= o.memory_budget && count <= (o.memory_budget - bytes) / width,
             "Terrain preview LOD exceeds its conservative source/scratch/output memory budget");
        bytes += count * width;
    }
    void tick(std::size_t count = 1)
    {
        need(work <= o.work_budget && count <= o.work_budget - work, "Terrain preview LOD work budget exceeded");
        work += count;
        if ((work & 255) == 0)
            check();
    }
};
struct GridPoint
{
    std::uint32_t x{}, y{};
};
struct Cell
{
    std::array<std::uint32_t, 2> triangle{absent, absent};
    std::array<std::uint8_t, 2> mask{};
};
void axis(std::vector<double> &values)
{
    std::sort(values.begin(), values.end());
    values.erase(std::unique(values.begin(), values.end()), values.end());
    need(values.size() >= 2 && values.size() <= 4097,
         "Terrain preview LOD needs a bounded two-dimensional XY heightfield");
    const double spacing = (values.back() - values.front()) / (values.size() - 1);
    need(std::isfinite(spacing) && spacing > 1e-8, "Terrain preview LOD grid spacing is invalid");
    for (std::size_t i = 0; i < values.size(); ++i)
        need(std::abs(values[i] - (values.front() + i * spacing)) <= std::max(1e-8, spacing * 1e-8),
             "Terrain preview LOD requires regular XY samples; this mesh remains exact");
}
bool normal_matches(const TerrainVertex &p, const TerrainVertex &q, const TerrainVertex &r, const TerrainVertex &v,
                    double u, double w)
{
    // Retain every nonuniform RGBA field exactly, including alpha-only detail.
    // Current preview reduction has no claimed color-interpolation error budget.
    for (unsigned c = 0; c < 4; ++c)
        if (p.color[c] != q.color[c] || p.color[c] != r.color[c] || p.color[c] != v.color[c])
            return false;
    for (unsigned c = 0; c < 4; ++c)
        if (p.material_weights[c] != q.material_weights[c] || p.material_weights[c] != r.material_weights[c] ||
            p.material_weights[c] != v.material_weights[c])
            return false;
    // Native raw normal interpolation is part of the preview appearance. Keep
    // strong authored directional changes, small-magnitude special normals and
    // nonaffine normal detail exact even when positions and UVs look planar.
    const std::array<double, 3> a = {double(float(p.normal.x)), double(float(p.normal.y)), double(float(p.normal.z))},
                                b = {double(float(q.normal.x)), double(float(q.normal.y)), double(float(q.normal.z))},
                                c = {double(float(r.normal.x)), double(float(r.normal.y)), double(float(r.normal.z))},
                                n = {double(float(v.normal.x)), double(float(v.normal.y)), double(float(v.normal.z))};
    double aa = 0, nn = 0, an = 0;
    for (unsigned i = 0; i < 3; ++i)
    {
        aa += a[i] * a[i];
        nn += n[i] * n[i];
        an += a[i] * n[i];
        const auto expected = a[i] + (b[i] - a[i]) * u + (c[i] - a[i]) * w;
        if (std::abs(n[i] - expected) > .005)
            return false;
    }
    return aa >= .0625 && nn >= .0625 && an / std::sqrt(aa * nn) >= .9659258262890683; // 15 degrees.
}
double xy_area(const TerrainVertex &a, const TerrainVertex &b, const TerrainVertex &c, bool packed = false)
{
    const auto x = [&](const TerrainVertex &v) {
        return packed ? double(float(v.position.x)) : v.position.x;
    };
    const auto y = [&](const TerrainVertex &v) {
        return packed ? double(float(v.position.y)) : v.position.y;
    };
    return (x(b) - x(a)) * (y(c) - y(a)) - (y(b) - y(a)) * (x(c) - x(a));
}
}
bool build_terrain_preview_lod(const TerrainMesh &source, TerrainPreviewLod &output, const TerrainPreviewLodOptions &o,
                               std::string &error)
{
    error.clear();
    try
    {
        need((o.stride == 4 || o.stride == 8 || o.stride == 16) && std::isfinite(o.max_height_error) &&
                 o.max_height_error >= 0 && o.max_height_error <= 4096 && std::isfinite(o.max_uv_error) &&
                 o.max_uv_error >= 0 && o.max_uv_error <= 1e-4 && (!o.memory_budget || o.memory_budget >= mib) &&
                 o.work_budget,
             "Invalid terrain preview LOD limits");
        need(source.kind == TerrainMeshKind::Surface, "Terrain preview LOD does not simplify decals");
        need(!source.vertices.empty() && source.vertices.size() <= max_vertices && !source.triangles.empty() &&
                 source.triangles.size() <= max_triangles,
             "Terrain preview LOD source exceeds the u32 vertex/triangle index");
        auto resolved = o;
        resolved.memory_budget = map_memory_budget(o.memory_budget);
        Budget budget{resolved};
        budget.check();
        budget.charge(1, sizeof(TerrainMesh) + sizeof(TerrainPreviewLod) + 4096);
        budget.charge(source.vertices.capacity(), sizeof(TerrainVertex));
        budget.charge(source.triangles.capacity(), sizeof(TerrainTriangle));
        budget.charge(source.materials.capacity(), sizeof(std::string));
        for (const auto &name : source.materials)
            budget.charge(name.capacity() + 1, 1);
        budget.charge(source.vertices.size(), sizeof(double) * 2 + sizeof(GridPoint));
        budget.charge(source.triangles.size(), sizeof(TerrainTriangle));
        budget.charge(o.stride * 4, sizeof(std::uint32_t));
        if (!validate_terrain(source, error))
            return false;
        std::vector<double> xs, ys;
        xs.reserve(source.vertices.size());
        ys.reserve(source.vertices.size());
        for (const auto &v : source.vertices)
        {
            budget.tick();
            need(std::abs(v.position.x) <= 1e7 && std::abs(v.position.y) <= 1e7 && std::abs(v.position.z) <= 1e7 &&
                     std::isfinite(float(v.uv[0])) && std::isfinite(float(v.uv[1])) &&
                     std::isfinite(float(v.normal.x)) && std::isfinite(float(v.normal.y)) &&
                     std::isfinite(float(v.normal.z)),
                 "Terrain preview LOD source exceeds native finite coordinate/UV bounds");
            xs.push_back(v.position.x);
            ys.push_back(v.position.y);
        }
        axis(xs);
        axis(ys);
        budget.check();
        need(xs.size() <= SIZE_MAX / ys.size(), "Terrain preview LOD sparse-grid extent overflows the address space");
        const auto columns = xs.size(), rows = ys.size(), slots = columns * rows,
                   cells_count = (columns - 1) * (rows - 1);
        budget.charge(slots, sizeof(std::uint32_t));
        budget.charge(cells_count, sizeof(Cell));
        std::vector<std::uint32_t> grid(slots, absent);
        std::vector<GridPoint> positions;
        positions.reserve(source.vertices.size());
        for (std::uint32_t i = 0; i < source.vertices.size(); ++i)
        {
            budget.tick();
            const auto &p = source.vertices[i].position;
            const auto x = std::size_t(std::lower_bound(xs.begin(), xs.end(), p.x) - xs.begin()),
                       y = std::size_t(std::lower_bound(ys.begin(), ys.end(), p.y) - ys.begin());
            need(grid[y * columns + x] == absent,
                 "Terrain preview LOD found multiple indexed vertices at one XY sample; preserve this UV/geometry "
                 "island exactly");
            grid[y * columns + x] = i;
            positions.push_back({std::uint32_t(x), std::uint32_t(y)});
        }
        std::vector<Cell> cells(cells_count);
        for (std::uint32_t i = 0; i < source.triangles.size(); ++i)
        {
            budget.tick();
            const auto &t = source.triangles[i];
            const auto a = positions[t.indices[0]], b = positions[t.indices[1]], c = positions[t.indices[2]];
            const auto left = std::min({a.x, b.x, c.x}), right = std::max({a.x, b.x, c.x}),
                       bottom = std::min({a.y, b.y, c.y}), top = std::max({a.y, b.y, c.y});
            need(right == left + 1 && top == bottom + 1 &&
                     xy_area(source.vertices[t.indices[0]], source.vertices[t.indices[1]],
                             source.vertices[t.indices[2]]) > 0 &&
                     xy_area(source.vertices[t.indices[0]], source.vertices[t.indices[1]],
                             source.vertices[t.indices[2]], true) > 0,
                 "Terrain preview LOD requires consistently upward unit-cell heightfield triangles");
            auto &cell = cells[std::size_t(bottom) * (columns - 1) + left];
            const unsigned slot = cell.triangle[0] == absent ? 0 : 1;
            need(cell.triangle[slot] == absent, "Terrain preview LOD found overlapping/duplicate cell triangles");
            unsigned mask = 0;
            for (auto p : {a, b, c})
                mask |= 1u << ((p.x - left) + 2 * (p.y - bottom));
            need(mask == 7 || mask == 11 || mask == 13 || mask == 14,
                 "Terrain preview LOD cell corner coverage is invalid");
            cell.triangle[slot] = i;
            cell.mask[slot] = std::uint8_t(mask);
        }
        for (const auto &cell : cells)
            if (cell.triangle[1] != absent)
            {
                budget.tick();
                const auto a = cell.mask[0], b = cell.mask[1];
                need((a == 7 && b == 14) || (a == 14 && b == 7) || (a == 11 && b == 13) || (a == 13 && b == 11),
                     "Terrain preview LOD found overlapping or inconsistent cell diagonals");
            }
        TerrainPreviewLod staged;
        staged.triangles.reserve(source.triangles.size());
        staged.stats.source_triangles = source.triangles.size();
        std::vector<std::uint32_t> rim;
        rim.reserve(o.stride * 4);
        for (std::size_t y0 = 0; y0 + 1 < rows; y0 += o.stride)
            for (std::size_t x0 = 0; x0 + 1 < columns; x0 += o.stride)
            {
                budget.check();
                const auto x1 = std::min(x0 + o.stride, columns - 1), y1 = std::min(y0 + o.stride, rows - 1);
                bool simplify = x1 - x0 == o.stride && y1 - y0 == o.stride;
                const TerrainTriangle *first = nullptr;
                for (auto y = y0; y < y1; ++y)
                    for (auto x = x0; x < x1; ++x)
                    {
                        budget.tick();
                        const auto &cell = cells[y * (columns - 1) + x];
                        if (cell.triangle[0] == absent || cell.triangle[1] == absent)
                            simplify = false;
                        for (auto ti : cell.triangle)
                            if (ti != absent)
                            {
                                const auto &t = source.triangles[ti];
                                if (!first)
                                    first = &t;
                                else if (t.material != first->material ||
                                         t.gameplay_contents != first->gameplay_contents)
                                    simplify = false;
                            }
                    }
                double max_height_deviation = 0, max_uv_deviation = 0;
                if (simplify)
                {
                    const auto &p = source.vertices[grid[y0 * columns + x0]],
                               q = source.vertices[grid[y0 * columns + x1]],
                               r = source.vertices[grid[y1 * columns + x0]];
                    const auto dx = double(float(q.position.x)) - double(float(p.position.x)),
                               dy = double(float(r.position.y)) - double(float(p.position.y));
                    for (auto y = y0; y <= y1; ++y)
                        for (auto x = x0; x <= x1; ++x)
                        {
                            budget.tick();
                            const auto index = grid[y * columns + x];
                            if (index == absent)
                            {
                                simplify = false;
                                continue;
                            }
                            const auto &v = source.vertices[index];
                            const auto u = (double(float(v.position.x)) - double(float(p.position.x))) / dx,
                                       w = (double(float(v.position.y)) - double(float(p.position.y))) / dy;
                            const auto height = double(float(p.position.z)) +
                                                (double(float(q.position.z)) - double(float(p.position.z))) * u +
                                                (double(float(r.position.z)) - double(float(p.position.z))) * w;
                            max_height_deviation =
                                std::max(max_height_deviation, std::abs(double(float(v.position.z)) - height));
                            for (unsigned axis_index = 0; axis_index < 2; ++axis_index)
                            {
                                const auto uv =
                                    double(float(p.uv[axis_index])) +
                                    (double(float(q.uv[axis_index])) - double(float(p.uv[axis_index]))) * u +
                                    (double(float(r.uv[axis_index])) - double(float(p.uv[axis_index]))) * w;
                                max_uv_deviation =
                                    std::max(max_uv_deviation, std::abs(double(float(v.uv[axis_index])) - uv));
                            }
                            if (!normal_matches(p, q, r, v, u, w))
                                simplify = false;
                        }
                    simplify = simplify && max_height_deviation <= o.max_height_error * .5 &&
                               max_uv_deviation <= o.max_uv_error * .5;
                }
                if (simplify)
                {
                    rim.clear();
                    for (auto x = x0; x < x1; ++x)
                        rim.push_back(grid[y0 * columns + x]);
                    for (auto y = y0; y < y1; ++y)
                        rim.push_back(grid[y * columns + x1]);
                    for (auto x = x1; x > x0; --x)
                        rim.push_back(grid[y1 * columns + x]);
                    for (auto y = y1; y > y0; --y)
                        rim.push_back(grid[y * columns + x0]);
                    const auto center = grid[(y0 + o.stride / 2) * columns + x0 + o.stride / 2];
                    for (std::size_t i = 0; i < rim.size(); ++i)
                    {
                        budget.tick();
                        const auto a = rim[i], b = rim[(i + 1) % rim.size()];
                        if (a == absent || b == absent || center == absent ||
                            xy_area(source.vertices[center], source.vertices[a], source.vertices[b], true) <= 1e-12)
                        {
                            simplify = false;
                            break;
                        }
                    }
                    if (simplify)
                    {
                        for (std::size_t i = 0; i < rim.size(); ++i)
                            staged.triangles.push_back({{center, rim[i], rim[(i + 1) % rim.size()]},
                                                        first->material,
                                                        first->gameplay_contents});
                        ++staged.stats.simplified_blocks;
                        staged.stats.height_error_bound =
                            std::max(staged.stats.height_error_bound, max_height_deviation * 2);
                        staged.stats.uv_error_bound = std::max(staged.stats.uv_error_bound, max_uv_deviation * 2);
                    }
                }
                if (!simplify)
                {
                    ++staged.stats.retained_blocks;
                    for (auto y = y0; y < y1; ++y)
                        for (auto x = x0; x < x1; ++x)
                            for (auto index : cells[y * (columns - 1) + x].triangle)
                                if (index != absent)
                                    staged.triangles.push_back(source.triangles[index]);
                }
            }
        budget.check();
        staged.stats.preview_triangles = staged.triangles.size();
        staged.stats.work_units = budget.work;
        staged.stats.retained_bytes = sizeof(TerrainPreviewLod) + staged.triangles.capacity() * sizeof(TerrainTriangle);
        need(staged.triangles.size() <= source.triangles.size(),
             "Terrain preview LOD unexpectedly increased triangle count");
        output = std::move(staged);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
