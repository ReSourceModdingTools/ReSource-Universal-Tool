#include "modules/ReBuild/map_water_document.hpp"
#include "modules/ReBuild/map_water_compile.hpp"
#include "formats/map_project_io.hpp"
#include "modules/ReBuild/map_water_edit_ui.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
namespace rsr::map
{
namespace
{
void need(bool good, const std::string &why)
{
    if (!good)
        throw std::runtime_error(why);
}
std::string project(const Document &d)
{
    std::string text, error;
    need(serialize_project(d, text, error), error);
    return text;
}
bool equal(Vec3 a, Vec3 b)
{
    return a.x == b.x && a.y == b.y && a.z == b.z;
}
}
void test_map_water_document()
{
    Editor editor;
    editor.add_box({-128, -128, -16}, {128, 128, 0}, "concrete/room");
    auto prop = editor.add_point_entity("prop_dynamic", {10, 20, 30});
    need(prop != 0, "Authored water prop fixture");
    Document document = editor.document();
    document.entities[1].set_property("model", "mdl/authored/marker.rmdl");
    document.entities[1].set_property("custom_key", "preserve exactly");
    auto solid = project(document);
    ObjectId first = 0, second = 0;
    std::string error;
    auto next = document.next_id;
    need(make_water_volume(document, {{-32, -32, 0}, {32, 32, 16}}, "author/water_surface", first, error), error);
    need(first == next && document.next_id == next + 2 && document.entities.back().brushes.size() == 1 &&
             document.entities.back().brushes[0].id == first + 1,
         "Water append ID allocation");
    need(make_water_volume(document, {{32, -32, 0}, {64, 32, 16}}, "author/other_water", second, error), error);
    WaterDocumentInput output;
    need(collect_water_volumes(document, output, error), error);
    need(output.volumes.size() == 2 && output.volumes[0].object == first && output.volumes[1].object == second &&
             output.volumes[0].material == "author/water_surface" &&
             equal(output.volumes[0].bounds.minimum, {-32, -32, 0}) &&
             equal(output.volumes[0].bounds.maximum, {32, 32, 16}),
         "Collected water bounds/material/identity differ");
    auto restored = output.solid_document;
    restored.next_id = next;
    need(project(restored) == solid, "Collector changed a remaining entity/property/brush");
    need(output.solid_document.next_id == document.next_id, "Collector lowered ID high-water");
    std::string classic;
    need(serialize(document, classic, error), error);
    Document parsed;
    need(parse(classic, parsed, error) && collect_water_volumes(parsed, output, error) && output.volumes.size() == 2 &&
             output.volumes[0].material == "author/water_surface",
         "Classic map water roundtrip failed");
    auto native = project(document);
    need(parse_project(native, parsed, error) && collect_water_volumes(parsed, output, error) &&
             output.volumes[0].object == first,
         "Native project water roundtrip lost identity");
    CompileOptions options;
    options.plan_lightmap_charts = false;
    auto compiled = compile_scene(document, options);
    need(compiled.success && compiled.world_triangles.size() == 12 && compiled.collision_primitives.size() == 1 &&
             compiled.water_volumes.size() == 2,
         "Water authoring brushes leaked into SOLID triangles/collision");
    for (std::size_t i = 0; i < 2; ++i)
    {
        auto &water = compiled.water_volumes[i];
        need(water.material < compiled.materials.size() &&
                 compiled.materials[water.material].name == document.entities[i + 2].property("water_material") &&
                 water.object == document.entities[i + 2].id,
             "Fluid input material slot/name/object lost during scene compile");
    }
    need(equal(compiled.water_volumes[0].bounds.minimum, {-32, -32, 0}) &&
             equal(compiled.water_volumes[0].bounds.maximum, {32, 32, 16}),
         "Fluid bounds lost during scene compile");
    auto invalid_compile = document;
    invalid_compile.entities[2].set_property("water_material", "");
    // Build path: an unclean water_material falls back to the brush surface material, reported on the volume.
    auto refused_compile = compile_scene(invalid_compile, options);
    need(refused_compile.success && refused_compile.water_volumes.size() == 2 &&
             std::any_of(refused_compile.diagnostics.begin(), refused_compile.diagnostics.end(),
                         [&](const auto &d) {
                             return d.severity == CompileDiagnostic::Severity::Warning &&
                                    d.object == invalid_compile.entities[2].id &&
                                    d.message.find("brush surface material") != std::string::npos;
                         }),
         "Unclean water_material was refused or replaced without a warning");
    auto terrain = make_flat_terrain_grid(1, 1, 16, "author/ground");
    terrain.id = document.next_id++;
    document.terrains.push_back(terrain);
    need(collect_water_volumes(document, output, error) && output.solid_document.terrains.size() == 1 &&
             output.solid_document.terrains[0].id == terrain.id,
         "Collector lost terrain");
    auto reject = [&](Document bad) {
        WaterDocumentInput sentinel;
        sentinel.solid_document = document;
        sentinel.volumes.push_back({987, {{1, 2, 3}, {4, 5, 6}}, "sentinel/material"});
        auto before = project(sentinel.solid_document);
        need(!collect_water_volumes(bad, sentinel, error) && !error.empty() &&
                 project(sentinel.solid_document) == before && sentinel.volumes.size() == 1 &&
                 sentinel.volumes[0].object == 987,
             "Invalid water collection partially published");
    };
    for (auto restriction : {GameplayContents::NoGrapple, GameplayContents::NoClimb,
                             GameplayContents::NoGrapple | GameplayContents::NoClimb})
    {
        auto flagged = document;
        const auto brush = flagged.entities[2].brushes[0].id;
        flagged.entities[2].brushes[0].faces[0].gameplay_contents = restriction;
        reject(flagged);
        need(error.find("Water brush " + std::to_string(brush)) != std::string::npos &&
                 error.find("gameplay contents") != std::string::npos,
             "Water restriction refusal lost the authored brush ID/actionable explanation");
        // Build path: the brush still compiles as water and the dropped restriction is reported on its volume.
        auto scene = compile_scene(flagged, options);
        need(scene.success && scene.water_volumes.size() == 2 &&
                 std::any_of(scene.diagnostics.begin(), scene.diagnostics.end(),
                             [&](const auto &d) {
                                 return d.severity == CompileDiagnostic::Severity::Warning &&
                                        d.object == flagged.entities[2].id &&
                                        d.message.find("gameplay contents") != std::string::npos;
                             }),
             "Water scene compilation silently dropped authored gameplay restrictions");
    }
    {
        // Build path: the restriction is reported and the brush still compiles as water.
        auto flagged = document;
        flagged.entities[2].brushes[0].faces[0].gameplay_contents = GameplayContents::NoGrapple;
        WaterDocumentInput strict, lenient;
        std::vector<std::pair<ObjectId, std::string>> warned;
        need(collect_water_volumes(document, strict, error) &&
                 collect_water_volumes(flagged, lenient, error, &warned) &&
                 lenient.volumes.size() == strict.volumes.size() && warned.size() == 1 &&
                 warned[0].first == flagged.entities[2].id,
             "Build-path water collection refused or silently changed a restricted brush");
    }
    {
        auto ordinary = document;
        ordinary.entities.front().brushes[0].faces[0].gameplay_contents = GameplayContents::NoClimb;
        WaterDocumentInput retained;
        need(collect_water_volumes(ordinary, retained, error) &&
                 retained.solid_document.entities.front().brushes[0].faces[0].gameplay_contents ==
                     GameplayContents::NoClimb,
             "Water collector refused or lost ordinary SOLID gameplay restrictions");
    }
    auto bad = document;
    bad.entities[2].set_property("water_material", "");
    reject(bad);
    bad = document;
    bad.entities[2].set_property("water_material", "../water");
    reject(bad);
    bad = document;
    bad.entities[2].set_property("water_material", "water\\bad");
    reject(bad);
    bad = document;
    bad.entities[2].brushes.clear();
    reject(bad);
    bad = document;
    bad.entities[2].brushes.push_back(make_box(bad.next_id++, {-1, -1, 0}, {1, 1, 1}, "author/water"));
    reject(bad);
    // A valid closed box rotated around Z must still be refused by water policy.
    bad = document;
    for (auto &face : bad.entities[2].brushes[0].faces)
        for (auto &p : face.points)
        {
            auto x = p.x;
            p.x = x * .8 - p.y * .6;
            p.y = x * .6 + p.y * .8;
        }
    reject(bad);
    bad = document;
    for (auto &face : bad.entities[2].brushes[0].faces)
        for (auto &p : face.points)
            p.x += p.z * .25;
    reject(bad);
    bad = document;
    bad.entities[2].brushes[0].faces.pop_back();
    reject(bad);
    bad = document;
    bad.entities[2].brushes[0].faces[0].has_flags = true;
    bad.entities[2].brushes[0].faces[0].flags = {1, 0, 0};
    reject(bad);
    bad = document;
    for (auto &face : bad.entities[2].brushes[0].faces)
        for (auto &p : face.points)
            p.x += .1;
    reject(bad);
    auto failed = document;
    auto before = project(failed);
    ObjectId untouched = 999;
    need(!make_water_volume(failed, {{-16, -16, 0}, {16, 16, 16}}, "author/water", untouched, error) &&
             project(failed) == before && untouched == 999,
         "Overlapping append mutated document/ID");
    need(!make_water_volume(failed, {{70, 0, 0}, {70, 32, 16}}, "author/water", untouched, error) &&
             project(failed) == before,
         "Collapsed append accepted");
    need(!make_water_volume(failed, {{70, 0, 0}, {90, 32, 16}}, "/absolute/water", untouched, error) &&
             project(failed) == before,
         "Absolute material path accepted");
    auto exhausted = document;
    exhausted.next_id = max_object_id;
    need(!make_water_volume(exhausted, {{70, 0, 0}, {90, 32, 16}}, "author/water", untouched, error) &&
             exhausted.next_id == max_object_id,
         "Water ID exhaustion guard failed");
    Editor bounded;
    auto many = bounded.document();
    for (unsigned i = 0; i < 32; ++i)
    {
        ObjectId id;
        double x = double(i) * 4;
        need(make_water_volume(many, {{x, 0, 0}, {x + 1, 1, 1}}, "author/water", id, error), error);
    }
    auto many_before = project(many);
    {
        ObjectId extra;
        need(make_water_volume(many, {{200, 0, 0}, {201, 1, 1}}, "author/water", extra, error) &&
                 project(many) != many_before,
             "Water volume count must not be capped: " + error);
    }
    Editor undo;
    auto update = undo.document();
    ObjectId placed;
    need(make_water_volume(update, {{0, 0, 0}, {16, 16, 16}}, "author/water", placed, error) &&
             undo.apply_document(update, error),
         error);
    need(undo.undo() && undo.document().entities.size() == 1 && undo.redo() && undo.document().entities.size() == 2,
         "Water placement cannot be a single undo edit");
    // Existing-volume edits preserve native geometry identity and authored face
    // data, and publish at most one validated undo step.
    Editor editing;
    auto authored = editing.document();
    ObjectId editable{}, neighbor{};
    need(make_water_volume(authored, {{0, 0, -32}, {128, 128, 0}}, "author/water", editable, error), error);
    need(make_water_volume(authored, {{256, 0, -32}, {384, 128, 0}}, "author/water", neighbor, error), error);
    auto &water_entity = authored.entities[1];
    water_entity.set_property("custom_editor_note", "preserve exactly");
    auto &original = water_entity.brushes[0];
    std::reverse(original.faces.begin(), original.faces.end());
    for (std::size_t i = 0; i < original.faces.size(); ++i)
    {
        original.faces[i].uv.shift_u = double(i) * 17;
        original.faces[i].uv.rotation = double(i) * 15;
        original.faces[i].uv.scale_u = .5 + double(i) * .125;
        original.faces[i].has_flags = true;
        original.faces[i].flags = {0, 0, 0};
        original.faces[i].material = "author/face_" + std::to_string(i);
    }
    need(editing.apply_document(authored, error), error);
    editing.select(editable);
    const auto original_source = project(editing.document());
    const auto original_revision = editing.revision(), high_water = editing.document().next_id,
               original_brush_id = original.id;
    WaterVolumeInspection inspected;
    need(inspect_water_volume(editing.document(), original_brush_id, inspected, error) &&
             inspected.entity == editable && inspected.brush == original_brush_id &&
             equal(inspected.bounds.minimum, {0, 0, -32}),
         "Water brush selection did not resolve its parent");
    auto assert_unchanged = [&]() {
        need(editing.revision() == original_revision && project(editing.document()) == original_source &&
                 editing.selection() == std::vector<ObjectId>{editable},
             "Refused water edit changed source/history/selection");
    };
    need(!edit_water_volume(editing, editable, inspected.bounds, inspected.material, original_revision, error) &&
             error.empty(),
         "No-op water edit created history");
    assert_unchanged();
    need(!edit_water_volume(editing, editable, {{0, 0, -32}, {128, 128, 0}}, "author/water", original_revision + 1,
                            error) &&
             error.find("changed since") != std::string::npos,
         "Stale water edit accepted");
    assert_unchanged();
    need(!edit_water_volume(editing, editable, {{200, 0, -32}, {320, 128, 0}}, "author/water", original_revision,
                            error) &&
             error.find("overlap") != std::string::npos,
         "Overlapping water resize accepted");
    assert_unchanged();
    {
        // Authored doubles are resolved to the box the format stores (float32, corners snapped inward onto the
        // native collision grid), never rejected for being inexact.
        Editor rounding;
        need(rounding.apply_document(authored, error), error);
        need(edit_water_volume(rounding, editable, {{.1, 0, -32}, {128, 128, 0}}, "author/water", rounding.revision(),
                               error),
             "Inexact float box was rejected instead of rounded: " + error);
        WaterVolumeInspection rounded;
        WaterCollisionLeaf stored;
        need(inspect_water_volume(rounding.document(), original_brush_id, rounded, error) &&
                 compile_water_collision_box(rounded.bounds, 0, stored, error) &&
                 stored.bounds.minimum.x == rounded.bounds.minimum.x &&
                 stored.bounds.maximum.x == rounded.bounds.maximum.x &&
                 double(float(rounded.bounds.minimum.x)) == rounded.bounds.minimum.x &&
                 rounded.bounds.minimum.x >= .1 && rounded.bounds.minimum.x - .1 < 1. / 256,
             "Inexact float box was not stored as its native collision box");
    }
    assert_unchanged();
    need(!edit_water_volume(editing, editable, inspected.bounds, "../bad", original_revision, error),
         "Unsafe edited material accepted");
    assert_unchanged();
    const CompileBounds resized{{-64, -32, -64}, {160, 160, 8}};
    need(edit_water_volume(editing, original_brush_id, resized, "author/water", original_revision, error), error);
    const auto &changed = editing.document().entities[1];
    need(changed.id == editable && changed.brushes[0].id == original_brush_id &&
             editing.document().next_id == high_water && changed.property("custom_editor_note") == "preserve exactly" &&
             editing.selection() == std::vector<ObjectId>{editable},
         "Water resize changed IDs/properties/selection");
    for (std::size_t i = 0; i < original.faces.size(); ++i)
    {
        const auto &before_face = original.faces[i];
        const auto &after = changed.brushes[0].faces[i];
        need(after.uv.shift_u == before_face.uv.shift_u && after.uv.rotation == before_face.uv.rotation &&
                 after.uv.scale_u == before_face.uv.scale_u && after.has_flags == before_face.has_flags &&
                 after.flags == before_face.flags && after.material == before_face.material &&
                 after.gameplay_contents == before_face.gameplay_contents,
             "Water resize changed authored face UV/material/metadata or face ordering");
    }
    const auto resized_source = project(editing.document());
    need(editing.undo() && project(editing.document()) == original_source,
         "Water resize did not undo in exactly one step");
    need(editing.redo() && project(editing.document()) == resized_source, "Water resize redo changed authored data");
    need(edit_water_volume(editing, editable, resized, "author/replaced_water", editing.revision(), error), error);
    for (const auto &face : editing.document().entities[1].brushes[0].faces)
        need(face.material == "author/replaced_water",
             "Explicit material update did not synchronize box face materials");
    need(editing.document().entities[1].property("water_material") == "author/replaced_water",
         "Water material authority was not updated");
    need(editing.undo() && project(editing.document()) == resized_source,
         "Water material update was not one undo step");
    WaterVolumeInspection untouched_inspection;
    untouched_inspection.entity = 999;
    need(!inspect_water_volume(editing.document(), max_object_id, untouched_inspection, error) &&
             untouched_inspection.entity == 999,
         "Failed water inspection changed output");
    auto excessive = editing.document();
    auto expensive = excessive.entities[1].brushes[0];
    expensive.faces.resize(128, expensive.faces[0]);
    for (unsigned i = 0; i < 9; ++i)
        excessive.entities.front().brushes.push_back(expensive);
    need(
        !inspect_water_volume(excessive, editable, untouched_inspection, error) && !error.empty() &&
            error.find("validation work") == std::string::npos && untouched_inspection.entity == 999,
        "Water inspection did not reject duplicate-ID/degenerate brushes through full structural validation without changing output");
    test_map_water_edit_ui();
}
}
