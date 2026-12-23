#include "modules/ReBuild/map_source_scene_assembly.hpp"
#include "map_tf2_s3_visibility_tests.hpp"
#include "modules/ReBuild/map_bsp_hierarchy.hpp"
#include <algorithm>
#include <stdexcept>
#include <bit>
namespace rsr::map
{
namespace
{
void check(bool good, const std::string &why)
{
    if (!good)
        throw std::runtime_error(why);
}
bool same(const bsp::Container &a, const bsp::Container &b)
{
    for (unsigned n = 0; n < 128; ++n)
        if (a.lumps[n].bytes != b.lumps[n].bytes || a.lumps[n].version != b.lumps[n].version ||
            a.lumps[n].four_cc != b.lumps[n].four_cc)
            return false;
    return true;
}
}
void test_map_source_scene_assembly()
{
    bsp::tf2_visibility::test_conversion();
    Editor editor;
    editor.add_box({-32, -32, -16}, {32, 32, 0}, "world/fixture_floor");
    editor.add_box({64, -16, 0}, {96, 16, 24}, "world/fixture_floor");
    CompileOptions options;
    options.plan_lightmap_charts = false;
    auto scene = compile_scene(editor.document(), options);
    check(scene.success, "Source scene fixture compile failed");
    std::string error;
    bsp::Container input;
    bsp::GeometryInfo geometry;
    bsp::GeometryOptions render_options;
    render_options.emit_collision = false;
    render_options.preserve_object_boundaries = true;
    check(bsp::emit_geometry(scene, input, geometry, error, render_options), error);
    check(bsp::emit_single_cell_world(geometry, input, error), error);
    bsp::GeometryInfo verified;
    check(inspect_source_scene_render_geometry(input, verified, error), error);
    bsp::StaticPropDictionary props;
    props.models = {"mdl/private/scene-fixture.rmdl"};
    for (unsigned i = 0; i < 300; ++i)
    {
        bsp::StaticPropInstance p;
        p.entity = i + 10;
        p.model = props.models[0];
        p.origin = {double(i) * 16, 0, 8};
        p.lighting_origin = p.origin;
        props.instances.push_back(p);
    }
    props.first_transparent = 299;
    props.first_alpha_sorted = 299;
    bsp::StaticPropModelBounds model{props.models[0], {{-8, -8, -8}, {8, 8, 8}}, 1};
    Document bootstrap;
    Entity world;
    world.id = 1;
    world.properties = {{"classname", "worldspawn"}};
    bootstrap.entities.push_back(world);
    Entity spawn;
    spawn.id = 2;
    spawn.properties = {{"classname", "info_player_start"}, {"origin", "0 0 64"}};
    bootstrap.entities.push_back(spawn);
    bootstrap.next_id = 3;
    bsp::Container output;
    std::vector<bsp::EntitySidecar> sidecars;
    check(assemble_source_scene_analysis(input, verified, props, std::span(&model, 1), bootstrap, output, sidecars,
                                         error),
          error);
    check(sidecars.size() == 1 && sidecars[0].suffix == "_spawn.ent", "Scene player start lost native partition");
    bsp::StaticPropDictionary parsed;
    check(bsp::validate_static_prop_dictionary(output.lumps[0x23].bytes, parsed, error,
                                               bsp::StaticPropFormatPolicy::source_render_subdivisions) &&
              parsed.instances.size() == 300 && parsed.first_alpha_sorted == 299,
          "Scene lost source render counters/props");
    check(bsp::validate_static_prop_dictionary(output.lumps[0x23].bytes, parsed, error) &&
              parsed.instances.size() == 300 && parsed.first_alpha_sorted == 299,
          "Scene render counters depended on format policy instead of source data");
    check(bsp::validate_hierarchical_world_visibility(verified, output, error,
                                                      bsp::StaticPropFormatPolicy::source_render_subdivisions),
          error);
    for (unsigned n : {2u, 3u, 0xeu, 0x10u, 0x11u, 0x12u, 0x13u, 0x1eu, 0x47u, 0x4fu, 0x50u, 0x51u, 0x52u})
        check(output.lumps[n].bytes == input.lumps[n].bytes, "Scene modified render/collision streams");
    auto multiplayer = bootstrap;
    multiplayer.entities.back().properties = {{"classname", "info_spawnpoint_human_start"}, {"origin", "0 0 64"}};
    check(assemble_source_scene_analysis(input, verified, props, std::span(&model, 1), multiplayer, output, sidecars,
                                         error),
          "Multiplayer human start rejected");
    multiplayer.entities.back().properties = {{"classname", "info_spawnpoint_human"}, {"origin", "0 0 64"}};
    check(!assemble_source_scene_analysis(input, verified, props, std::span(&model, 1), multiplayer, output, sidecars,
                                          error),
          "Respawn point counted as initial start");
    const auto prior = output;
    {
        // Without provider bounds every prop keeps its dictionary row and is culled as a point at its origin;
        // each one is reported by its object and the render/collision streams stay untouched.
        bsp::Container pointed;
        std::vector<bsp::EntitySidecar> pointed_sidecars;
        std::vector<std::pair<ObjectId, std::string>> warnings;
        check(assemble_source_scene_analysis(input, verified, props, {}, bootstrap, pointed, pointed_sidecars, error,
                                             nullptr, false, false, &warnings),
              "Missing provider bounds failed the scene: " + error);
        check(warnings.size() == props.instances.size() &&
                  std::all_of(warnings.begin(), warnings.end(),
                              [](const auto &w) { return w.second.find("culled as a point") != std::string::npos; }),
              "Props without provider bounds were not each reported");
        check(pointed.lumps[0x23].bytes == prior.lumps[0x23].bytes,
              "Missing provider bounds changed the static-prop dictionary");
        for (unsigned n : {2u, 3u, 0xeu, 0x10u, 0x11u, 0x12u, 0x13u, 0x1eu, 0x47u, 0x4fu, 0x50u, 0x51u, 0x52u})
            check(pointed.lumps[n].bytes == input.lumps[n].bytes, "Missing provider bounds modified render streams");
    }
    bootstrap.entities.pop_back();
    check(!assemble_source_scene_analysis(input, verified, props, std::span(&model, 1), bootstrap, output, sidecars,
                                          error) &&
              same(prior, output),
          "Missing spawn accepted or changed output");
    auto native32 = input;
    const auto original_vertices = native32.lumps[0x47].bytes;
    const auto vertices = original_vertices.size() / 20;
    auto put = [](std::vector<std::uint8_t> &b, std::size_t p, std::uint32_t value) {
        for (unsigned n = 0; n < 4; ++n)
            b.at(p + n) = std::uint8_t(value >> (n * 8));
    };
    for (std::size_t v = 0; v < vertices; ++v)
    {
        auto at = native32.lumps[0x49].bytes.size();
        native32.lumps[0x49].bytes.insert(native32.lumps[0x49].bytes.end(), original_vertices.begin() + v * 20,
                                          original_vertices.begin() + (v + 1) * 20);
        native32.lumps[0x49].bytes.resize(at + 32);
        put(native32.lumps[0x49].bytes, at + 20, 0x3f000000u);
        put(native32.lumps[0x49].bytes, at + 24, 0x3f000000u);
        put(native32.lumps[0x49].bytes, at + 28, std::uint32_t(vertices + v));
        auto normal_at = native32.lumps[30].bytes.size();
        native32.lumps[30].bytes.resize(normal_at + 12);
        put(native32.lumps[30].bytes, normal_at, std::bit_cast<std::uint32_t>(1.f));
    }
    native32.lumps[0x47].bytes.clear();
    for (std::size_t m = 0; m < native32.lumps[0x50].bytes.size() / 28; ++m)
    {
        put(native32.lumps[0x50].bytes, m * 28 + 24, 0x100200);
        native32.lumps[0x50].bytes[m * 28 + 10] = 2;
        native32.lumps[0x52].bytes[m * 12 + 2] = 0;
        native32.lumps[0x52].bytes[m * 12 + 3] = 0;
    }
    bsp::GeometryInfo native_geometry;
    check(inspect_source_scene_render_geometry(native32, native_geometry, error) &&
              native_geometry.render_vertices == vertices,
          "Explicit source native32 frame profile refused");
    auto bad_tangent = native32;
    put(bad_tangent.lumps[0x49].bytes, 28, 0);
    check(!inspect_source_scene_render_geometry(bad_tangent, verified, error),
          "Source native32 invalid tangent association admitted");
    auto mixed = native32;
    mixed.lumps[0x47].bytes = original_vertices;
    check(!inspect_source_scene_render_geometry(mixed, verified, error),
          "Mixed source native20/native32 streams admitted");
    auto classified = native32;
    const auto mesh_count = classified.lumps[0x50].bytes.size() / 28;
    check(mesh_count > 1, "Classified scene fixture needs independent source runs");
    const auto sky_mesh_at = (mesh_count - 1) * 28;
    const auto sky_triangles = std::uint16_t(classified.lumps[0x50].bytes[sky_mesh_at + 4]) |
                               (std::uint16_t(classified.lumps[0x50].bytes[sky_mesh_at + 5]) << 8);
    const auto sky_vertices = std::size_t(sky_triangles) * 3;
    const auto ordinary_vertices = vertices - sky_vertices;
    classified.lumps[0x47].bytes.insert(classified.lumps[0x47].bytes.end(), original_vertices.end() - sky_vertices * 20,
                                        original_vertices.end());
    classified.lumps[0x49].bytes.resize(ordinary_vertices * 32);
    classified.lumps[30].bytes.resize((vertices + ordinary_vertices) * 12);
    put(classified.lumps[0x50].bytes, (mesh_count - 1) * 28 + 24, 0x404);
    classified.lumps[0x50].bytes[(mesh_count - 1) * 28 + 10] = 0;
    classified.lumps[0x52].bytes[(mesh_count - 1) * 12 + 2] = 255;
    classified.lumps[0x52].bytes[(mesh_count - 1) * 12 + 3] = 255;
    put(classified.lumps[0x52].bytes, (mesh_count - 1) * 12 + 8, 0);
    SourceWorldRenderCategories categories;
    categories.target_categories.resize(mesh_count);
    categories.target_categories.back() = 3;
    categories.target_boundaries.fill(std::uint32_t(mesh_count - 1));
    for (unsigned n = 0; n < 3; ++n)
        put(classified.lumps[0x7b].bytes, n * 4, std::uint32_t(mesh_count - 1));
    put(classified.lumps[0x7b].bytes, 12, (std::uint32_t(mesh_count - 1) + 63u) & ~63u);
    bsp::GeometryInfo classified_geometry;
    check(!inspect_source_scene_render_geometry(classified, classified_geometry, error),
          "Mixed sky stream accepted without category admission");
    check(inspect_source_scene_render_geometry(classified, classified_geometry, error, &categories), error.c_str());
    bootstrap.entities.push_back(spawn);
    bsp::Container classified_output;
    check(assemble_source_scene_analysis(classified, classified_geometry, props, std::span(&model, 1), bootstrap,
                                         classified_output, sidecars, error, &categories),
          error.c_str());
    check(bsp::validate_hierarchical_world_visibility(classified_geometry, classified_output, error,
                                                      bsp::StaticPropFormatPolicy::source_render_subdivisions,
                                                      categories.target_boundaries),
          error.c_str());
    SourceWorldRenderCategories rejected;
    check(!verify_source_scene_categories({}, std::string(64, 'a'), classified, classified_geometry, rejected, error),
          "Fabricated source category admission accepted");
    // The engine loads any map revision, and row 63 and up of the cubemap byte only exists as 255.
    auto revised = input;
    revised.map_revision = 7;
    check(inspect_source_scene_render_geometry(revised, verified, error), "Map revision refused: " + error);
    revised.lumps[0x50].bytes[11] = 255;
    check(inspect_source_scene_render_geometry(revised, verified, error), "Mesh without a cubemap refused: " + error);
    revised.lumps[0x50].bytes[11] = 63;
    check(!inspect_source_scene_render_geometry(revised, verified, error), "Cubemap row 63 accepted");
    auto thin = input;
    put(thin.lumps[0x51].bytes, 12, std::bit_cast<std::uint32_t>(0.5f));
    check(!inspect_source_scene_render_geometry(thin, verified, error),
          "Mesh bounding radius below its vertices accepted");
    auto corrupted = input;
    corrupted.lumps[0x47].bytes[0] ^= 1;
    check(!inspect_source_scene_render_geometry(corrupted, verified, error), "Corrupt render association accepted");
}
}
