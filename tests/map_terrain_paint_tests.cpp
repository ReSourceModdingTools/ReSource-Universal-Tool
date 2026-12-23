// Original authored paint footprints and independent grid/topology oracles.
#include "formats/map_terrain_paint.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>

namespace rsr::map
{
namespace
{
using Key = std::pair<long long, long long>;
void need(bool good, const char *why)
{
    if (!good)
        throw std::runtime_error(why);
}
void need(bool passed, const std::string &text)
{
    if (!passed)
        need(false, text.c_str());
}
std::set<Key> cells(const TerrainMesh &mesh, double grid)
{
    std::set<Key> result;
    for (auto &triangle : mesh.triangles)
    {
        double x = std::numeric_limits<double>::infinity(), y = x;
        for (auto index : triangle.indices)
        {
            auto p = mesh.vertices[index].position;
            x = std::min(x, p.x);
            y = std::min(y, p.y);
        }
        result.emplace(std::llround(x / grid), std::llround(y / grid));
    }
    return result;
}
bool same(const TerrainMesh &a, const TerrainMesh &b)
{
    if (a.id != b.id || a.materials != b.materials || a.vertices.size() != b.vertices.size() ||
        a.triangles.size() != b.triangles.size())
        return false;
    for (std::size_t i = 0; i < a.vertices.size(); ++i)
    {
        auto &x = a.vertices[i];
        auto &y = b.vertices[i];
        if (x.position.x != y.position.x || x.position.y != y.position.y || x.position.z != y.position.z ||
            x.normal.x != y.normal.x || x.normal.y != y.normal.y || x.normal.z != y.normal.z || x.uv != y.uv)
            return false;
    }
    for (std::size_t i = 0; i < a.triangles.size(); ++i)
        if (a.triangles[i].indices != b.triangles[i].indices || a.triangles[i].material != b.triangles[i].material)
            return false;
    return true;
}
void topology(const TerrainMesh &mesh, double grid, double height)
{
    std::set<Key> positions;
    std::map<std::pair<std::uint32_t, std::uint32_t>, unsigned> edges;
    for (auto &vertex : mesh.vertices)
    {
        need(positions.emplace(std::llround(vertex.position.x / grid), std::llround(vertex.position.y / grid)).second,
             "Paint duplicates a shared grid vertex");
        need(vertex.position.z == height && vertex.normal.x == 0 && vertex.normal.y == 0 && vertex.normal.z == 1,
             "Paint height/up normals incorrect");
        need(vertex.uv[0] == vertex.position.x / 256 && vertex.uv[1] == vertex.position.y / 256,
             "Paint UV discontinuity");
    }
    for (auto &triangle : mesh.triangles)
    {
        auto a = mesh.vertices[triangle.indices[0]].position, b = mesh.vertices[triangle.indices[1]].position,
             c = mesh.vertices[triangle.indices[2]].position;
        need((b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x) > 0, "Paint winding is not upward");
        for (std::size_t j = 0; j < 3; ++j)
        {
            auto x = triangle.indices[j], y = triangle.indices[(j + 1) % 3];
            if (x > y)
                std::swap(x, y);
            need(++edges[{x, y}] <= 2, "Paint emitted a nonmanifold edge");
        }
    }
    need(mesh.vertices.size() < mesh.triangles.size() * 3, "Paint did not share indexed vertices");
}
}
void test_map_terrain_paint()
{
    TerrainPaintOptions options;
    options.radius = 16;
    options.cell_size = 4;
    options.height = 24;
    options.material = "terrain/paint-test";
    const std::vector<TerrainPoint> dot = {{0, 0, 500}};
    TerrainMesh circle;
    TerrainPaintStats stats;
    std::string error;
    need(generate_terrain_paint(dot, options, circle, error, nullptr, &stats), error);
    topology(circle, 4, 24);
    auto footprint = cells(circle, 4);
    need(footprint.size() * 2 == circle.triangles.size() && stats.stamps == 1 && stats.total_cells == footprint.size(),
         "Circle paint must emit two triangles per touched cell");
    need(footprint.size() < 64 && !footprint.contains({3, 3}) && !footprint.contains({-4, -4}),
         "Circle paint filled its whole bounding rectangle");
    double low_x = 1e30, high_x = -1e30, low_y = 1e30, high_y = -1e30;
    for (auto &vertex : circle.vertices)
    {
        low_x = std::min(low_x, vertex.position.x);
        high_x = std::max(high_x, vertex.position.x);
        low_y = std::min(low_y, vertex.position.y);
        high_y = std::max(high_y, vertex.position.y);
    }
    need(low_x == -16 && high_x == 16 && low_y == -16 && high_y == 16, "Grid-aligned circle footprint is asymmetric");
    for (auto [x, y] : footprint)
    {
        double dx = std::clamp(0., x * 4., (x + 1) * 4.), dy = std::clamp(0., y * 4., (y + 1) * 4.);
        need(dx * dx + dy * dy < 16 * 16, "Paint emitted an untouched circle cell");
    }
    TerrainMesh deterministic;
    need(generate_terrain_paint(dot, options, deterministic, error) && same(circle, deterministic),
         "Paint output ordering is nondeterministic");

    options.radius = 8;
    std::vector<TerrainPoint> line = {{0, 0, 0}, {512, 0, 0}};
    TerrainMesh ribbon;
    need(generate_terrain_paint(line, options, ribbon, error, nullptr, &stats), error);
    topology(ribbon, 4, 24);
    auto band = cells(ribbon, 4);
    for (long long x = 0; x < 128; ++x)
        need(band.contains({x, -1}) && band.contains({x, 0}), "Resampled brush stroke left a gap along its centerline");
    need(stats.stamps > 2 && stats.tested_cells < 20000,
         "Paint stroke did not resample or exceeded local-work expectation");
    options.radius = 4;
    std::vector<TerrainPoint> elbow = {{0, 0, 0}, {1024, 0, 0}, {1024, 1024, 0}};
    TerrainMesh path;
    need(generate_terrain_paint(elbow, options, path, error, nullptr, &stats), error);
    auto path_cells = cells(path, 4);
    need(!path_cells.contains({128, 128}) && path_cells.size() < 4096 && stats.tested_cells < 20000,
         "Paint scanned/filled a thin stroke's huge global rectangle");

    options.radius = 8;
    std::vector<TerrainPoint> first = {{0, 0, 0}, {64, 0, 0}}, second = {{64, 0, 0}, {128, 0, 0}};
    TerrainMesh base, addition, merged;
    need(generate_terrain_paint(first, options, base, error) &&
             generate_terrain_paint(second, options, addition, error),
         "Paint merge fixtures failed");
    base.id = 42;
    auto expected = cells(base, 4);
    auto extra = cells(addition, 4);
    expected.insert(extra.begin(), extra.end());
    need(generate_terrain_paint(second, options, merged, error, &base, &stats) && merged.id == 42 &&
             cells(merged, 4) == expected,
         "Paint layer extension lost grid identity or cells");
    topology(merged, 4, 24);
    auto unchanged = merged;
    need(generate_terrain_paint(second, options, merged, error, &merged, &stats) && same(merged, unchanged) &&
             stats.added_cells == 0,
         "Alias/idempotent layer paint changed existing geometry");

    auto preserved = merged;
    TerrainPaintStats preserved_stats{9, 8, 7, 6, 5};
    stats = preserved_stats;
    auto refuse = [&](std::span<const TerrainPoint> stroke, TerrainPaintOptions bad,
                      const TerrainMesh *bad_base = nullptr) {
        need(!generate_terrain_paint(stroke, bad, merged, error, bad_base, &stats) && !error.empty(),
             "Invalid paint input was admitted");
        need(same(merged, preserved) && stats.input_points == preserved_stats.input_points &&
                 stats.total_cells == preserved_stats.total_cells,
             "Paint refusal partially replaced output or statistics");
    };
    auto bad = options;
    bad.radius = std::numeric_limits<double>::quiet_NaN();
    refuse(dot, bad);
    refuse({}, options);
    std::vector<TerrainPoint> nonfinite = {{0, 0, std::numeric_limits<double>::infinity()}};
    refuse(nonfinite, options);
    bad = options;
    bad.max_cells = 1;
    refuse(dot, bad);
    bad = options;
    bad.max_vertices = 4;
    refuse(dot, bad);
    bad = options;
    bad.max_triangles = 2;
    refuse(dot, bad);
    bad = options;
    bad.max_tested_cells = 1;
    refuse(dot, bad);
    bad = options;
    bad.max_stamps = 3;
    refuse(line, bad);
    bad = options;
    bad.memory_budget = 1024 * 1024;
    std::vector<TerrainPoint> long_line = {{0, 0, 0}, {4096, 0, 0}};
    refuse(long_line, bad);
    auto sculpted = base;
    sculpted.vertices[0].position.z += 1;
    refuse(dot, options, &sculpted);
    auto uv_changed = base;
    uv_changed.vertices[0].uv[0] += .01;
    refuse(dot, options, &uv_changed);
    auto different = options;
    different.material = "terrain/other";
    refuse(dot, different, &base);
    different = options;
    different.cell_size = 6;
    refuse(dot, different, &base);
    auto partial = base;
    partial.triangles.pop_back();
    refuse(dot, options, &partial);
    auto duplicate = base;
    duplicate.triangles[1] = duplicate.triangles[0];
    refuse(dot, options, &duplicate);
    std::vector<TerrainPoint> world_edge = {{9999999, 0, 0}};
    refuse(world_edge, options);
}
}
