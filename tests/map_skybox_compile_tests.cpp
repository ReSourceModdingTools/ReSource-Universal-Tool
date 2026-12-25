// Original source-preflight coverage only; no native renderer admission claim.
#include "modules/ReBuild/map_skybox_compile.hpp"
#include "formats/map_project_io.hpp"
#include "formats/map_bsp_job.hpp"
#include "modules/ReBuild/map_mod_package.hpp"
#include "modules/ReBuild/map_cell_box_classifier.hpp"
#include "formats/map_baked_lighting.hpp"
#include "modules/ReBuild/map_baked_scene.hpp"
#include <chrono>
#include <fstream>
#include <algorithm>
#include <stdexcept>
namespace rsr::map
{
namespace
{
void check(bool good, const char *why)
{
    if (!good)
        throw std::runtime_error(why);
}
std::string snapshot(const Document &d)
{
    std::string text, error;
    check(serialize_project(d, text, error), error.c_str());
    return text;
}
std::vector<std::uint8_t> disk(const std::filesystem::path &path)
{
    std::ifstream input(path, std::ios::binary);
    check(bool(input), "Sky fixture disk file absent");
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}
std::uint32_t word(const std::vector<std::uint8_t> &b, std::size_t p)
{
    check(p <= b.size() && b.size() - p >= 4, "Sky fixture DWORD extent");
    return std::uint32_t(b[p]) | std::uint32_t(b[p + 1]) << 8 | std::uint32_t(b[p + 2]) << 16 |
           std::uint32_t(b[p + 3]) << 24;
}
Entity &entity(Document &d, ObjectId id)
{
    auto it = std::find_if(d.entities.begin(), d.entities.end(), [&](const auto &e) { return e.id == id; });
    check(it != d.entities.end(), "Sky preflight fixture entity absent");
    return *it;
}
}
void test_map_skybox_compile()
{
    std::string error;
    Editor editor;
    const auto brush = editor.add_box({-64, -64, -16}, {64, 64, 0}, "world/fixture_floor");
    const auto normal = editor.add_point_entity("prop_static", {100, 0, 20}),
               first = editor.add_point_entity("prop_static", {10000, 10000, 10000}),
               second = editor.add_point_entity("prop_static", {10016, 10000, 10000});
    for (auto id : {normal, first, second})
    {
        check(editor.set_entity_property(id, "model", "mdl/private/sky_preflight.rmdl"),
              "Sky preflight model authoring");
        check(editor.set_entity_property(id, "solid", "0"), "Sky preflight solid authoring");
    }
    SkyCameraDraft camera;
    camera.origin = {10000, 10000, 10000};
    ObjectId camera_id{};
    check(place_sky_camera(editor, camera, editor.revision(), camera_id, error), error.c_str());
    std::vector<ObjectId> wanted{second, first};
    check(assign_projected_sky_selection(editor, wanted, editor.revision(), error), error.c_str());
    const Document source = editor.document();
    const auto before = snapshot(source);
    SkyStaticCompilePlan plan;
    check(prepare_projected_sky_static_compile(source, plan, error), error.c_str());
    check(plan.enabled && plan.camera_id == camera_id && plan.camera.origin.x == 10000 && plan.camera.sky_scale == 1000,
          "Sky preflight lost actual camera settings");
    check(plan.props == std::vector<ObjectId>({first, second}),
          "Sky preflight did not preserve sorted exact member identities");
    check(!plan.runtime_document.projected_sky.camera && plan.runtime_document.projected_sky.objects.empty(),
          "Sky runtime copy retained editor-only region metadata");
    auto expected = source;
    expected.projected_sky = {};
    check(snapshot(plan.runtime_document) == snapshot(expected) && snapshot(source) == before,
          "Sky preparation changed geometry, entities, allocation or source metadata");
    entity(plan.runtime_document, first).set_property("origin", "0 0 0");
    check(snapshot(source) == before, "Sky runtime copy aliases original source data");
    // A failed preflight must not replace an earlier caller-owned prepared plan.
    auto reject = [&](Document bad) {
        SkyStaticCompilePlan sentinel;
        sentinel.enabled = true;
        sentinel.camera_id = 987;
        sentinel.props = {123};
        sentinel.runtime_document = expected;
        const auto saved = snapshot(sentinel.runtime_document);
        error = "prior error";
        check(!prepare_projected_sky_static_compile(bad, sentinel, error) && !error.empty(),
              "Unsupported sky source was admitted");
        check(sentinel.enabled && sentinel.camera_id == 987 && sentinel.props == std::vector<ObjectId>{123} &&
                  snapshot(sentinel.runtime_document) == saved,
              "Refused sky preflight changed caller output");
        check(snapshot(source) == before, "Refused sky preflight mutated original source");
    };
    // Source issues never refuse the build: they compile with source-derived behavior and a warning.
    auto lenient = [&](Document odd, bool enabled, std::vector<ObjectId> props, bool warned) {
        SkyStaticCompilePlan odd_plan;
        std::vector<std::pair<ObjectId, std::string>> warnings;
        check(prepare_projected_sky_static_compile(odd, odd_plan, error, &warnings), error.c_str());
        check(odd_plan.use_runtime_document && odd_plan.enabled == enabled && odd_plan.props == props &&
                  !odd_plan.runtime_document.projected_sky.camera &&
                  odd_plan.runtime_document.projected_sky.objects.empty(),
              "Lenient sky preflight produced the wrong plan");
        check(warned == !warnings.empty(), "Lenient sky preflight warning presence is wrong");
        check(odd_plan.runtime_document.entities.size() == odd.entities.size(),
              "Lenient sky preflight dropped user content");
    };
    const std::vector<ObjectId> both{first, second}, only_second{second};
    auto bad = source;
    bad.projected_sky.camera = normal;
    lenient(bad, true, both, true);
    bad = source;
    bad.projected_sky.camera = 0;
    lenient(bad, true, both, true);
    bad = source;
    bad.projected_sky.objects.clear();
    lenient(bad, false, {}, true);
    bad = source;
    bad.projected_sky.objects = {first, first};
    lenient(bad, true, {first}, true);
    bad = source;
    bad.projected_sky.objects = {second, first};
    lenient(bad, true, both, false);
    bad = source;
    bad.projected_sky.objects = {max_object_id};
    lenient(bad, false, {}, true);
    bad = source;
    bad.projected_sky.objects = {brush};
    lenient(bad, false, {}, true);
    bad = source;
    entity(bad, first).set_property("classname", "prop_dynamic");
    lenient(bad, true, only_second, true);
    bad = source;
    entity(bad, first).brushes.push_back(make_box(900, {-1, -1, -1}, {1, 1, 1}));
    // Static-prop collection itself (map_static_props) refuses brush geometry on prop_static.
    reject(bad);
    bad = source;
    entity(bad, first).set_property("solid", "6");
    lenient(bad, true, both, true);
    bad = source;
    entity(bad, camera_id).set_property("unknown_camera_key", "kept");
    entity(bad, camera_id).set_property("spawnclass", "customFog");
    lenient(bad, true, both, true);
    bad = source;
    entity(bad, camera_id).set_property("skyscale", "0");
    lenient(bad, false, {}, true);
    // Unassigned world props keep native instance collision; only sky members must be noncolliding.
    {
        auto colliding_world = source;
        entity(colliding_world, normal).set_property("solid", "6");
        SkyStaticCompilePlan colliding_plan;
        check(prepare_projected_sky_static_compile(colliding_world, colliding_plan, error), error.c_str());
        check(colliding_plan.enabled && colliding_plan.props == plan.props,
              "Sky preflight refused a colliding world prop outside the sky region");
    }
    bad = source;
    entity(bad, first).set_property("model", "models/unsupported.mdl");
    reject(bad);
    // Water, trigger and decal stages compose with the sky cell; the preflight admits the mix.
    auto admit = [&](const Document &mixed_source) {
        SkyStaticCompilePlan mixed_plan;
        check(prepare_projected_sky_static_compile(mixed_source, mixed_plan, error), error.c_str());
        check(mixed_plan.enabled && mixed_plan.props == plan.props, "Sky preflight refused a composable world mix");
    };
    for (const auto *cls : {"trigger_multiple", "TRIGGER_MULTIPLE", "resource_water_volume"})
    {
        auto mixed_source = source;
        Entity mixed;
        mixed.id = mixed_source.next_id++;
        mixed.set_property("classname", cls);
        mixed_source.entities.push_back(std::move(mixed));
        admit(mixed_source);
    }
    auto surface = make_flat_terrain_grid(1, 1, 16);
    surface.id = source.next_id;
    bad = source;
    bad.next_id++;
    bad.terrains.push_back(surface);
    bad.projected_sky.objects = {surface.id};
    lenient(bad, false, {}, true);
    {
        auto mixed_source = source;
        surface.kind = TerrainMeshKind::Decal;
        mixed_source.next_id++;
        mixed_source.terrains.push_back(surface);
        admit(mixed_source);
    }
    bad = source;
    auto duplicate = entity(bad, camera_id);
    duplicate.id = bad.next_id++;
    bad.entities.push_back(std::move(duplicate));
    lenient(bad, true, both, true);
    // Actual source publication and disk readback, with authored provider bounds
    // and zero isolated package assets. This is not a game-loading assertion.
    const auto root =
        std::filesystem::current_path() / "build" /
        ("sky-compile-tests-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    check(std::filesystem::create_directory(root), "Cannot reserve owned sky compile fixture root");
    bsp::CandidateJobOptions job;
    job.workers = 1;
    bool provider_called = false;
    job.asset_isolation = [&](const Document &runtime, std::string_view, bsp::CandidateAssetIsolationOutput &output,
                              std::string &, const std::atomic_bool *) {
        provider_called = true;
        check(!runtime.projected_sky.camera && runtime.projected_sky.objects.empty(),
              "Provider received sky editor metadata");
        output.static_prop_models = {{"mdl/private/sky_preflight.rmdl", {{-8, -8, -8}, {8, 8, 8}}, 1}};
        return true;
    };
    bsp::CandidateJobResult result;
    check(bsp::compile_candidate(source, root / "candidate", "mp_sky_compile_fixture", result, error, job),
          error.c_str());
    check(provider_called && result.published && result.static_prop_instances == 3 &&
              result.static_prop_lighting_ready && !result.isolated_assets && !result.engine_ready &&
              !result.full_physics_parity,
          "Sky publication overclaimed runtime proof or lost providers");
    const auto saved = disk(result.output_dir / "mp_sky_compile_fixture.rmap");
    Document reopened;
    check(parse_project(std::string(saved.begin(), saved.end()), reopened, error) && snapshot(reopened) == before,
          "Published project lost source sky assignment");
    bsp::Container image;
    const auto encoded = disk(result.output_dir / "mp_sky_compile_fixture.bsp");
    check(bsp::parse_container(encoded, image, error) && bsp::validate_authored_candidate(image, error), error.c_str());
    std::vector<bsp::EntitySidecar> sidecars;
    for (const char *part : {"env", "fx", "script", "snd", "spawn"})
    {
        const auto suffix = std::string("_") + part + ".ent";
        const auto path = result.output_dir / ("mp_sky_compile_fixture" + suffix);
        if (std::filesystem::exists(path))
            sidecars.push_back({suffix, disk(path)});
    }
    check(validate_projected_sky_runtime_entities(image, sidecars, error), error.c_str());
    std::uint32_t cell = 99;
    check(query_cell_box_classifier(image.lumps[1].bytes, image.lumps[0x6a].bytes, camera.origin, cell, error) &&
              cell == 1 && query_cell_box_classifier(image.lumps[1].bytes, image.lumps[0x6a].bytes, {}, cell, error) &&
              cell == 0,
          "Published native sky/world routing differs");
    const auto &portals = image.lumps[0x6c].bytes;
    check(portals.size() == 72, "Sky candidate lacks six virtual apertures");
    for (unsigned i = 0; i < 6; ++i)
        check(((word(portals, i * 12 + 4) >> 16) & 65535) == 3, "Sky aperture destination is not cellcount+1");
    auto world = source;
    world.projected_sky = {};
    std::erase_if(world.entities, [](const auto &e) { return e.property("classname") == "prop_static"; });
    CompileOptions compile_options;
    compile_options.workers = 1;
    compile_options.plan_lightmap_charts = false;
    compile_options.preview_lighting = false;
    auto scene = compile_scene(world, compile_options);
    check(scene.success, "Sky comparison world failed to compile");
    bsp::Container base;
    bsp::GeometryInfo info;
    bsp::GeometryOptions base_options;
    base_options.close_world = true; // as every compile job does
    check(bsp::emit_geometry(scene, base, info, error, base_options), error.c_str());
    for (unsigned n : {3u, 0x12u, 0x13u, 0x14u, 0x15u, 0x30u, 0x50u, 0x51u, 0x52u})
        check(image.lumps[n].bytes == base.lumps[n].bytes, "Sky job changed world geometry/collision streams");
    MapModPackageOptions packaging;
    packaging.candidate_directory = result.output_dir;
    packaging.destination_parent = root;
    packaging.mod_folder = "sky_compile_fixture_mod";
    packaging.map_name = "mp_sky_compile_fixture";
    packaging.map_version = "0.1.0";
    MapModPackageResult packaged;
    check(package_map_mod(packaging, packaged, error), error.c_str());
    check(packaged.published && !packaged.engine_ready &&
              disk(packaged.output_directory / "maps/mp_sky_compile_fixture.bsp") == encoded,
          "Sky mod changed BSP or overclaimed engine acceptance");
    check(snapshot(source) == before, "Sky job mutated caller source");
    // Validate emitted partition bytes, rather than trusting source identities.
    auto wrong_camera = world;
    entity(wrong_camera, camera_id).set_property("origin", "0 0 0");
    auto corrupted = image;
    std::vector<bsp::EntitySidecar> altered;
    check(bsp::emit_entities(wrong_camera, corrupted, altered, error), error.c_str());
    check(!validate_projected_sky_runtime_entities(corrupted, altered, error) && !error.empty(),
          "Camera moved into world cell was accepted after actual partition emission");
    auto world_in_sky = world;
    Entity player;
    player.id = world_in_sky.next_id++;
    player.set_property("classname", "info_player_start");
    player.set_property("origin", "10000 10000 10000");
    world_in_sky.entities.push_back(player);
    corrupted = image;
    altered.clear();
    check(bsp::emit_entities(world_in_sky, corrupted, altered, error), error.c_str());
    {
        std::vector<std::pair<ObjectId, std::string>> runtime_warnings;
        check(validate_projected_sky_runtime_entities(corrupted, altered, error, &runtime_warnings) &&
                  runtime_warnings.size() == 1,
              "World player emitted in sky cell was refused or not reported as one warning");
    }
    // A contract-only entity fixture puts the sky at zero. It intentionally does
    // not claim this modified classifier is a complete compiler-produced BSP.
    auto zero_camera = camera;
    zero_camera.origin = {};
    auto origin_entities = world;
    Entity encoded_camera;
    check(encode_sky_camera_entity(zero_camera, camera_id, encoded_camera, error), error.c_str());
    entity(origin_entities, camera_id) = std::move(encoded_camera);
    player.id = origin_entities.next_id++;
    std::erase_if(player.properties, [](const auto &pair) { return pair.first == "origin"; });
    origin_entities.entities.push_back(player);
    CellBoxClassifier classifier;
    CellBoxClassifierOptions classifier_options;
    classifier_options.world_bounds = {{10000, 10000, 10000}, {10100, 10100, 10100}};
    classifier_options.box_bounds = {{-100, -100, -100}, {100, 100, 100}};
    classifier_options.box_camera = {};
    check(make_cell_box_classifier({}, classifier_options, classifier, error), error.c_str());
    corrupted = image;
    corrupted.lumps[1].bytes = classifier.planes;
    corrupted.lumps[0x6a].bytes = classifier.nodes;
    altered.clear();
    check(bsp::emit_entities(origin_entities, corrupted, altered, error), error.c_str());
    {
        std::vector<std::pair<ObjectId, std::string>> runtime_warnings;
        check(validate_projected_sky_runtime_entities(corrupted, altered, error, &runtime_warnings) &&
                  std::any_of(runtime_warnings.begin(), runtime_warnings.end(),
                              [](const auto &w) { return w.second.find("info_player_start") != std::string::npos; }),
              "Missing world entity origin bypassed default-zero sky classification");
    }
    auto baked_job = job;
    BakedLightingOptions lighting;
    lighting.workers = 1;
    lighting.luxel_size = 64;
    lighting.max_samples = 65536;
    baked_job.baked_lighting = make_candidate_baked_lighting_callback(lighting);
    bsp::CandidateJobResult baked;
    check(bsp::compile_candidate(source, root / "baked_candidate", "mp_sky_baked_fixture", baked, error, baked_job),
          error.c_str());
    check(baked.published && baked.baked_lighting && baked.lighting_pages && !baked.engine_ready,
          "Baked projected-sky composition did not publish bounded native lightmaps");
    bsp::Container baked_image;
    check(bsp::parse_container(disk(baked.output_dir / "mp_sky_baked_fixture.bsp"), baked_image, error) &&
              bsp::validate_authored_candidate(baked_image, error),
          error.c_str());
    check(baked_image.lumps[0x12].bytes == image.lumps[0x12].bytes &&
              baked_image.lumps[0x13].bytes == image.lumps[0x13].bytes &&
              baked_image.lumps[0x6c].bytes == image.lumps[0x6c].bytes,
          "Baked composition changed collision or sky aperture routing");
    BakedSceneSnapshot baked_preview;
    check(decode_baked_scene(baked_image, baked_preview, error) && !baked_preview.vertices.empty() &&
              baked_preview.lighting.structural_ready && !baked_preview.lighting.engine_ready,
          error.c_str());
    check(snapshot(source) == before, "Baked projected-sky job changed authored source");
    // Disabled source preparation intentionally resets a reused plan rather than
    // manufacturing an implicit sky assignment from a camera or distant props.
    auto ordinary = source;
    ordinary.projected_sky = {};
    const auto ordinary_before = snapshot(ordinary);
    check(prepare_projected_sky_static_compile(ordinary, plan, error) && !plan.enabled && !plan.camera_id &&
              plan.props.empty() && plan.runtime_document.entities.empty() && error.empty(),
          "No-region source created an implicit projected sky plan");
    check(snapshot(ordinary) == ordinary_before, "No-region preflight changed source");
}
}
