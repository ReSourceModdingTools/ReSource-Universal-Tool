// Original regression coverage for render-only, conforming terrain LOD.
#include "modules/ReBuild/map_terrain_preview_lod.hpp"
#include <algorithm>
#include <cmath>
#include <map>
#include <limits>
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
std::uint64_t key(std::uint32_t a, std::uint32_t b)
{
    if (a > b)
        std::swap(a, b);
    return std::uint64_t(a) << 32 | b;
}
std::map<std::uint64_t, int> boundary(const std::vector<TerrainTriangle> &triangles)
{
    std::map<std::uint64_t, std::pair<int, int>> edges;
    for (const auto &t : triangles)
        for (unsigned j = 0; j < 3; ++j)
        {
            const auto a = t.indices[j], b = t.indices[(j + 1) % 3];
            auto &row = edges[key(a, b)];
            ++row.first;
            row.second += a < b ? 1 : -1;
        }
    std::map<std::uint64_t, int> rim;
    for (const auto &[edge, row] : edges)
    {
        need(row.first <= 2, "LOD has an overlapping/nonmanifold edge");
        if (row.first == 1)
            rim[edge] = row.second;
        else
            need(row.second == 0, "LOD triangle winding is inconsistent");
    }
    return rim;
}
std::map<std::pair<std::uint32_t, std::uint32_t>, double> areas(const TerrainMesh &mesh,
                                                                const std::vector<TerrainTriangle> &triangles)
{
    std::map<std::pair<std::uint32_t, std::uint32_t>, double> result;
    for (const auto &t : triangles)
    {
        for (auto i : t.indices)
            need(i < mesh.vertices.size(), "LOD invented an out-of-range vertex");
        const auto a = mesh.vertices[t.indices[0]].position, b = mesh.vertices[t.indices[1]].position,
                   c = mesh.vertices[t.indices[2]].position;
        const auto area = ((b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x)) * .5;
        need(area > 0, "LOD generated an inverted triangle");
        result[{t.material, std::uint32_t(t.gameplay_contents)}] += area;
    }
    return result;
}
bool triangles_equal(const std::vector<TerrainTriangle> &a, const std::vector<TerrainTriangle> &b)
{
    if (a.size() != b.size())
        return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (a[i].indices != b[i].indices || a[i].material != b[i].material ||
            a[i].gameplay_contents != b[i].gameplay_contents)
            return false;
    return true;
}
double height(const TerrainMesh &mesh, const std::vector<TerrainTriangle> &triangles, double x, double y)
{
    for (const auto &t : triangles)
    {
        const auto a = mesh.vertices[t.indices[0]].position, b = mesh.vertices[t.indices[1]].position,
                   c = mesh.vertices[t.indices[2]].position;
        const auto d = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
        const auto u = ((x - a.x) * (c.y - a.y) - (y - a.y) * (c.x - a.x)) / d,
                   v = ((b.x - a.x) * (y - a.y) - (b.y - a.y) * (x - a.x)) / d;
        if (u >= -1e-8 && v >= -1e-8 && u + v <= 1 + 1e-8)
            return a.z + (b.z - a.z) * u + (c.z - a.z) * v;
    }
    throw std::runtime_error("LOD left an uncovered heightfield sample");
}
void refused(const TerrainMesh &mesh, TerrainPreviewLodOptions options)
{
    TerrainPreviewLod out;
    out.triangles.push_back({{987, 654, 321}, 9, GameplayContents::NoClimb});
    out.stats.simplified_blocks = 77;
    std::string error;
    need(!build_terrain_preview_lod(mesh, out, options, error) && !error.empty(), "Unsupported LOD input was accepted");
    need(out.triangles.size() == 1 && out.triangles[0].indices[0] == 987 && out.stats.simplified_blocks == 77,
         "Refused/cancelled LOD replaced caller output");
}
}
void test_map_terrain_preview_lod()
{
    TerrainPreviewLodOptions options;
    TerrainPreviewLod out;
    std::string error;
    auto source = make_flat_terrain_grid(64, 64, 16, "terrain/lod");
    source.id = 42;
    for (auto &t : source.triangles)
        t.gameplay_contents = GameplayContents::NoClimb;
    const auto old = source;
    if (!build_terrain_preview_lod(source, out, options, error))
        throw std::runtime_error(error);
    need(out.stats.source_triangles == 8192 && out.stats.preview_triangles == 2048 &&
             out.stats.simplified_blocks == 64 && out.stats.retained_blocks == 0 && out.stats.height_error_bound == 0,
         "Flat terrain LOD failed expected reduction");
    need(boundary(source.triangles) == boundary(out.triangles) &&
             areas(source, source.triangles) == areas(source, out.triangles),
         "LOD changed tile perimeter or material/gameplay coverage");
    need(source.id == old.id && source.materials == old.materials && triangles_equal(source.triangles, old.triangles) &&
             source.vertices.size() == old.vertices.size(),
         "LOD mutated authored source topology");
    for (std::size_t i = 0; i < source.vertices.size(); ++i)
        need(source.vertices[i].uv == old.vertices[i].uv &&
                 source.vertices[i].position.x == old.vertices[i].position.x &&
                 source.vertices[i].position.y == old.vertices[i].position.y &&
                 source.vertices[i].position.z == old.vertices[i].position.z &&
                 source.vertices[i].normal.z == old.vertices[i].normal.z,
             "LOD rewrote source attributes");
    TerrainPreviewLod repeated;
    if (!build_terrain_preview_lod(source, repeated, options, error))
        throw std::runtime_error(error);
    need(triangles_equal(out.triangles, repeated.triangles), "LOD is nondeterministic");
    for (unsigned stride : {4u, 16u})
    {
        auto preset = options;
        preset.stride = stride;
        TerrainPreviewLod plan;
        if (!build_terrain_preview_lod(source, plan, preset, error))
            throw std::runtime_error(error);
        need(plan.stats.preview_triangles == source.triangles.size() * 2 / stride &&
                 boundary(source.triangles) == boundary(plan.triangles),
             "LOD stride preset lost reduction or dense perimeter");
    }
    // Full- and half-cell holes, plus material/gameplay boundaries, remain exact.
    auto holes = source;
    holes.triangles.erase(holes.triangles.begin() + 1300, holes.triangles.begin() + 1302);
    holes.triangles.erase(holes.triangles.begin() + 2200);
    holes.materials.push_back("terrain/alternate");
    holes.triangles[17].material = 1;
    holes.triangles[67].gameplay_contents = GameplayContents::NoGrapple;
    TerrainPreviewLod holed;
    if (!build_terrain_preview_lod(holes, holed, options, error))
        throw std::runtime_error(error);
    need(holed.triangles.size() < holes.triangles.size() && holed.stats.retained_blocks >= 3,
         "Hole/boundary fixture did not retain local fine blocks");
    need(boundary(holes.triangles) == boundary(holed.triangles) &&
             areas(holes, holes.triangles) == areas(holes, holed.triangles),
         "LOD filled a hole, introduced a T-junction or crossed metadata boundaries");
    // Planes simplify; a narrow tall feature forces its block to remain exact.
    auto slopes = source;
    for (auto &v : slopes.vertices)
        v.position.z = v.position.x * .5 - v.position.y * .25;
    TerrainPreviewLod sloped;
    if (!build_terrain_preview_lod(slopes, sloped, options, error))
        throw std::runtime_error(error);
    need(sloped.stats.preview_triangles == 2048 && sloped.stats.height_error_bound == 0,
         "Planar sloping terrain did not simplify");
    slopes.vertices[3 * 65 + 3].position.z += 32;
    TerrainPreviewLod bump;
    if (!build_terrain_preview_lod(slopes, bump, options, error))
        throw std::runtime_error(error);
    need(bump.stats.retained_blocks == 1 && boundary(slopes.triangles) == boundary(bump.triangles),
         "LOD erased a height feature or broke its coarse/fine seam");
    auto curved = make_flat_terrain_grid(8, 8, 1);
    for (auto &v : curved.vertices)
        v.position.z = .01 * v.position.x * v.position.y;
    TerrainPreviewLod approximation;
    if (!build_terrain_preview_lod(curved, approximation, options, error))
        throw std::runtime_error(error);
    need(approximation.stats.simplified_blocks == 1 &&
             approximation.stats.height_error_bound <= options.max_height_error,
         "Bounded curved terrain was not admitted");
    for (unsigned y = 0; y < 32; ++y)
        for (unsigned x = 0; x < 32; ++x)
        {
            const double px = (x + .37) * .25, py = (y + .61) * .25;
            need(std::abs(height(curved, curved.triangles, px, py) - height(curved, approximation.triangles, px, py)) <=
                     options.max_height_error,
                 "LOD exceeded its whole-surface height-error bound");
        }
    auto exact = options;
    exact.max_height_error = 0;
    TerrainPreviewLod no_approx;
    if (!build_terrain_preview_lod(curved, no_approx, exact, error))
        throw std::runtime_error(error);
    need(no_approx.triangles.size() == curved.triangles.size(), "Zero-error mode approximated a curved heightfield");
    auto uv = source;
    uv.vertices[3 * 65 + 3].uv[0] += .25;
    TerrainPreviewLod uv_keep;
    if (!build_terrain_preview_lod(uv, uv_keep, options, error))
        throw std::runtime_error(error);
    need(uv_keep.stats.retained_blocks == 1, "LOD erased a nonaffine UV feature");
    // Constant nonwhite color remains reducible. Independent RGB and alpha-only
    // interior detail must retain the exact block and its original sample index.
    auto colored = source;
    for (auto &v : colored.vertices)
        v.color = {17, 63, 129, 211};
    TerrainPreviewLod constant_color;
    if (!build_terrain_preview_lod(colored, constant_color, options, error))
        throw std::runtime_error(error);
    need(constant_color.stats.preview_triangles == 2048, "LOD refused a constant nonwhite RGBA field");
    const std::uint32_t color_sample = 3 * 65 + 3;
    for (unsigned channel : {0u, 3u})
    {
        auto detailed = colored;
        detailed.vertices[color_sample].color[channel] =
            std::uint8_t(detailed.vertices[color_sample].color[channel] - 1);
        const auto original_color = detailed.vertices[color_sample].color;
        TerrainPreviewLod retained;
        if (!build_terrain_preview_lod(detailed, retained, options, error))
            throw std::runtime_error(error);
        need(retained.stats.retained_blocks == 1 && boundary(detailed.triangles) == boundary(retained.triangles) &&
                 detailed.vertices[color_sample].color == original_color,
             "LOD altered or erased RGB/alpha detail");
        bool referenced = false;
        for (const auto &triangle : retained.triangles)
            for (auto index : triangle.indices)
                referenced |= index == color_sample;
        need(referenced, "LOD discarded a nonuniform RGBA source sample");
    }
    // Imported authored normals can carry shading detail on perfectly flat
    // geometry. Nonaffine spikes and strong affine directional changes stay fine.
    auto normals = source;
    normals.vertices[3 * 65 + 3].normal = {.2, 0, std::sqrt(.96)};
    TerrainPreviewLod normal_keep;
    if (!build_terrain_preview_lod(normals, normal_keep, options, error))
        throw std::runtime_error(error);
    need(normal_keep.stats.retained_blocks == 1 && boundary(normals.triangles) == boundary(normal_keep.triangles),
         "LOD erased authored nonaffine normal detail on flat geometry");
    auto strong = make_flat_terrain_grid(8, 8, 1);
    for (auto &v : strong.vertices)
        v.normal = {v.position.x * .1, 0, 1};
    TerrainPreviewLod strong_keep;
    if (!build_terrain_preview_lod(strong, strong_keep, options, error))
        throw std::runtime_error(error);
    need(strong_keep.stats.retained_blocks == 1 && strong_keep.triangles.size() == strong.triangles.size(),
         "LOD simplified a strong authored normal direction change");
    auto gentle = make_flat_terrain_grid(8, 8, 1);
    for (auto &v : gentle.vertices)
        v.normal = {v.position.x * .01, 0, 1};
    TerrainPreviewLod normal_plane;
    if (!build_terrain_preview_lod(gentle, normal_plane, options, error))
        throw std::runtime_error(error);
    need(normal_plane.stats.simplified_blocks == 1, "LOD refused a gentle exactly affine native normal field");
    auto small = make_flat_terrain_grid(7, 5, 16);
    TerrainPreviewLod partial;
    if (!build_terrain_preview_lod(small, partial, options, error))
        throw std::runtime_error(error);
    need(partial.triangles.size() == small.triangles.size() && boundary(small.triangles) == boundary(partial.triangles),
         "Incomplete edge block was not kept exact");
    auto bad = source;
    bad.vertices[0].position.x += .1;
    refused(bad, options);
    bad = source;
    bad.vertices.push_back(bad.vertices[0]);
    bad.vertices.back().uv[0] += 1;
    bad.triangles[0].indices[0] = std::uint32_t(bad.vertices.size() - 1);
    refused(bad, options);
    bad = source;
    bad.triangles.push_back(bad.triangles[0]);
    refused(bad, options);
    bad = source;
    std::swap(bad.triangles[0].indices[0], bad.triangles[0].indices[1]);
    refused(bad, options);
    bad = source;
    bad.kind = TerrainMeshKind::Decal;
    for (auto &t : bad.triangles)
        t.gameplay_contents = GameplayContents::None;
    refused(bad, options);
    bad = source;
    bad.vertices[0].position.z = std::numeric_limits<double>::quiet_NaN();
    refused(bad, options);
    auto invalid = options;
    invalid.stride = 3;
    refused(source, invalid);
    invalid = options;
    invalid.max_height_error = -1;
    refused(source, invalid);
    invalid = options;
    invalid.max_height_error = std::numeric_limits<double>::infinity();
    refused(source, invalid);
    invalid = options;
    invalid.work_budget = 20;
    refused(source, invalid);
    invalid = options;
    invalid.memory_budget = 1024 * 1024;
    auto memory_source = make_flat_terrain_grid(128, 128, 16);
    refused(memory_source, invalid);
    std::atomic_bool cancelled{true};
    invalid = options;
    invalid.cancel = &cancelled;
    refused(source, invalid);
    auto packed = make_flat_terrain_grid(8, 8, .01);
    for (auto &v : packed.vertices)
        v.position.x += 8388608.;
    refused(packed, options);
}
}
