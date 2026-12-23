#include "modules/ReBuild/map_skybox.hpp"
#include "formats/map_project_io.hpp"
#include "formats/map_compile.hpp"
#include "formats/map_bsp_job.hpp"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <cmath>
#include <limits>
#include <stdexcept>
namespace rsr::map
{
namespace
{
void sky_check(bool p, const char *why)
{
    if (!p)
        throw std::runtime_error(why);
}
}
void test_map_skybox()
{
    std::string error;
    SkyCameraDraft draft;
    draft.origin = {-22200, 712, -26962};
    draft.spawnclass = "reFog";
    draft.script_name = "skybox_cam_level";
    Entity camera;
    sky_check(encode_sky_camera_entity(draft, 2, camera, error), error.c_str());
    sky_check(camera.property("skyscale") == "1000" && camera.property("scale").empty(),
              "New sky camera emitted competing aliases");
    Document doc;
    doc.entities.push_back(camera);
    SkyCameraInspection inspected;
    sky_check(inspect_sky_camera(doc, inspected, error) && inspected.entity_id == 2 &&
                  inspected.draft.sky_scale == 1000 && !inspected.conflicting_scale_aliases,
              "Canonical sky camera failed typed roundtrip");
    Entity roundtrip;
    sky_check(encode_sky_camera_entity(inspected.draft, 2, roundtrip, error) &&
                  roundtrip.properties == camera.properties,
              "Sky camera fields failed exact roundtrip");
    // Stock S3 stores scale=1 before skyscale=1000. Their descriptors use one
    // integer member; preserve native ordered assignment while warning the user.
    doc.entities[0].properties.insert(doc.entities[0].properties.begin(), {"scale", "1"});
    sky_check(inspect_sky_camera(doc, inspected, error) && inspected.conflicting_scale_aliases &&
                  inspected.draft.sky_scale == 1000,
              "Stock scale aliases were not interpreted in order");
    std::swap(doc.entities[0].properties.front(), doc.entities[0].properties[5]);
    sky_check(inspect_sky_camera(doc, inspected, error) && inspected.draft.sky_scale == 1,
              "Last native scale alias did not win");
    Vec3 view{99, 98, 97};
    sky_check(sky_camera_view_origin(draft, {1000, -2000, 3000}, view, error) && view.x == -22199 && view.y == 710 &&
                  view.z == -26959,
              "World-to-camera authoring navigation used multiplication or entity scaling");
    auto bad = draft;
    bad.sky_scale = 0;
    const Vec3 before = view;
    sky_check(!sky_camera_view_origin(bad, {0, 0, 0}, view, error) && view.x == before.x && view.y == before.y &&
                  view.z == before.z,
              "Invalid sky transform changed output");
    bad = draft;
    bad.origin.z = std::numeric_limits<double>::quiet_NaN();
    sky_check(!validate_sky_camera_draft(bad, error), "Nonfinite sky camera accepted");
    bad = draft;
    bad.fog_color.x = .5;
    sky_check(!validate_sky_camera_draft(bad, error), "Fractional native color accepted");
    bad = draft;
    bad.fog_half_distance_top = 0;
    sky_check(!validate_sky_camera_draft(bad, error), "Zero fog half distance accepted");
    SkyCameraInspection untouched;
    untouched.entity_id = 123;
    doc.entities.push_back(camera);
    sky_check(!inspect_sky_camera(doc, untouched, error) && untouched.entity_id == 123,
              "Ambiguous sky cameras were selected or changed output");
    doc.entities.pop_back();
    doc.entities[0].properties.emplace_back("unknown_camera_key", "1");
    sky_check(!inspect_sky_camera(doc, untouched, error) && untouched.entity_id == 123,
              "Lossy unknown camera field was discarded");
    sky_check(!projected_skybox_compile_readiness(draft, error) && error.find("cell") != std::string::npos,
              "Camera-only authoring falsely claimed projected BSP readiness");
    const auto original = camera.properties;
    sky_check(!encode_sky_camera_entity(draft, 0, camera, error) && camera.properties == original,
              "Invalid camera identity changed encoded entity");
    Editor editor;
    const auto first_revision = editor.revision();
    ObjectId created = 999;
    const auto first_selection = editor.selection();
    sky_check(!place_sky_camera(editor, draft, first_revision + 1, created, error) && created == 999 &&
                  !editor.can_undo() && editor.selection() == first_selection,
              "Stale placement mutated editor or output ID");
    sky_check(place_sky_camera(editor, draft, first_revision, created, error) && created != 999 && editor.can_undo() &&
                  editor.selection() == first_selection,
              "Sky-camera placement did not publish exactly one selected-independent edit");
    const auto placed_revision = editor.revision();
    ObjectId refused_id = 777;
    sky_check(!place_sky_camera(editor, draft, placed_revision, refused_id, error) && refused_id == 777 &&
                  editor.revision() == placed_revision,
              "Second sky-camera placement was admitted or changed output");
    sky_check(!edit_sky_camera(editor, created, draft, placed_revision, error) && error.empty() &&
                  editor.revision() == placed_revision,
              "Unchanged canonical camera edit created history");
    auto edited = draft;
    edited.sky_scale = 16;
    sky_check(!edit_sky_camera(editor, created, edited, first_revision, error) && editor.revision() == placed_revision,
              "Stale camera update changed document");
    sky_check(!edit_sky_camera(editor, created + 10, edited, placed_revision, error) &&
                  editor.revision() == placed_revision,
              "Wrong camera identity changed document");
    sky_check(edit_sky_camera(editor, created, edited, placed_revision, error) &&
                  inspect_sky_camera(editor.document(), inspected, error) && inspected.draft.sky_scale == 16,
              "Camera update did not publish typed settings");
    sky_check(editor.undo() && inspect_sky_camera(editor.document(), inspected, error) &&
                  inspected.draft.sky_scale == 1000,
              "One undo did not restore camera settings");
    sky_check(editor.undo() && !editor.can_undo() && !inspect_sky_camera(editor.document(), inspected, error),
              "Camera placement was not exactly one undo entry");
    sky_check(editor.redo() && editor.redo() && inspect_sky_camera(editor.document(), inspected, error) &&
                  inspected.draft.sky_scale == 16,
              "Camera redo did not restore the authored entity");
    auto with_unknown = editor.document();
    with_unknown.entities.back().set_property("unsupported_sky_key", "must-survive");
    sky_check(editor.apply_document(std::move(with_unknown), error), error.c_str());
    const auto unknown_revision = editor.revision();
    sky_check(!edit_sky_camera(editor, created, draft, unknown_revision, error) &&
                  editor.revision() == unknown_revision &&
                  editor.document().entities.back().property("unsupported_sky_key") == "must-survive",
              "Typed edit silently removed unsupported camera fields");
    Editor preview_editor;
    ObjectId sky_id{};
    sky_check(place_sky_camera(preview_editor, draft, preview_editor.revision(), sky_id, error), error.c_str());
    const auto sky_brush = preview_editor.add_box({-22210, 702, -26962}, {-22190, 722, -26942});
    const auto marker = preview_editor.add_point_entity("info_player_start", {0, 0, 64});
    SkyPreviewSelection preview;
    std::vector<ObjectId> wanted{sky_brush};
    const auto revision = preview_editor.revision();
    sky_check(capture_sky_preview_selection(preview_editor, wanted, preview, error) && preview.objects == wanted &&
                  preview.revision == revision && preview.camera.sky_scale == 1000,
              "Sky preview did not capture explicit geometry and actual map camera");
    wanted = {marker};
    sky_check(!capture_sky_preview_selection(preview_editor, wanted, preview, error) &&
                  preview.objects == std::vector<ObjectId>{sky_brush} && preview.revision == revision,
              "Unsupported sky object mutated existing preview");
    wanted = {sky_id};
    sky_check(!capture_sky_preview_selection(preview_editor, wanted, preview, error),
              "Camera point marker admitted as sky geometry");
    wanted = {max_object_id};
    sky_check(!capture_sky_preview_selection(preview_editor, wanted, preview, error),
              "Missing preview identity accepted");
    wanted = {sky_brush, sky_brush};
    sky_check(capture_sky_preview_selection(preview_editor, wanted, preview, error) && preview.objects.size() == 1,
              "Duplicate sky selection expanded work");
    auto translated_world = Vec3{1000, 0, 0};
    Vec3 a, b;
    sky_check(sky_camera_view_origin(draft, {}, a, error) &&
                  sky_camera_view_origin(draft, translated_world, b, error) && std::abs((b.x - a.x) - 1) < 1e-10,
              "Sky preview parallax did not divide world displacement by scale");
    preview_editor.set_entity_property(marker, "targetname", "changed");
    sky_check(preview.revision != preview_editor.revision(),
              "Document mutation did not invalidate sky preview revision");
    // Persistent membership is authoring intent, not an accidental native flag.
    const auto saved_revision = preview_editor.revision();
    wanted = {sky_brush};
    sky_check(!assign_projected_sky_selection(preview_editor, wanted, saved_revision + 1, error) &&
                  preview_editor.revision() == saved_revision,
              "Stale sky assignment changed source");
    sky_check(assign_projected_sky_selection(preview_editor, wanted, saved_revision, error),
              "Persistent sky assignment failed");
    const auto assigned = preview_editor.revision();
    sky_check(preview_editor.document().projected_sky.camera == sky_id &&
                  preview_editor.document().projected_sky.objects == wanted,
              "Saved sky membership lost exact identities");
    sky_check(!assign_projected_sky_selection(preview_editor, wanted, assigned, error) && error.empty() &&
                  preview_editor.revision() == assigned,
              "Unchanged sky membership created history");
    std::string project, classic = "last-good";
    sky_check(serialize_project(preview_editor.document(), project, error), "Sky membership could not serialize");
    Document restored;
    sky_check(parse_project(project, restored, error) && restored.projected_sky.camera == sky_id &&
                  restored.projected_sky.objects == wanted,
              "Sky membership did not roundtrip native project");
    // Classic .map keeps membership as the per-entity _resource_sky_member key and restores it on load.
    Document classic_restored;
    sky_check(serialize(preview_editor.document(), classic, error) &&
                  classic.find("_resource_sky_member") != std::string::npos &&
                  parse(classic, classic_restored, error) && classic_restored.projected_sky.camera != 0 &&
                  classic_restored.projected_sky.objects.size() == wanted.size(),
              "Classic map export discarded sky membership");
    SkyPreviewSelection saved_preview;
    sky_check(load_projected_sky_preview(preview_editor, saved_preview, error) && saved_preview.objects == wanted &&
                  saved_preview.revision == assigned,
              "Saved sky membership could not restore current preview");
    auto refused_scene = compile_scene(preview_editor.document());
    sky_check(!refused_scene.success && refused_scene.world_triangles.empty() &&
                  refused_scene.collision_primitives.empty() && !refused_scene.diagnostics.empty() &&
                  refused_scene.diagnostics.back().object == sky_brush,
              "Unimplemented sky routing silently emitted ordinary SOLID geometry");
    bool isolated = false;
    bsp::CandidateJobOptions opts;
    opts.asset_isolation = [&](const Document &, std::string_view, bsp::CandidateAssetIsolationOutput &, std::string &,
                               const std::atomic_bool *) {
        isolated = true;
        return false;
    };
    bsp::CandidateJobResult result;
    const auto directory =
        std::filesystem::current_path() / "build" /
        ("sky-refusal-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    // Map build: a sky member the native route cannot carry (brush geometry) is not refused; it compiles as
    // ordinary world geometry with a warning naming that brush. The build fails only at the stubbed isolation.
    const bool built =
        bsp::compile_candidate(preview_editor.document(), directory, "mp_sky_refusal", result, error, opts);
    sky_check(std::any_of(result.diagnostics.begin(), result.diagnostics.end(),
                          [&](const CompileDiagnostic &d) {
                              return d.severity == CompileDiagnostic::Severity::Warning && d.object == sky_brush &&
                                     d.message.find("ordinary world geometry") != std::string::npos;
                          }) &&
                  (built ? std::filesystem::exists(directory) : !std::filesystem::exists(directory) && isolated),
              "Unroutable sky brush was not reported by object, or the build failed before isolation");
    auto reject_metadata = [&](Document bad) {
        Editor unchanged;
        auto before = unchanged.revision();
        sky_check(!unchanged.load_document(std::move(bad), error) && unchanged.revision() == before &&
                      unchanged.document().projected_sky.objects.empty(),
                  "Invalid sky metadata changed editor");
    };
    auto invalid_region = restored;
    invalid_region.projected_sky.camera = marker;
    reject_metadata(invalid_region);
    invalid_region = restored;
    invalid_region.projected_sky.objects.push_back(sky_brush);
    reject_metadata(invalid_region);
    invalid_region = restored;
    invalid_region.projected_sky.objects = {max_object_id};
    reject_metadata(invalid_region);
    invalid_region = restored;
    invalid_region.projected_sky.objects = {marker};
    reject_metadata(invalid_region);
    invalid_region = restored;
    invalid_region.projected_sky.objects.clear();
    reject_metadata(invalid_region);
    preview_editor.select(sky_brush);
    sky_check(preview_editor.translate_selection({8, 0, 0}) &&
                  preview_editor.document().projected_sky.objects == wanted &&
                  load_projected_sky_preview(preview_editor, saved_preview, error),
              "Sky membership failed to follow an ordinary transform");
    sky_check(preview_editor.undo(), "Sky transform undo failed");
    const auto clear_revision = preview_editor.revision();
    sky_check(!clear_projected_sky_selection(preview_editor, clear_revision + 1, error) &&
                  !preview_editor.document().projected_sky.objects.empty(),
              "Stale sky clear changed source");
    sky_check(clear_projected_sky_selection(preview_editor, clear_revision, error) &&
                  preview_editor.document().projected_sky.objects.empty(),
              "Sky membership clear failed");
    sky_check(preview_editor.undo() && preview_editor.document().projected_sky.objects == wanted,
              "Sky clear undo did not restore membership");
    preview_editor.select(sky_brush);
    sky_check(preview_editor.erase_selection() && preview_editor.document().projected_sky.objects.empty() &&
                  !preview_editor.document().projected_sky.camera,
              "Deleting final sky member left dangling metadata");
    sky_check(preview_editor.undo() && preview_editor.document().projected_sky.objects == wanted,
              "Sky member deletion undo lost membership");
    preview_editor.select(sky_id);
    sky_check(preview_editor.erase_selection() && preview_editor.document().projected_sky.objects.empty(),
              "Deleting sky camera left dangling membership");
    sky_check(preview_editor.undo() && preview_editor.document().projected_sky.camera == sky_id,
              "Sky camera deletion undo lost membership");
}
}
