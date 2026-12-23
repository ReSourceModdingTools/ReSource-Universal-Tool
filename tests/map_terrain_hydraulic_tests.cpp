#include "modules/ReBuild/map_terrain_hydraulic.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace rsr::map
{
namespace
{
void need(bool pass, const char *why)
{
    if (!pass)
        throw std::runtime_error(why);
}
void need(bool passed, const std::string &text)
{
    if (!passed)
        need(false, text.c_str());
}
TerrainMesh slope()
{
    auto m = make_flat_terrain_grid(12, 12, 16, "world/test-soil");
    m.id = 7;
    for (auto &v : m.vertices)
        v.position.z = 64 + .14 * v.position.x + .06 * v.position.y +
                       7 * std::sin(v.position.x * .09) * std::cos(v.position.y * .07);
    return m;
}
bool same_heights(const TerrainMesh &a, const TerrainMesh &b)
{
    if (a.vertices.size() != b.vertices.size())
        return false;
    for (std::size_t i = 0; i < a.vertices.size(); ++i)
        if (a.vertices[i].position.z != b.vertices[i].position.z)
            return false;
    return true;
}
void preserved(const TerrainMesh &a, const TerrainMesh &b)
{
    need(a.id == b.id && a.kind == b.kind && a.materials == b.materials && a.vertices.size() == b.vertices.size() &&
             a.triangles.size() == b.triangles.size(),
         "Hydraulic operation changed layer identity/topology/materials");
    for (std::size_t i = 0; i < a.vertices.size(); ++i)
        need(a.vertices[i].position.x == b.vertices[i].position.x &&
                 a.vertices[i].position.y == b.vertices[i].position.y && a.vertices[i].uv == b.vertices[i].uv,
             "Hydraulic operation changed XY or UVs");
    for (std::size_t i = 0; i < a.triangles.size(); ++i)
        need(a.triangles[i].indices == b.triangles[i].indices && a.triangles[i].material == b.triangles[i].material,
             "Hydraulic operation changed indexed triangle data");
}
}
void test_map_terrain_hydraulic()
{
    auto input = slope();
    HydraulicErosionOptions options;
    options.iterations = 32;
    HydraulicErosionStats stats;
    std::string error;
    TerrainMesh output;
    need(erode_terrain_hydraulic(input, options, output, stats, error), error);
    preserved(input, output);
    need(stats.changed_vertices && stats.eroded > 0 && stats.deposited > 0 && stats.max_water > 0 &&
             stats.iterations == 32,
         "Hydraulic simulation did not transport/erode/deposit waterborne sediment");
    need(std::abs(stats.height_sum_error) < 1e-7, "Hydraulic erosion failed solid volume conservation");
    const double minx = input.vertices.front().position.x, miny = input.vertices.front().position.y;
    double maxx = minx, maxy = miny;
    for (const auto &v : input.vertices)
    {
        maxx = std::max(maxx, v.position.x);
        maxy = std::max(maxy, v.position.y);
    }
    for (std::size_t i = 0; i < input.vertices.size(); ++i)
    {
        const auto &p = input.vertices[i].position;
        if (p.x == minx || p.x == maxx || p.y == miny || p.y == maxy)
            need(p.z == output.vertices[i].position.z, "Hydraulic erosion moved an open tile rim");
    }
    TerrainMesh repeated;
    HydraulicErosionStats repeated_stats;
    need(erode_terrain_hydraulic(input, options, repeated, repeated_stats, error) && same_heights(output, repeated),
         "Hydraulic erosion is not deterministic for identical seed/input");
    options.seed = 2;
    need(erode_terrain_hydraulic(input, options, repeated, repeated_stats, error) && !same_heights(output, repeated),
         "Hydraulic seed did not affect rainfall transport");
    options = {};
    options.iterations = 16;
    options.rainfall = 0;
    need(erode_terrain_hydraulic(input, options, repeated, repeated_stats, error) && !repeated_stats.changed_vertices &&
             same_heights(input, repeated),
         "Dry hydraulic action changed terrain");
    auto flat = make_flat_terrain_grid(8, 8, 16, "world/test-soil");
    options.rainfall = .25;
    need(erode_terrain_hydraulic(flat, options, repeated, repeated_stats, error) && !repeated_stats.changed_vertices,
         "Flat terrain without solid-height slope was eroded by rainfall alone");
    options = {};
    options.iterations = 16;
    options.footprint = true;
    options.center = {0, 0, 0};
    options.radius = 48;
    need(erode_terrain_hydraulic(input, options, repeated, repeated_stats, error), error);
    for (std::size_t i = 0; i < input.vertices.size(); ++i)
    {
        const auto &p = input.vertices[i].position;
        if (std::hypot(p.x, p.y) > options.radius)
            need(p.z == repeated.vertices[i].position.z, "Hydraulic action escaped the circular footprint");
    }
    // Remove a whole interior cell. Its four indexed hole rim vertices must stay
    // fixed; no face is synthesized to bridge it and no UV/material slot changes.
    auto hole = input;
    std::erase_if(hole.triangles, [&](const auto &tri) {
        double x = 1e30, y = 1e30;
        for (auto id : tri.indices)
        {
            x = std::min(x, hole.vertices[id].position.x);
            y = std::min(y, hole.vertices[id].position.y);
        }
        return x == 96 && y == 96;
    });
    options = {};
    options.iterations = 16;
    need(erode_terrain_hydraulic(hole, options, repeated, repeated_stats, error), error);
    preserved(hole, repeated);
    for (std::size_t i = 0; i < hole.vertices.size(); ++i)
    {
        const auto &p = hole.vertices[i].position;
        if ((p.x == 96 || p.x == 112) && (p.y == 96 || p.y == 112))
            need(p.z == repeated.vertices[i].position.z, "Hydraulic action changed a hole rim");
    }
    auto rejected = [&](const TerrainMesh &mesh, const HydraulicErosionOptions &o) {
        TerrainMesh sentinel = flat;
        sentinel.id = 919;
        HydraulicErosionStats unchanged;
        unchanged.changed_vertices = 123;
        need(!erode_terrain_hydraulic(mesh, o, sentinel, unchanged, error) && !error.empty() && sentinel.id == 919 &&
                 same_heights(sentinel, flat) && unchanged.changed_vertices == 123,
             "Refused hydraulic action mutated output/stats or lost explanation");
    };
    auto bad = input;
    bad.kind = TerrainMeshKind::Decal;
    rejected(bad, options);
    bad = input;
    bad.vertices[1].position.x += .125;
    rejected(bad, options);
    bad = input;
    bad.vertices.push_back(bad.vertices[0]);
    rejected(bad, options);
    bad = input;
    bad.triangles.erase(bad.triangles.begin());
    rejected(bad, options);
    bad = input;
    bad.triangles.push_back(bad.triangles.front());
    rejected(bad, options);
    bad = input;
    std::swap(bad.triangles[0].indices[1], bad.triangles[0].indices[2]);
    rejected(bad, options);
    options.work_budget = 1;
    rejected(input, options);
    options = {};
    options.memory_budget = 1;
    rejected(input, options);
    options = {};
    options.rainfall = std::numeric_limits<double>::quiet_NaN();
    rejected(input, options);
    options = {};
    std::atomic_bool canceled{true};
    options.cancel = &canceled;
    rejected(input, options);
    options = {};
    options.iterations = 16;
    auto alias = input;
    need(erode_terrain_hydraulic(alias, options, alias, repeated_stats, error), error);
    preserved(input, alias);
    need(!same_heights(input, alias), "Alias-safe hydraulic output was lost");
    Editor editor;
    auto id = editor.add_terrain(input, error);
    need(id != 0, error.c_str());
    editor.mark_saved();
    auto before = editor.document().terrains.front();
    editor.select(id);
    auto revision = editor.revision();
    need(erode_selected_terrain_hydraulic(editor, options, stats, error) && stats.changed_vertices &&
             editor.revision() != revision,
         "Selected hydraulic action did not publish a change");
    auto after = editor.document().terrains.front();
    need(editor.undo() && same_heights(editor.document().terrains.front(), before) && !editor.dirty(),
         "Hydraulic action was not one undo edit");
    need(editor.redo() && same_heights(editor.document().terrains.front(), after),
         "Hydraulic redo did not restore its result");
    editor.select(id); // Undo/redo intentionally clear the selection.
    options.rainfall = 0;
    revision = editor.revision();
    need(erode_selected_terrain_hydraulic(editor, options, stats, error) && !stats.changed_vertices &&
             editor.revision() == revision,
         "Hydraulic no-op created history");
    editor.clear_selection();
    need(!erode_selected_terrain_hydraulic(editor, options, stats, error) && !error.empty(),
         "Hydraulic action admitted an absent selection");
}
}
