#include "formats/map_decal_tool.hpp"
#include <cmath>
#include <iostream>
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
Vec3 vec(TerrainPoint p)
{
    return {p.x, p.y, p.z};
}
bool near(double a, double b)
{
    return std::abs(a - b) < 1e-8;
}
}
void test_map_decal_tool()
{
    {
        DecalOptions o;
        o.surface_offset = 0;
        o.material = "marks/test";
        need(decal_mapping_size(o, 8, 4, .5f, .5f) && o.width == 2 && o.height == 1, "Mapping dimensions");
        auto corner = [](double x, double y, double z) {
            TerrainVertex v;
            v.position = {x, y, z};
            v.lightmap_uv = {float(.5 + x / 16), float(.5 + y / 16)};
            return v;
        };
        DecalReceiver slope{corner(-4, -3, -1), corner(4, -3, 3), corner(0, 5, 1)};
        DecalQuery query = [&](Vec3 lo, Vec3 hi, const DecalEmit &emit) {
            need(lo.z <= -.75 && hi.z >= .75, "Depth query bounds");
            emit(slope);
            emit({slope[2], slope[1], slope[0]});
        };
        TerrainMesh mesh;
        std::string error;
        need(project_decal({}, {0, 0, 1}, o, query, mesh, error), "Slope projection");
        need(mesh.triangles.size() == 2 && mesh.vertices.size() == 4, "Facing and depth clip");
        for (const auto &v : mesh.vertices)
        {
            const auto p = v.position;
            need(near(p.z, 1 + p.x * .5) && p.z <= .750001 && p.x >= -1.000001, "Receiver conformity");
            need(near(v.uv[0], .5 + p.x * .5) && near(v.uv[1], .5 - p.y), "Projected UV");
            need(near(v.lightmap_uv[0], .5 + p.x / 16) && near(v.lightmap_uv[1], .5 + p.y / 16), "Receiver lightmap");
        }
        o.stretch_limit = .9;
        need(!project_decal({}, {0, 0, 1}, o, query, mesh, error) && mesh.vertices.size() == 4,
             "Transactional stretch rejection");
        o.stretch_limit = .707;
        o.s_axis = {0, 1, 0};
        auto axes = decal_axes({0, 0, 1}, o);
        need(near(axes[0].y, 1) && near(axes[1].x, 1), "Explicit projection axis");
    }
    DecalOptions options;
    options.material = "decals/test_mark";
    TerrainMesh mesh;
    std::string error;
    need(generate_decal_mesh({0, 0, 0}, {0, 0, 1}, options, mesh, error), "Decal quad generation failed");
    need(mesh.kind == TerrainMeshKind::Decal && mesh.id == 0 && mesh.vertices.size() == 4 && mesh.triangles.size() == 2,
         "Decal must stay explicitly marked, planar and independently allocatable");
    need(mesh.materials == std::vector<std::string>{options.material}, "Decal material assignment changed");
    need(near(mesh.vertices[0].position.x, -32) && near(mesh.vertices[0].position.y, -32) &&
             near(mesh.vertices[0].position.z, .25),
         "Decal default size or surface offset changed");
    need(mesh.vertices[0].uv == std::array<double, 2>{0, 1} && mesh.vertices[1].uv == std::array<double, 2>{1, 1} &&
             mesh.vertices[2].uv == std::array<double, 2>{1, 0} && mesh.vertices[3].uv == std::array<double, 2>{0, 0},
         "Decal corner UV mapping changed");
    need(mesh.triangles[0].indices == std::array<std::uint32_t, 3>{0, 1, 2} &&
             mesh.triangles[1].indices == std::array<std::uint32_t, 3>{0, 2, 3},
         "Decal topology changed");
    for (auto normal : {Vec3{1, 0, 0}, Vec3{-1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, -1, 0}, Vec3{0, 0, 1}, Vec3{0, 0, -1},
                        Vec3{.1, .2, .3}, Vec3{1e-8, 0, 1}})
    {
        options.width = 128;
        options.height = 32;
        options.rotation_degrees = 37;
        options.surface_offset = .5;
        const Vec3 hit{100, -50, 20};
        need(generate_decal_mesh(hit, normal, options, mesh, error),
             "Decal tangent frame failed on valid surface normal");
        normal = normalized(normal);
        for (const auto &vertex : mesh.vertices)
        {
            need(near(dot(vec(vertex.position) - hit, normal), .5), "Decal corner left its offset surface plane");
            need(length(vec(vertex.normal) - normal) < 1e-8, "Decal vertex normal changed");
        }
        auto p0 = vec(mesh.vertices[0].position), p1 = vec(mesh.vertices[1].position),
             p2 = vec(mesh.vertices[2].position), p3 = vec(mesh.vertices[3].position);
        need(near(length(p1 - p0), 128) && near(length(p3 - p0), 32), "Decal width or height changed after rotation");
        for (const auto &triangle : mesh.triangles)
        {
            auto a = vec(mesh.vertices[triangle.indices[0]].position),
                 b = vec(mesh.vertices[triangle.indices[1]].position),
                 c = vec(mesh.vertices[triangle.indices[2]].position);
            need(dot(normalized(cross(b - a, c - a)), normal) > .999999,
                 "Decal triangle winding faces away from the requested surface normal");
        }
        need(length((p0 + p2) * .5 - (hit + normal * .5)) < 1e-8, "Decal rotation moved its center");
    }
    options.width = 128;
    options.height = 32;
    options.rotation_degrees = 90;
    options.surface_offset = 0;
    need(generate_decal_mesh({0, 0, 0}, {0, 0, 1}, options, mesh, error), "Decal quarter-turn failed");
    need(near(mesh.vertices[0].position.x, 16) && near(mesh.vertices[0].position.y, -64),
         "Decal quarter-turn has incorrect orientation");
    options.rotation_degrees = 450;
    TerrainMesh equivalent;
    need(generate_decal_mesh({0, 0, 0}, {0, 0, 1}, options, equivalent, error) &&
             length(vec(equivalent.vertices[0].position) - vec(mesh.vertices[0].position)) < 1e-8,
         "Equivalent decal rotations differ");
    const auto kept = mesh;
    auto reject = [&](Vec3 hit, Vec3 normal, DecalOptions bad) {
        need(!generate_decal_mesh(hit, normal, bad, mesh, error) && !error.empty(),
             "Invalid decal placement was admitted");
        need(mesh.kind == kept.kind && mesh.materials == kept.materials &&
                 mesh.vertices.size() == kept.vertices.size() &&
                 length(vec(mesh.vertices[0].position) - vec(kept.vertices[0].position)) == 0,
             "Invalid decal generation changed the previous output");
    };
    const double nan = std::numeric_limits<double>::quiet_NaN(), inf = std::numeric_limits<double>::infinity();
    reject({nan, 0, 0}, {0, 0, 1}, options);
    reject({0, 0, 0}, {0, 0, 0}, options);
    reject({0, 0, 0}, {0, inf, 1}, options);
    reject({1e8, 0, 0}, {0, 0, 1}, options);
    auto bad = options;
    bad.width = 0;
    reject({0, 0, 0}, {0, 0, 1}, bad);
    bad = options;
    bad.height = -1;
    reject({0, 0, 0}, {0, 0, 1}, bad);
    bad = options;
    bad.width = 65537;
    {
        // No fixed size cap: a decal larger than 65536 units is valid while its corners stay in the editor range.
        TerrainMesh large;
        need(generate_decal_mesh({0, 0, 0}, {0, 0, 1}, bad, large, error) && large.vertices.size() == 4 &&
                 near(length(vec(large.vertices[1].position) - vec(large.vertices[0].position)), 65537),
             "Large in-range decal was rejected or resized");
    }
    bad.width = 3e7;
    reject({0, 0, 0}, {0, 0, 1}, bad);
    bad = options;
    bad.rotation_degrees = nan;
    reject({0, 0, 0}, {0, 0, 1}, bad);
    bad = options;
    bad.surface_offset = -.1;
    reject({0, 0, 0}, {0, 0, 1}, bad);
    bad = options;
    bad.surface_offset = 17;
    reject({0, 0, 0}, {0, 0, 1}, bad);
    for (auto material : {std::string{}, std::string("bad material"), std::string("bad\nmaterial"),
                          std::string("bad\"material"), std::string(4097, 'a')})
    {
        bad = options;
        bad.material = std::move(material);
        reject({0, 0, 0}, {0, 0, 1}, bad);
    }
    bad = options;
    bad.width = .001;
    bad.height = 1;
    bad.rotation_degrees = 0;
    reject({1e7, 0, 0}, {0, 0, 1}, bad);
    Editor editor;
    auto id = editor.add_terrain(kept, error);
    need(id && editor.document().terrains[0].kind == TerrainMeshKind::Decal, "Editor dropped the decal authoring kind");
    need(editor.undo() && editor.document().terrains.empty() && editor.redo() &&
             editor.document().terrains[0].kind == TerrainMeshKind::Decal,
         "Decal stamp did not remain one undoable native edit");
}
}
#ifdef RSR_MAP_DECAL_TEST_MAIN
int main()
{
    try
    {
        rsr::map::test_map_decal_tool();
        std::cout << "map_decal_tool_tests: passed\n";
        return 0;
    }
    catch (const std::exception &e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
#endif
