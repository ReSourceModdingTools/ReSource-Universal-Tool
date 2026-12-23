#include "modules/ReBuild/map_gameplay_surface.hpp"
#include "formats/map_project_io.hpp"
#include "modules/ReBuild/map_geometry_transform.hpp"
#include "modules/ReBuild/map_flat_collision.hpp"
#include "formats/map_terrain_paint.hpp"
#include "rapidjson/document.h"
#include "rapidjson/writer.h"
#include "rapidjson/stringbuffer.h"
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
std::string snapshot(const Document &d)
{
    std::string text, error;
    need(serialize_project(d, text, error), error);
    return text;
}
std::string encoded(rapidjson::Document &json)
{
    rapidjson::StringBuffer b;
    rapidjson::Writer<rapidjson::StringBuffer> w(b);
    need(json.Accept(w), "Gameplay JSON fixture encoding failed");
    return {b.GetString(), b.GetSize()};
}
}
void test_map_gameplay_surface()
{
    const auto both = GameplayContents::NoGrapple | GameplayContents::NoClimb;
    std::string error;
    Editor editor;
    auto brush = editor.add_box({0, 0, -16}, {32, 32, 0}, "world/gameplay");
    auto mesh = make_flat_terrain_grid(2, 2, 16, "world/gameplay");
    auto terrain = editor.add_terrain(mesh, error);
    need(brush && terrain, "Gameplay fixtures failed");
    auto source = editor.document();
    source.entities[0].brushes[0].faces[0].flags = {7, 8, 9};
    source.entities[0].brushes[0].faces[0].has_flags = true;
    need(editor.load_document(source, error), error);
    editor.select(brush);
    editor.select(terrain, true);
    auto selection = editor.selection();
    const auto before = snapshot(editor.document());
    auto revision = editor.revision();
    GameplayContentsStats stats;
    GameplayContentsEdit edit{both, both};
    need(assign_gameplay_contents(editor, edit, stats, error) && stats.changed_faces == 6 &&
             stats.changed_triangles == 8,
         "Gameplay selection assignment failed or incorrect counts");
    for (const auto &f : editor.document().entities[0].brushes[0].faces)
        need(f.gameplay_contents == both, "Brush restrictions missing");
    for (const auto &t : editor.document().terrains[0].triangles)
        need(t.gameplay_contents == both, "Terrain restrictions missing");
    need(editor.document().entities[0].brushes[0].faces[0].flags == std::array<int, 3>{7, 8, 9},
         "Gameplay restrictions overwrote legacy flags");
    const auto authored = snapshot(editor.document());
    Document round;
    need(parse_project(authored, round, error) && snapshot(round) == authored,
         "Gameplay project metadata did not roundtrip");
    auto untouched = editor.revision();
    GameplayContentsStats sentinel{91, 92};
    need(!assign_gameplay_contents(editor, edit, sentinel, error) && error.empty() && sentinel.changed_faces == 91 &&
             sentinel.changed_triangles == 92 && editor.revision() == untouched,
         "Unchanged gameplay edit changed state or output stats");
    need(editor.undo() && snapshot(editor.document()) == before && !editor.can_undo() && editor.redo() &&
             snapshot(editor.document()) == authored,
         "Gameplay edit did not undo/redo as one atomic operation");
    FaceRef face{brush, 0};
    edit = {GameplayContents::NoGrapple, GameplayContents::None};
    const auto face_revision = editor.revision();
    need(assign_face_gameplay_contents(editor, std::span<const FaceRef>(&face, 1), face_revision, edit, stats, error) &&
             stats.changed_faces == 1 && stats.changed_triangles == 0,
         "Exact face assignment failed");
    need(editor.document().entities[0].brushes[0].faces[0].gameplay_contents == GameplayContents::NoClimb &&
             editor.document().entities[0].brushes[0].faces[1].gameplay_contents == both &&
             editor.document().terrains[0].triangles[0].gameplay_contents == both,
         "Face edit cleared unrelated face, terrain or unmasked restriction");
    const auto precise = snapshot(editor.document());
    revision = editor.revision();
    need(
        !assign_face_gameplay_contents(editor, std::span<const FaceRef>(&face, 1), face_revision, edit, stats, error) &&
            !error.empty() && editor.revision() == revision && snapshot(editor.document()) == precise,
        "Stale face edit was not atomic");
    FaceRef missing{999999, 0};
    need(!assign_face_gameplay_contents(editor, std::span<const FaceRef>(&missing, 1), revision, edit, stats, error) &&
             snapshot(editor.document()) == precise,
         "Missing gameplay face was accepted");
    std::array<FaceRef, 2> duplicate{face, face};
    need(!assign_face_gameplay_contents(editor, duplicate, revision, edit, stats, error) &&
             snapshot(editor.document()) == precise,
         "Duplicate gameplay face targets were accepted");
    editor.select(brush);
    editor.select(editor.document().entities[0].id, true);
    need(!assign_gameplay_contents(editor, {both, both}, stats, error) && editor.revision() == revision,
         "Mixed entity gameplay assignment was accepted");
    editor.select(brush);
    need(!assign_gameplay_contents(editor, {GameplayContents::NoGrapple, GameplayContents::NoClimb}, stats, error) &&
             editor.revision() == revision,
         "Gameplay write mask accepted unrelated values");
    // Source metadata reaches the original compile intermediate and prevents
    // flattening across a differently classified triangle within one terrain.
    CompileOptions options;
    options.plan_lightmap_charts = false;
    auto compiled = compile_scene(round, options);
    need(compiled.success, "Gameplay compile fixture failed");
    for (const auto &triangle : compiled.world_triangles)
        need(triangle.gameplay_contents == both, "Compile triangle lost authored restrictions");
    FlatCollisionPlan plan;
    need(plan_flat_terrain_collision(compiled, plan, error) && plan.merged_regions == 1,
         "Uniform flagged flat terrain did not simplify");
    for (const auto *t : plan.triangles)
        need(t->gameplay_contents == both, "Flat collision simplification lost restrictions");
    round.terrains[0].triangles[0].gameplay_contents = GameplayContents::NoClimb;
    compiled = compile_scene(round, options);
    need(compiled.success && plan_flat_terrain_collision(compiled, plan, error) && plan.merged_regions == 0,
         "Flat collision merged a gameplay contents boundary");
    TerrainMesh refined;
    need(refine_terrain(round.terrains[0], refined, error), error);
    for (std::size_t i = 0; i < refined.triangles.size(); ++i)
        need(refined.triangles[i].gameplay_contents == round.terrains[0].triangles[i / 4].gameplay_contents,
             "Refinement lost parent restrictions");
    Editor transformed;
    need(transformed.load_document(round, error), error);
    transformed.select(brush);
    transformed.select(terrain, true);
    GeometryTransformOptions transform;
    transform.rotation_degrees.z = 90;
    GeometryTransformStats transform_stats;
    need(transform_selected_geometry(transformed, transform, transform_stats, error), error);
    for (std::size_t i = 0; i < round.terrains[0].triangles.size(); ++i)
        need(transformed.document().terrains[0].triangles[i].gameplay_contents ==
                 round.terrains[0].triangles[i].gameplay_contents,
             "Transform lost triangle restrictions");
    need(transformed.document().entities[0].brushes[0].faces[0].gameplay_contents == both,
         "Transform lost face restrictions");
    // Canonical paint extension keeps each original half-cell classification;
    // newly painted cells have default restrictions rather than inheriting flags.
    TerrainPaintOptions paint;
    paint.radius = 1;
    paint.cell_size = 16;
    paint.height = 0;
    paint.material = "world/paint-gameplay";
    TerrainPoint stroke{8, 8, 0};
    TerrainMesh painted;
    need(generate_terrain_paint(std::span<const TerrainPoint>(&stroke, 1), paint, painted, error), error);
    painted.triangles[0].gameplay_contents = GameplayContents::NoGrapple;
    painted.triangles[1].gameplay_contents = GameplayContents::NoClimb;
    stroke = {24, 8, 0};
    TerrainMesh extended;
    need(generate_terrain_paint(std::span<const TerrainPoint>(&stroke, 1), paint, extended, error, &painted), error);
    need(extended.triangles.size() == 4 && extended.triangles[0].gameplay_contents == GameplayContents::NoGrapple &&
             extended.triangles[1].gameplay_contents == GameplayContents::NoClimb &&
             extended.triangles[2].gameplay_contents == GameplayContents::None &&
             extended.triangles[3].gameplay_contents == GameplayContents::None,
         "Paint extension dropped or spread restrictions");
    // Old projects omit both optional metadata forms; unknown/duplicate metadata
    // refuses a load without replacing the caller's existing document.
    Document backward;
    need(parse_project(before, backward, error), error);
    for (const auto &f : backward.entities[0].brushes[0].faces)
        need(f.gameplay_contents == GameplayContents::None, "Old project gained restrictions");
    auto bad_load = [&](rapidjson::Document &json) {
        Document output = backward;
        need(!parse_project(encoded(json), output, error) && !error.empty() && snapshot(output) == before,
             "Invalid gameplay metadata load changed output");
    };
    rapidjson::Document json;
    json.Parse(authored.c_str());
    json["brush_face_gameplay"][0][2].SetUint(1);
    bad_load(json);
    json.Parse(authored.c_str());
    json["terrains"][0]["triangles"][0][4].SetUint(1);
    bad_load(json);
    json.Parse(authored.c_str());
    rapidjson::Value copied;
    copied.CopyFrom(json["brush_face_gameplay"][0], json.GetAllocator());
    json["brush_face_gameplay"].PushBack(copied, json.GetAllocator());
    bad_load(json);
    Document brush_only = round;
    brush_only.terrains.clear();
    std::string classic = "unchanged";
    need(!serialize(brush_only, classic, error) && classic == "unchanged" && error.find(".rmap") != error.npos,
         "Classic map export silently lost gameplay restrictions");
    auto decal = round.terrains[0];
    decal.kind = TerrainMeshKind::Decal;
    need(!validate_terrain(decal, error), "Decal accepted solid gameplay contents");
    // Special-volume children bypass ordinary solid collision transport. Refuse
    // nonzero results for exact faces and bulk batches, including a later bad
    // target after an ordinary brush was already staged. Explicit clearing works.
    for (const char *classname : {"trigger_multiple", "resource_water_volume"})
    {
        Editor special;
        auto d = special.document();
        auto solid_id = d.next_id++;
        d.entities[0].brushes.push_back(make_box(solid_id, {0, 0, 0}, {16, 16, 16}));
        Entity volume;
        volume.id = d.next_id++;
        volume.set_property("classname", classname);
        auto child_id = d.next_id++;
        volume.brushes.push_back(make_box(child_id, {32, 0, 0}, {48, 16, 16}));
        d.entities.push_back(volume);
        need(special.load_document(d, error), error);
        special.select(solid_id);
        special.select(child_id, true);
        const auto original = snapshot(special.document());
        auto original_revision = special.revision();
        auto original_selection = special.selection();
        GameplayContentsStats unchanged{91, 92};
        need(!assign_gameplay_contents(special, {both, both}, unchanged, error) && !error.empty() &&
                 snapshot(special.document()) == original && special.revision() == original_revision &&
                 special.selection() == original_selection && !special.can_undo() && unchanged.changed_faces == 91 &&
                 unchanged.changed_triangles == 92,
             "Special volume bulk rejection changed source, selection, history or stats");
        std::array<FaceRef, 2> targets{FaceRef{solid_id, 0}, FaceRef{child_id, 0}};
        need(!assign_face_gameplay_contents(special, targets, original_revision, {both, both}, unchanged, error) &&
                 !error.empty() && snapshot(special.document()) == original &&
                 special.revision() == original_revision && !special.can_undo(),
             "Special volume exact-face rejection partially published an ordinary face");
        d.entities.back().brushes[0].faces[0].gameplay_contents = both;
        need(special.load_document(d, error), error);
        special.select(child_id);
        original_revision = special.revision();
        FaceRef child{child_id, 0};
        need(!assign_face_gameplay_contents(special, std::span<const FaceRef>(&child, 1), original_revision,
                                            {GameplayContents::NoGrapple, GameplayContents::None}, unchanged, error) &&
                 !error.empty() && special.revision() == original_revision,
             "Special volume edit accepted a remaining nonzero restriction");
        need(assign_face_gameplay_contents(special, std::span<const FaceRef>(&child, 1), original_revision,
                                           {both, GameplayContents::None}, stats, error) &&
                 special.document().entities.back().brushes[0].faces[0].gameplay_contents == GameplayContents::None &&
                 stats.changed_faces == 1,
             "Exact-face clearing of unsupported legacy volume restrictions failed");
        need(special.undo(), "Special volume clear did not retain undo");
        special.select(child_id);
        need(assign_gameplay_contents(special, {both, GameplayContents::None}, stats, error) &&
                 special.document().entities.back().brushes[0].faces[0].gameplay_contents == GameplayContents::None,
             "Bulk clearing of unsupported legacy volume restrictions failed");
    }
}
}
