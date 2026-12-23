// Original regression checks for bounded, undoable geometry transforms.
#include "modules/ReBuild/map_geometry_transform.hpp"
#include "formats/map_project_io.hpp"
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
bool near(Vec3 a, Vec3 b, double epsilon = 1e-11)
{
    return length(a - b) <= epsilon;
}
Vec3 vec(TerrainPoint p)
{
    return {p.x, p.y, p.z};
}
std::string snapshot(const Editor &e)
{
    std::string out, error;
    need(serialize_project(e.document(), out, error), error);
    return out;
}
void clear_history(Editor &e, const std::vector<ObjectId> &ids)
{
    std::string error;
    need(e.load_document(e.document(), error), error);
    for (auto id : ids)
        e.select(id, true);
}
void refusal(Editor &e, const GeometryTransformOptions &o, const char *fragment = nullptr)
{
    const auto source = snapshot(e);
    const auto revision = e.revision();
    const auto history = e.history_bytes();
    GeometryTransformStats stats{91, 92, 93, 94};
    std::string error;
    need(!transform_selected_geometry(e, o, stats, error) && !error.empty(),
         "Unsafe transform accepted or omitted explanation");
    need(!fragment || error.find(fragment) != error.npos, error);
    need(snapshot(e) == source && e.revision() == revision && e.history_bytes() == history && !e.can_undo(),
         "Refused transform changed source/history");
    need(stats.changed_brushes == 91 && stats.changed_meshes == 92 && stats.changed_points == 93 &&
             stats.work_units == 94,
         "Refused transform changed output statistics");
}
std::array<double, 5> uv(const UVProjection &p)
{
    return {p.shift_u, p.shift_v, p.rotation, p.scale_u, p.scale_v};
}
void attributes(const TerrainMesh &a, const TerrainMesh &b)
{
    need(a.id == b.id && a.kind == b.kind && a.materials == b.materials && a.vertices.size() == b.vertices.size() &&
             a.triangles.size() == b.triangles.size(),
         "Transform changed mesh identity or topology");
    for (std::size_t i = 0; i < a.vertices.size(); ++i)
        need(a.vertices[i].uv == b.vertices[i].uv, "Transform changed explicit mesh UVs");
    for (std::size_t i = 0; i < a.triangles.size(); ++i)
        need(a.triangles[i].indices == b.triangles[i].indices && a.triangles[i].material == b.triangles[i].material,
             "Transform changed triangle index/material");
}
}
void test_map_geometry_transform()
{
    Editor editor;
    std::string error;
    GeometryTransformStats stats;
    const auto brush = editor.add_box({11, 22, 33}, {13, 24, 35}, "world/transform");
    auto source_document = editor.document();
    auto &face = source_document.entities[0].brushes[0].faces[0];
    face.uv = {7, 11, 23, .5, .75};
    face.has_flags = true;
    face.flags = {2048, 17, 4};
    need(editor.load_document(source_document, error), error);
    auto mesh = make_flat_terrain_grid(1, 1, 2, "terrain/transform");
    mesh.materials.push_back("terrain/second");
    mesh.triangles[1].material = 1;
    for (auto &v : mesh.vertices)
    {
        v.position.x += 11;
        v.position.y += 22;
        v.position.z = 33;
        v.normal = {1, 1, 1};
        v.uv[0] += 9;
    }
    const auto surface = editor.add_terrain(mesh, error);
    need(surface != 0, error.c_str());
    mesh.kind = TerrainMeshKind::Decal;
    for (auto &v : mesh.vertices)
        v.position.z += 1;
    const auto decal = editor.add_terrain(mesh, error);
    need(decal != 0, error.c_str());
    clear_history(editor, {brush, surface, decal});
    const auto source = editor.document();
    const auto before = snapshot(editor);
    GeometryTransformOptions options;
    options.pivot = {10, 20, 30};
    options.rotation_degrees = {0, 0, 90};
    options.scale = {2, 3, 4};
    need(transform_selected_geometry(editor, options, stats, error), error);
    need(stats.changed_brushes == 1 && stats.changed_meshes == 2 && stats.changed_points == 26 && stats.work_units > 0,
         "Transform reported incorrect geometry statistics");
    const auto &result = editor.document();
    const auto &old_brush = source.entities[0].brushes[0];
    const auto &new_brush = result.entities[0].brushes[0];
    need(new_brush.id == old_brush.id && new_brush.faces.size() == old_brush.faces.size(),
         "Transform changed brush identity");
    auto expected = [](Vec3 p) {
        return Vec3{10 - 3 * (p.y - 20), 20 + 2 * (p.x - 10), 30 + 4 * (p.z - 30)};
    };
    for (std::size_t i = 0; i < old_brush.faces.size(); ++i)
    {
        const auto &a = old_brush.faces[i];
        const auto &b = new_brush.faces[i];
        need(a.material == b.material && uv(a.uv) == uv(b.uv) && a.flags == b.flags && a.has_flags == b.has_flags,
             "Transform changed brush materials/projection/classification");
        for (unsigned j = 0; j < 3; ++j)
            need(near(b.points[j], expected(a.points[j])), "Scale/pivot/Z rotation order incorrect");
    }
    const auto normal = normalized(Vec3{-1. / 3, 1. / 2, 1. / 4});
    for (std::size_t t = 0; t < source.terrains.size(); ++t)
    {
        attributes(source.terrains[t], result.terrains[t]);
        for (std::size_t i = 0; i < source.terrains[t].vertices.size(); ++i)
        {
            need(near(vec(result.terrains[t].vertices[i].position),
                      expected(vec(source.terrains[t].vertices[i].position))),
                 "Mesh point transform incorrect");
            need(near(vec(result.terrains[t].vertices[i].normal), normal),
                 "Nonuniform scale did not use inverse-transpose normalized normals");
        }
    }
    const auto after = snapshot(editor);
    need(editor.undo() && snapshot(editor) == before && !editor.can_undo(), "Transform batch did not undo atomically");
    need(editor.redo() && snapshot(editor) == after, "Transform redo lost geometry/UVs");
    // Euler order and exact cardinal rotations are observable on a nonsymmetric
    // point. Scaling first then world X/Y/Z must produce(3,2,-1).
    Editor order;
    auto order_mesh = make_flat_terrain_grid(1, 1, 2);
    for (auto &v : order_mesh.vertices)
    {
        v.position.x += 1;
        v.position.y += 2;
        v.position.z = 3;
    }
    const auto order_id = order.add_terrain(order_mesh, error);
    clear_history(order, {order_id});
    GeometryTransformOptions rotate;
    rotate.rotation_degrees = {90, 90, 90};
    need(transform_selected_geometry(order, rotate, stats, error), error);
    need(near(vec(order.document().terrains[0].vertices[0].position), {3, 2, -1}) &&
             near(vec(order.document().terrains[0].vertices[0].normal), {1, 0, 0}),
         "World XYZ rotation composition incorrect");
    // Uniform scaling leaves the explicit pivot fixed and normal directions intact.
    Editor uniform;
    const auto uniform_id = uniform.add_terrain(order_mesh, error);
    clear_history(uniform, {uniform_id});
    GeometryTransformOptions scale;
    scale.pivot = {1, 2, 3};
    scale.scale = {2, 2, 2};
    need(transform_selected_geometry(uniform, scale, stats, error), error);
    need(near(vec(uniform.document().terrains[0].vertices[0].position), {1, 2, 3}) &&
             near(vec(uniform.document().terrains[0].vertices[1].position), {5, 2, 3}) &&
             near(vec(uniform.document().terrains[0].vertices[1].normal), {0, 0, 1}),
         "Uniform scaling moved pivot or normal");
    // Identity/full-turn inputs do not normalize normals or create history.
    Editor identity;
    auto identity_mesh = order_mesh;
    identity_mesh.vertices[0].normal = {0, 0, 2};
    const auto identity_id = identity.add_terrain(identity_mesh, error);
    clear_history(identity, {identity_id});
    const auto identity_before = snapshot(identity);
    GeometryTransformOptions noop;
    noop.rotation_degrees = {360, -720, 1080};
    stats = {91, 92, 93, 94};
    need(!transform_selected_geometry(identity, noop, stats, error) && error.empty() &&
             snapshot(identity) == identity_before && !identity.can_undo() && stats.changed_points == 93,
         "Identity transform changed source or statistics");
    auto bad = options;
    bad.scale.x = -1;
    refusal(identity, bad);
    bad = options;
    bad.scale.x = 0;
    refusal(identity, bad);
    bad = options;
    bad.rotation_degrees.y = std::numeric_limits<double>::quiet_NaN();
    refusal(identity, bad);
    bad = options;
    bad.scale.z = 1e5;
    refusal(identity, bad);
    bad = options;
    bad.pivot.x = 1e8;
    refusal(identity, bad);
    bad = options;
    bad.work_budget = 1;
    refusal(identity, bad, "work budget");
    bad = options;
    bad.memory_budget = 1024u * 1024u;
    refusal(identity, bad, "memory budget");
    std::atomic_bool cancel{true};
    bad = options;
    bad.cancel = &cancel;
    refusal(identity, bad, "cancelled");
    // Scaling a mixed selection scales the brush and moves each whole entity's origin about the pivot; the
    // entity is counted as resized (model scale) or position-only. Rotating one turns its origin and angles.
    Editor mixed;
    const auto mixed_box = mixed.add_box({-16, -16, -16}, {16, 16, 16});
    const auto entity = mixed.add_point_entity("info_player_start", {0, 0, 64});
    clear_history(mixed, {mixed_box, entity});
    {
        Editor scaled_mix;
        const auto scaled_box = scaled_mix.add_box({-16, -16, -16}, {16, 16, 16});
        const auto scaled_entity = scaled_mix.add_point_entity("info_player_start", {0, 0, 64});
        clear_history(scaled_mix, {scaled_box, scaled_entity});
        GeometryTransformStats mixed_stats;
        std::string mixed_error;
        need(transform_selected_geometry(scaled_mix, scale, mixed_stats, mixed_error) && mixed_error.empty() &&
                 scaled_mix.can_undo(),
             "Scaling a mixed brush/entity selection was refused: " + mixed_error);
        const auto o = scaled_mix.document().entities.back().origin();
        need(std::abs(o.x + 1) < 1e-9 && std::abs(o.y + 2) < 1e-9 && std::abs(o.z - 125) < 1e-9,
             "Scaled entity origin did not move about the pivot");
        need(mixed_stats.changed_brushes == 1 &&
                 mixed_stats.resized_entities + mixed_stats.position_only_entities == 1 &&
                 transform_summary(mixed_stats).find("brushes") != std::string::npos,
             "Mixed scale statistics or summary omitted the brush or entity");
    }
    {
        Editor turn;
        const auto point = turn.add_point_entity("info_player_start", {64, 0, 0});
        clear_history(turn, {point});
        GeometryTransformOptions yaw;
        yaw.rotation_degrees = {0, 0, 90};
        GeometryTransformStats turned;
        std::string turn_error;
        need(transform_selected_geometry(turn, yaw, turned, turn_error), turn_error);
        const auto &moved = turn.document().entities.back();
        const auto o = moved.origin();
        need(std::abs(o.x) < 1e-9 && std::abs(o.y - 64) < 1e-9 && std::abs(o.z) < 1e-9, "Entity origin not rotated");
        need(moved.property("angles") == "0 90 0", "Entity angles not rotated: " + moved.property("angles"));
    }
    mixed.clear_selection();
    refusal(mixed, scale, "Select");
    {
        // One orientation rule for every entity transform path (turn_entity_angles): legacy "angle" becomes
        // "angles"; a brush entity turns only an orientation it already states.
        const std::array<Vec3, 3> yaw90{Vec3{0, 1, 0}, Vec3{-1, 0, 0}, Vec3{0, 0, 1}};
        Entity legacy;
        legacy.set_property("classname", "info_target");
        legacy.set_property("angle", "90");
        need(turn_entity_angles(legacy, yaw90) && legacy.property("angles") == "0 180 0" &&
                 legacy.property("angle").empty(),
             "Legacy angle not converted and turned: " + legacy.property("angles"));
        Entity solid;
        solid.set_property("classname", "func_brush");
        solid.brushes.emplace_back();
        need(!turn_entity_angles(solid, yaw90) && solid.property("angles").empty(),
             "Brush entity without a stated orientation gained angles");
        Entity door = solid;
        door.set_property("angles", "0 0 0");
        need(turn_entity_angles(door, yaw90) && door.property("angles") == "0 90 0",
             "Brush entity orientation did not turn with its brushes: " + door.property("angles"));
    }
    // A valid first brush must not commit when a later mesh collapses only after
    // native float conversion. Source X spacing4 shrinks to0.5 at2^23.
    Editor rollback;
    const auto rollback_brush = rollback.add_box({-16, -16, -16}, {16, 16, 16});
    auto precision = make_flat_terrain_grid(1, 1, 4);
    for (auto &v : precision.vertices)
        v.position.x += 8388608.;
    const auto precision_id = rollback.add_terrain(precision, error);
    clear_history(rollback, {rollback_brush, precision_id});
    GeometryTransformOptions collapse;
    collapse.pivot = {8388608, 0, 0};
    collapse.scale = {.125, 1, 1};
    refusal(rollback, collapse, "float precision");
    // Invalid destination range is atomic; render/UV/material source stays intact.
    bad = options;
    bad.scale = {10000, 10000, 10000};
    bad.pivot = {-1e7, -1e7, -1e7};
    refusal(identity, bad, "coordinate range");
}
}
