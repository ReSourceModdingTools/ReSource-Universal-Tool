// map-reference-self-test: authors the reference map headlessly, round-trips the project file,
// compiles it through the same candidate path as map-compile-candidate (Baked lighting, particle precache,
// asset isolation) and verifies each item in the compiled output. Any FAIL returns nonzero.
// Not covered headlessly: cubemap images (need the viewport D3D capture; only lump-42 samples are checked),
// in-game runtime behaviour of gameplay objects and visual correctness.
#include "map_spawn_tower.hpp"
#include "foundation/alloc_trace.hpp"
#include "foundation/guid.hpp"
#include "map_reference_exhibits.hpp"
#include "map_reference_map.hpp"
#include "map_reference_npc.hpp"
#include "map_reference_props.hpp"
#include "formats/rb_ai_navigation.hpp"
#include "formats/scratch.hpp"
#include "foundation/core.hpp"
#include "modules/ReBuild/map_face_smoothing.hpp"
#include "formats/map_animated_props.hpp"
#include "formats/map_audio_entities.hpp"
#include "formats/map_asset_isolation_pipeline.hpp"
#include "formats/map_baked_lighting.hpp"
#include "modules/ReBuild/map_lightmap_format.hpp"
#include "formats/map_lighting_volumes.hpp"
#include "modules/ReBuild/map_entity_previews.hpp"
#include "formats/map_material_audit.hpp"
#include "foundation/map_material_binding.hpp"
#include "modules/ReBuild/map_brush_shape_edit.hpp"
#include "formats/map_bsp.hpp"
#include "modules/ReBuild/map_bsp_import.hpp"
#include "formats/map_bsp_job.hpp"
#include "modules/ReBuild/map_cubemap.hpp"
#include "modules/ReBuild/map_cubemap_vtf.hpp"
#include "formats/map_document.hpp"
#include "formats/map_terrain_cover.hpp"
#include "modules/ReBuild/map_entity_io_partition.hpp"
#include "formats/map_navmesh.hpp"
#include "formats/map_model_parts.hpp"
#include "modules/ReBuild/map_mod_package.hpp"
#include "formats/wrap.hpp"
#include "formats/map_particle_precache.hpp"
#include "modules/ReBuild/map_particle_viewport.hpp"
#include "formats/map_project_io.hpp"
#include "modules/ReBuild/map_property_sheet.hpp"
#include "modules/ReBuild/map_script_model_names.hpp"
#include "formats/map_scripts.hpp"
#include "modules/ReBuild/map_static_prop_rui.hpp"
#include "formats/map_places.hpp"
#include "modules/ReBuild/map_surface_types.hpp"
#include "foundation/map_naming.hpp"
#include "foundation/map_vpk_source.hpp"
#include "formats/map_requirements.hpp"
#include "formats/map_scene_models.hpp"
#include "modules/ReBuild/map_world_collision_packet.hpp"
#include "modules/ReBuild/map_water_document.hpp"
#include "modules/ReBuild/load_sampler.hpp"
#include "modules/ReBuild/map_brush_models.hpp"
#include "modules/ReBuild/map_navigation_contents.hpp"
#include "modules/ReBuild/map_stair_ramp.hpp"
#include "formats/map_spawn_markers.hpp"
#include "modules/ReBuild/map_tool_contents.hpp"
#include "modules/ReBuild/map_world_collision_packet.hpp"
#include "foundation/squirrel_compile.hpp"
#include "engine/vtf_decode.hpp"
#include <algorithm>
#include "formats/rpak.hpp"
#include "formats/material.hpp"

#include <chrono>
#include <cmath>
#include <numbers>
#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <thread>

namespace rsr::map
{
namespace
{
// rBSP 47 lump indices (format definition).
constexpr std::size_t lump_cubemap_samples = 0x2A;
constexpr std::size_t lump_world_lights = 0x36;

struct Checker
{
    std::size_t failed = 0;
    void check(std::string_view name, bool ok, std::string_view reason)
    {
        failed += ok ? 0 : 1;
        std::cout << (ok ? "pass " : "FAIL ") << name;
        if (!reason.empty())
            std::cout << ": " << reason;
        std::cout << std::endl; // piped output shows each check when it finishes
    }
};
// Memory of the process now and at most so far. The stage that raises the peak is the one to look at.
std::string memory_text(std::size_t now, std::size_t peak)
{
    return ", " + std::to_string(now >> 20) + " MB, peak " + std::to_string(peak >> 20) + " MB";
}
std::string memory_text()
{
    const auto memory = map_process_memory();
    return memory_text(memory.now, memory.peak);
}
// Elapsed time and average busy cores of the named part since the previous one: a slow or single-threaded part of the
// test is visible in every log.
struct PartClock
{
    static double cpu_ms()
    {
        return map_process_cpu_ms();
    }
    std::chrono::steady_clock::time_point last = std::chrono::steady_clock::now();
    double cpu = cpu_ms();
    void part(std::string_view name)
    {
        const auto now = std::chrono::steady_clock::now();
        const double ms = std::chrono::duration<double, std::milli>(now - last).count(), used = cpu_ms();
        std::cout << "timing " << name << ": " << std::llround(ms) << " ms, "
                  << std::llround(10 * (used - cpu) / std::max(ms, 1.0)) / 10.0 << " cores busy" << memory_text() << std::endl;
        last = now;
        cpu = used;
    }
};
// The measured parts of a stage below its timing line: time, average busy cores and, when it ran more than once, how
// often.
void print_phases(const std::vector<PhaseTiming> &phases, std::size_t indent)
{
    for (const auto &phase : phases)
    {
        std::cout << "timing " << std::string(indent, ' ') << phase.name << ": " << std::llround(phase.ms) << " ms, "
                  << std::llround(10 * phase.cpu_ms / std::max(phase.ms, 1.0)) / 10.0 << " cores busy" << memory_text(phase.memory, phase.peak_memory);
        if (phase.calls != 1)
            std::cout << ", " << phase.calls << " calls";
        std::cout << '\n';
        print_phases(phase.parts, indent + 2);
    }
}

std::map<std::string, std::size_t> classnames(const Document &doc)
{
    std::map<std::string, std::size_t> out;
    for (const auto &e : doc.entities)
        if (auto c = e.property("classname"); !c.empty())
            ++out[c];
    return out;
}

// A compiled-output check applies only when the authoring item it covers was authored.
bool authored(const ReferenceMapReport &report, std::string_view item)
{
    const auto *i = report.find(item);
    return i && i->ok;
}

// Surface type id of every world collision triangle, with its centre.
struct CollidedSurface
{
    std::uint8_t id{};
    std::uint32_t property{};
    double x{}, z{};
};
std::vector<CollidedSurface> collided_surfaces(const bsp::Container &image)
{
    namespace c = bsp::collision;
    std::vector<CollidedSurface> out;
    std::string why;
    c::Tree tree;
    bool rows = true;
    if (!c::model_tree(bsp::collision_lumps(image), 0, tree, why) ||
        !c::read_triangles(
            tree,
            [&](const c::Triangle &t) {
                const auto row = c::surface_property(tree, t.surface_property);
                rows = rows && row;
                if (row)
                    out.push_back({row->id, t.surface_property, (t.points[0][0] + t.points[1][0] + t.points[2][0]) / 3.0,
                                   (t.points[0][2] + t.points[1][2] + t.points[2][2]) / 3.0});
            },
            why))
        throw std::runtime_error(why);
    if (!rows)
        throw std::runtime_error("a collision triangle names a surface property the map does not have");
    return out;
}
// Footsteps, impacts and physics follow the surface type id of the collision, not the drawn material: brushes with
// different types, and the 2 sides of a painted terrain blend (flat, so its triangles are also merge candidates),
// must keep theirs through CompileScene and emit_geometry.
void check_surface_collision(Checker &t)
{
    constexpr std::uint8_t first_id = 5, second_id = 9;
    constexpr double ground = 256;
    Editor editor;
    editor.add_box({0, 0, 0}, {64, 64, 16}, "world/surface_first");
    editor.add_box({128, 0, 0}, {192, 64, 16}, "world/surface_second");
    TerrainMesh mesh;
    mesh.materials = mesh.material_layers = {"world/surface_first", "world/surface_second"};
    const std::array<float, 4> paint{.2f, .2f, .8f, .8f}; // weight of the second layer per column
    for (std::size_t column = 0; column < paint.size(); ++column)
        for (unsigned row = 0; row < 2; ++row)
        {
            TerrainVertex v;
            v.position = {column * 64.0, row * 64.0, ground};
            v.uv = {double(column), double(row)};
            v.material_weights = TerrainLayerWeights::of(std::array{1 - paint[column], paint[column]});
            mesh.vertices.push_back(v);
        }
    for (std::uint32_t column = 0; column + 1 < paint.size(); ++column)
    {
        const auto at = column * 2;
        TerrainTriangle a, b;
        a.indices = {at, at + 2, at + 3};
        b.indices = {at, at + 3, at + 1};
        mesh.triangles.push_back(a);
        mesh.triangles.push_back(b);
    }
    std::string error;
    if (!editor.add_terrain(mesh, error))
        throw std::runtime_error(error);
    CompileOptions options;
    options.plan_lightmap_charts = false;
    const auto material = [&](std::string name, std::uint8_t id) -> CompileMaterial & {
        CompileMaterial m;
        m.name = std::move(name);
        m.surface_id = id;
        options.material_dimensions.push_back(std::move(m));
        return options.material_dimensions.back();
    };
    material("world/surface_first", first_id);
    material("world/surface_second", second_id);
    material("world/surface_blend", second_id).low_alpha_surface_id = first_id;
    CompileTerrainBlendProvider blend;
    blend.layers = {"world/surface_first", "world/surface_second"};
    blend.material = "world/surface_blend";
    options.terrain_blend_providers.push_back(blend);
    const auto scene = compile_scene(editor.document(), options);
    bsp::Container image;
    bsp::GeometryInfo geometry;
    bsp::GeometryOptions native;
    native.native32_blend_staging = true; // the world path that stores the paint
    if (!scene.success || !bsp::emit_geometry(scene, image, geometry, error, native))
        throw std::runtime_error(error.empty() ? "the test scene did not compile" : error);
    std::size_t boxes = 0, painted = 0, wrong = 0;
    std::set<std::uint32_t> first_rows, second_rows;
    for (const auto &s : collided_surfaces(image))
    {
        const bool terrain = s.z > ground / 2;
        // The second box and paint lie beyond x = 96, which also splits the middle column: 1 of its triangles has 2
        // corners in the high paint, the other 2 in the low paint.
        const bool second = s.x > 96;
        ++(terrain ? painted : boxes);
        wrong += s.id != (second ? second_id : first_id);
        (s.id == second_id ? second_rows : first_rows).insert(s.property);
    }
    bool shared = false;
    for (const auto row : first_rows)
        shared = shared || second_rows.contains(row);
    t.check("different surface types keep different collision properties",
            !wrong && !shared && boxes == 24 && painted == 6 && !first_rows.empty() && !second_rows.empty(),
            std::to_string(boxes) + " brush and " + std::to_string(painted) + " painted terrain triangles, " +
                std::to_string(wrong) + " with the wrong surface type");
}
// Stairs with a landing, turned by an odd angle: each of the 2 flights has a ramp that only players and NPCs collide
// with, that sounds like the steps and that adds nothing to the drawn mesh. The steps stay solid for bullets.
void check_stair_ramp(Checker &t)
{
    constexpr const char *name = "stairs have an invisible ramp for players and NPCs";
    constexpr std::uint8_t step_id = 5;
    constexpr double tread = 16, rise = 8, width = 96, landing = 64, degrees = 33;
    std::vector<CompileBounds> steps;
    double x = 0, z = 0;
    for (const double depth : {tread, tread, tread, tread, landing, tread, tread, tread, landing})
    {
        z += rise;
        steps.push_back({{x, 0, 0}, {x + depth, width, z}});
        x += depth;
    }
    const auto ramps = stair_ramps(steps);
    const auto *clip = tool_contents(stair_rules().ramp_material);
    if (ramps.size() != 2 || !clip)
    {
        t.check(name, false, std::to_string(ramps.size()) + " ramps for 2 flights");
        return;
    }
    // The front edge of every step lies on the slope of 1 of the ramps.
    std::size_t off_slope = 0;
    for (const auto &step : steps)
    {
        const Vec3 edge{step.minimum.x, step.minimum.y, step.maximum.z};
        off_slope += std::none_of(ramps.begin(), ramps.end(), [&](const Brush &ramp) {
            const auto &p = ramp.faces.back().points;
            const auto normal = cross(p[2] - p[0], p[1] - p[0]);
            return std::abs(dot(normal, edge - p[0])) <= 1e-6 * length(normal);
        });
    }
    const std::vector<CompileBounds> steep{{{0, 0, 0}, {8, width, 32}}, {{8, 0, 0}, {16, width, 64}}};
    const bool steep_left_out = stair_ramps(steep).empty();
    const auto build = [&](bool with_ramps, bsp::Container &image, bsp::GeometryInfo &geometry) {
        Document document = Editor{}.document();
        const auto world = std::find_if(document.entities.begin(), document.entities.end(),
                                        [](const Entity &e) { return e.property("classname") == "worldspawn"; });
        if (world == document.entities.end())
            throw std::runtime_error("the test map has no worldspawn");
        for (const auto &step : steps)
            world->brushes.push_back(make_box(document.next_id++, step.minimum, step.maximum, "world/steps"));
        if (with_ramps)
            for (auto ramp : ramps)
            {
                ramp.id = document.next_id++;
                world->brushes.push_back(std::move(ramp));
            }
        const double angle = degrees * std::numbers::pi / 180, c = std::cos(angle), s = std::sin(angle);
        for (auto &brush : world->brushes)
            for (auto &face : brush.faces)
                for (auto &p : face.points)
                    p = {p.x * c - p.y * s, p.x * s + p.y * c, p.z};
        CompileOptions options;
        options.plan_lightmap_charts = false;
        CompileMaterial material;
        material.name = "world/steps";
        material.surface_id = step_id;
        options.material_dimensions.push_back(std::move(material));
        const auto scene = compile_scene(document, options);
        std::string error;
        if (!scene.success || !bsp::emit_geometry(scene, image, geometry, error, {}))
            throw std::runtime_error(error.empty() ? "the test stairs did not compile" : error);
    };
    bsp::Container image, plain;
    bsp::GeometryInfo geometry, plain_geometry;
    build(true, image, geometry);
    build(false, plain, plain_geometry);
    const bool same_mesh = geometry.render_vertices == plain_geometry.render_vertices &&
                           image.lumps[0x4f].bytes == plain.lumps[0x4f].bytes;
    namespace c = bsp::collision;
    c::Tree tree;
    std::string why;
    const double floor_normal = spawn_markers::profile().check.min_floor_normal;
    std::size_t ramp = 0, climbed = 0, solid = 0, wrong = 0;
    if (!c::model_tree(bsp::collision_lumps(image), 0, tree, why) ||
        !c::read_triangles(
            tree,
            [&](const c::Triangle &f) {
                const auto mask = c::contents_mask(tree, f.contents_mask);
                const auto row = c::surface_property(tree, f.surface_property);
                const auto at = [&](std::size_t i) { return Vec3{f.points[i][0], f.points[i][1], f.points[i][2]}; };
                wrong += !mask || !row || row->id != step_id || (*mask != 1u && *mask != clip->contents);
                if (mask && *mask == 1u)
                    ++solid;
                else if (mask)
                {
                    ++ramp;
                    climbed += bsp::navigation_climbs(*mask) && bsp::navigation_slope(at(0), at(1), at(2), floor_normal);
                }
            },
            why))
        throw std::runtime_error(why);
    // A box has 12 triangles, a ramp 8 with 2 on its slope.
    t.check(name,
            !off_slope && steep_left_out && same_mesh && !wrong && solid == steps.size() * 12 &&
                ramp == ramps.size() * 8 && climbed == ramps.size() * 2,
            std::to_string(ramp) + " ramp and " + std::to_string(solid) + " step triangles, " +
                std::to_string(climbed) + " to climb, " + std::to_string(wrong) + " wrong, " +
                std::to_string(off_slope) + " steps off the slope" + (same_mesh ? "" : ", the drawn mesh changed") +
                (steep_left_out ? "" : ", a flight too steep to stand on got a ramp"));
}
// A block of terrain whose sides slope down to the floor it stands on: the slopes meet in straight ridges at all 4
// corners, and wherever terrain lies in the floor's plane the floor leaves its place to it.
void check_terrain_on_floor(Checker &t)
{
    constexpr std::uint32_t cells = 8;
    constexpr double spacing = 16, slope = 2; // cells the sides take
    auto block = make_flat_terrain_grid(cells, cells, spacing, "world/block");
    for (auto &v : block.vertices)
    {
        const double x = v.position.x / spacing, y = v.position.y / spacing;
        v.position.z = spacing * std::min({x, y, cells - x, cells - y, slope});
    }
    fit_terrain_grid_diagonals(block);
    std::size_t lying = 0;
    for (const auto &triangle : block.triangles)
        lying += std::all_of(triangle.indices.begin(), triangle.indices.end(),
                             [&](std::uint32_t i) { return block.vertices[i].position.z == 0; });
    t.check("terrain slopes meet in straight ridges", !lying,
            std::to_string(lying) + " triangles lie on the floor at the corners");
    auto patch = make_flat_terrain_grid(cells, cells, spacing, "world/patch");
    const std::vector<Vec3> floor{{-100, -100, 0}, {300, -100, 0}, {300, 300, 0}, {-100, 300, 0}};
    const auto left = [&](bool opaque, bool &cut) {
        std::vector<std::array<Vec3, 3>> rest;
        cut = TerrainCovers({patch}, [&](const std::string &) { return opaque; }).cut(floor, {0, 0, 1}, rest);
        double area = 0;
        for (const auto &r : rest)
            area += cross(r[1] - r[0], r[2] - r[0]).z / 2;
        return area;
    };
    const double side = cells * spacing;
    bool cut = false, see_through = false;
    const double area = left(true, cut);
    left(false, see_through);
    t.check("a floor leaves its place to terrain in its plane",
            cut && !see_through && std::abs(area - (400 * 400 - side * side)) < 0.01,
            std::to_string(area) + " square units of floor left");
}
// A map whose materials and models come from a pack this installation lacks: the build goes on, every object keeps its
// place and its name (so the game shows its missing look), and each missing asset is reported.
void check_missing_pack(Checker &t)
{
    Editor editor;
    const std::string material = "resource/material_of_a_missing_pack", model = "mdl/resource/model_of_a_missing_pack.rmdl";
    const auto box = editor.add_box({0, 0, 0}, {64, 64, 64}, material);
    const auto prop = editor.add_point_entity("prop_dynamic", {128, 0, 0});
    if (!box || !prop || !editor.set_entity_property(prop, "model", model))
        throw std::runtime_error("the test map could not be made");
    MapDocumentAssetIsolation out;
    std::string error;
    const std::vector<Package> none;
    const bool built = isolate_document_assets(editor.document(), "mp_missing_pack", none, out, error);
    t.check("a missing map pack does not stop the build", built, error);
    if (!built)
        return;
    const auto reported = [&](const std::string &name) {
        return std::any_of(out.warnings.begin(), out.warnings.end(),
                           [&](const std::string &w) { return w.find(name) != w.npos; });
    };
    bool face = false, placed = false;
    for (const auto &e : out.runtime_document.entities)
    {
        placed |= e.id == prop && e.property("model") == model;
        for (const auto &b : e.brushes)
            if (b.id == box)
                face = !b.faces.empty() && std::all_of(b.faces.begin(), b.faces.end(),
                                                       [&](const Face &f) { return f.material == material; });
    }
    t.check("a missing material keeps its place and is reported", face && reported(material), material);
    t.check("a missing model keeps its place and is reported", placed && reported(model), model);
}
} // namespace

int run_map_reference_self_test(const std::string &save_path)
{
    const rsr::LoadSampler sampler; // RUT_LOADTIME_SAMPLE=<file>
    PartClock clock;
    Checker t;
    try
    {
        {
            std::string why;
            try
            {
                test_map_face_smoothing();
            }
            catch (const std::exception &e)
            {
                why = e.what();
            }
            t.check("curves shade smoothly", why.empty(), why);
#ifndef RUT_RELEASE // release builds leave tests/ out
            why.clear();
            try
            {
                test_map_baked_contacts();
            }
            catch (const std::exception &e)
            {
                why = e.what();
            }
            t.check("baked light is continuous at contacts", why.empty(), why);
#endif
        }
        try
        {
            check_surface_collision(t);
        }
        catch (const std::exception &e)
        {
            t.check("different surface types keep different collision properties", false, e.what());
        }
        try
        {
            check_stair_ramp(t);
        }
        catch (const std::exception &e)
        {
            t.check("stairs have an invisible ramp for players and NPCs", false, e.what());
        }
        {
            std::string why;
            try
            {
                test_model_parts();
                test_reference_props();
            }
            catch (const std::exception &e)
            {
                why = e.what();
            }
            t.check("modular parts meet and crates rest on each other", why.empty(), why);
        }
        check_terrain_on_floor(t);
        try
        {
            check_missing_pack(t);
        }
        catch (const std::exception &e)
        {
            t.check("a missing map pack does not stop the build", false, e.what());
        }
        map_scripts::test_map_scripts();
        t.check("map scripts", true, "");
    }
    catch (const std::exception &e)
    {
        t.check("map scripts", false, e.what());
    }
    try
    {
        test_map_requirements();
        test_scene_models();
        t.check("map requirements", true, "");
    }
    catch (const std::exception &e)
    {
        t.check("map requirements", false, e.what());
    }
    try
    {
        animated::test_animated_props();
        t.check("animated props", true, "");
    }
    catch (const std::exception &e)
    {
        t.check("animated props", false, e.what());
    }
    try
    {
        test_map_places();
        t.check("named places", true, "");
    }
    catch (const std::exception &e)
    {
        t.check("named places", false, e.what());
    }
    try
    {
        test_script_model_names();
        test_static_prop_rui();
        t.check("script model names and static prop RUI", true, "");
    }
    catch (const std::exception &e)
    {
        t.check("script model names and static prop RUI", false, e.what());
    }
    try
    {
        test_map_cubemap_vtf();
        t.check("cubemap texture writer", true, "");
    }
    catch (const std::exception &e)
    {
        t.check("cubemap texture writer", false, e.what());
    }
#ifndef RUT_RELEASE // release builds leave tests/ out
    try
    {
        test_map_property_sheet();
        t.check("properties show every key once", true, "");
    }
    catch (const std::exception &e)
    {
        t.check("properties show every key once", false, e.what());
    }
    try
    {
        entity_previews::test_entity_previews();
        t.check("entity previews from keys", true, "");
    }
    catch (const std::exception &e)
    {
        t.check("entity previews from keys", false, e.what());
    }
    try
    {
        bsp::test_map_lighting_volumes();
        t.check("reflection and probe volumes", true, "");
    }
    catch (const std::exception &e)
    {
        t.check("reflection and probe volumes", false, e.what());
    }
    try
    {
        test_map_cubemap_projection();
        t.check("cubemap projection boxes", true, "");
    }
    catch (const std::exception &e)
    {
        t.check("cubemap projection boxes", false, e.what());
    }
#endif
    try
    {
        test_map_brush_shape_edit();
        t.check("extrude, inset and bevel", true, "");
    }
    catch (const std::exception &e)
    {
        t.check("extrude, inset and bevel", false, e.what());
    }
    clock.part("module checks");
    // Every harvested assembly must place into a new document.
    for (const auto &a : assemblies::all())
    {
        Editor scratch;
        std::string message;
        const bool ok = spawn_presets::place_assembly(scratch, a, {}, 0, 0, message);
        t.check("place assembly " + a.classname + " " + a.script_name, ok, message);
    }
    Editor editor;
    ReferenceMapReport report;
    std::string error;
    if (!author_reference_map(editor, report, error))
    {
        t.check("author reference map", false, error);
        return 1;
    }
    while (reference_map_pending())
    {
        reference_map_poll(editor);
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    clock.part("author reference map");
    report = last_reference_map_report();
    for (const auto &item : report.items)
        t.check("author " + item.name, item.ok, item.reason);
    // A silent event is a valid name, so only decoding it shows that the placed audio can be heard.
    {
        const auto catalog = index_game_audio_events();
        AudioEventProbe probe(catalog);
        for (const auto &e : editor.document().entities)
            if (const auto *spec = find_audio_entity(e.property("classname")))
                for (const auto &key : spec->event_keys)
                    if (const auto event = e.property(key); !event.empty())
                    {
                        std::string why;
                        const auto sound = probe.sound(event, &why);
                        // A source this build cannot decode says nothing about the map, so only a silent or
                        // absent event fails.
                        t.check("audible event on " + e.property("classname") + " " + std::to_string(e.id),
                                sound != EventSound::Silent && sound != EventSound::Missing,
                                event + (sound == EventSound::Silent ? " plays only silence" : why.empty() ? "" : ": " + why));
                    }
    }

    // Sections: every object the document holds was booked to a known section (or the ground between them) and carries
    // a developer note; no 2 sections share ground.
    {
        const Document &doc = editor.document();
        std::map<ObjectId, const ReferenceMapReport::Object *> booked;
        for (const auto &o : report.objects)
            booked[o.id] = &o;
        std::set<std::string> ids;
        for (const auto &section : report.sections)
            ids.insert(section.id);
        std::set<ObjectId> noted;
        for (const auto &a : doc.annotations)
            if (!a.text.empty())
                noted.insert(a.target);
        std::set<std::string> noted_items; // a repeated static prop shares the note of its item
        for (const auto &o : report.objects)
            if (noted.count(o.id))
                noted_items.insert(o.section + "\n" + o.item);
        std::map<std::string, std::size_t> filled;
        std::size_t objects = 0, loose = 0, bare = 0;
        const auto look = [&](ObjectId id, const std::string &what) {
            ++objects;
            const auto at = booked.find(id);
            const bool ground = at != booked.end() && at->second->section.empty() && !at->second->item.empty();
            if (at == booked.end() || (!ground && !ids.count(at->second->section)))
                ++loose, t.check("section of " + what + " " + std::to_string(id), false, "belongs to no section");
            else
                ++filled[at->second->section];
            const bool shared = what == "prop_static" && at != booked.end() &&
                                noted_items.count(at->second->section + "\n" + at->second->item);
            if (!noted.count(id) && !shared)
                ++bare, t.check("developer note on " + what + " " + std::to_string(id), false,
                                at == booked.end() ? "no note" : "no note (" + at->second->item + ")");
        };
        for (const auto &e : doc.entities)
        {
            if (const auto cls = e.property("classname"); cls != "worldspawn")
                look(e.id, cls);
            for (const auto &b : e.brushes)
                look(b.id, "brush");
        }
        for (const auto &x : doc.terrains)
            look(x.id, "terrain");
        t.check("every object has 1 section", objects && !loose, std::to_string(objects) + " objects");
        t.check("every object has a developer note", objects && !bare, std::to_string(doc.annotations.size()) + " notes");
        std::set<std::string> used; // sections that hold more than their own sign, floor and walls
        for (const auto &o : report.objects)
            if (!o.item.starts_with("sign: ") && !o.item.starts_with("floor: ") &&
                !o.item.starts_with("divider: ") && !o.item.starts_with("enclosure: "))
                used.insert(o.section);
        for (const auto &section : report.sections)
            t.check("section " + section.title + " has content", used.count(section.id) > 0,
                    std::to_string(filled[section.id]) + " objects");
        for (std::size_t a = 0; a < report.sections.size(); ++a)
            for (std::size_t b = a + 1; b < report.sections.size(); ++b)
            {
                const auto &x = report.sections[a], &y = report.sections[b];
                if (x.minimum.x < y.maximum.x && y.minimum.x < x.maximum.x && x.minimum.y < y.maximum.y &&
                    y.minimum.y < x.maximum.y)
                    t.check("sections do not overlap", false, x.title + " and " + y.title);
            }
    }
    // Every item shows something, and its in-game label stands at what it shows. Only the points of the NPC catalog are
    // known to be invisible; an item made of nothing else is a label with empty floor under it.
    {
        const Document &doc = editor.document();
        std::map<ObjectId, const Entity *> entities;
        for (const auto &e : doc.entities)
            entities[e.id] = &e;
        std::map<std::string, bool> visible;
        for (const auto &o : report.objects)
            if (!o.item.empty() && !o.item.starts_with("sign: "))
            {
                const auto e = entities.find(o.id);
                visible[o.item] |= e == entities.end() || !npc_point_invisible(*e->second);
            }
        std::size_t empty = 0, astray = 0;
        for (const auto &[item, shows] : visible)
            if (!shows)
                ++empty, t.check("item " + item + " shows something", false, "all its objects are invisible in the game");
        std::set<std::string> placed;
        for (const auto &i : report.items)
            if (i.ok)
                placed.insert(i.name);
        for (const auto &sign : report.signs)
        {
            if (!placed.contains(sign.item))
                continue;
            ReferenceContent content;
            const auto e = entities.find(sign.id);
            if (sign.alone)
            {
                if (e == entities.end() || e->second->origin().x < sign.ground_low.x ||
                    e->second->origin().x > sign.ground_high.x || e->second->origin().y < sign.ground_low.y - sign.readable ||
                    e->second->origin().y > sign.ground_high.y)
                    ++astray, t.check("label of " + sign.item, false, "does not stand at the ground of its item");
                continue;
            }
            if (e == entities.end() || !reference_content(doc, report, sign.item, content))
            {
                ++empty, t.check("label of " + sign.item, false, "nothing of the item is in the map");
                continue;
            }
            const auto at = e->second->origin();
            // Within reading distance of what it is about, wherever around it there was room.
            const double left = std::max(content.low.x, sign.ground_low.x), right = std::min(content.high.x, sign.ground_high.x);
            const double reach = sign.readable + sign.width;
            if (at.x < left - reach || at.x > right + reach || at.y < content.low.y - reach || at.y > content.high.y + reach)
                ++astray, t.check("label of " + sign.item, false,
                               "stands at " + std::to_string(int(at.x)) + " " + std::to_string(int(at.y)) +
                                   ", its content starts at " + std::to_string(int(left)) + " " +
                                   std::to_string(int(content.low.y)));
        }
        t.check("every item shows something", !visible.empty() && !empty, std::to_string(visible.size()) + " items");
        t.check("every label stands at its content", !report.signs.empty() && !astray,
                std::to_string(report.signs.size()) + " labels");
        const auto floating = reference_floating_models(doc, report);
        for (const auto &fault : floating)
            t.check("RUI model on the floor", false, fault);
        t.check("every RUI model stands on the floor", !report.models.empty() && floating.empty(),
                std::to_string(floating.size()) + " float");
        const auto faults = reference_sign_faults(doc, report);
        for (const auto &fault : faults)
            t.check("label clear of the map", false, fault);
        t.check("every label is clear of the map", !report.models.empty() && faults.empty(),
                std::to_string(faults.size()) + " cut off, buried or covered, " + std::to_string(report.models.size()) +
                    " models measured");
    }
    // Surfaces fill opaque: no blending, no depth bias, no cutout. Water is the only see-through fill.
    for (const auto &r : report.surfaces)
        t.check("surface " + r.kind + " fills opaque", r.opaque || r.fluid,
                r.material + (r.own_type ? "" : " (related type " + r.surface_prop + " stands in)"));
    {
        std::vector<std::string> faults;
        check_reference_exhibits(editor.document(), faults);
        for (const auto &f : faults)
            t.check("exhibit", false, f);
        t.check("exhibit checks", faults.empty(), std::to_string(faults.size()) + " faults");
    }

    // Surface census: the scan, the shared reader and material-report must give each resolved material the same
    // surface type (one reader, material_surface_props).
    {
        std::map<std::filesystem::path, std::vector<const ReferenceMapReport::ResolvedSurface *>> by_package;
        for (const auto &r : report.surfaces)
            by_package[r.package].push_back(&r);
        for (const auto &[path, list] : by_package)
        {
            try
            {
                const auto pkg = open_rpak_metadata(path);
                const auto census = material_report(pkg);
                for (const auto *r : list)
                {
                    auto a = std::find_if(pkg.assets.begin(), pkg.assets.end(),
                                          [&](const Asset &x) { return x.type == "matl" && x.name == r->material; });
                    const std::string read = a == pkg.assets.end() ? std::string{} : material_surface_props(pkg, *a).primary;
                    const std::string row = "\"name\":\"" + r->material + "\"";
                    const auto at = census.find(row);
                    const auto end = at == census.npos ? census.npos : census.find('}', at);
                    const bool listed = at != census.npos &&
                                        census.substr(at, end - at).find("\"surfaceProp\":\"" + read + "\"") != census.npos;
                    t.check("surface census " + r->kind,
                            !read.empty() && rsr::lower(read) == r->surface_prop && listed,
                            r->material + ": scan " + r->surface_prop + ", reader " + read +
                                (listed ? ", material-report agrees" : ", material-report differs"));
                }
            }
            catch (const std::exception &e)
            {
                t.check("surface census " + path_text(path.filename()), false, e.what());
            }
        }
        for (const auto &r : report.surfaces)
            if (!r.map.empty())
            {
                const auto stem = rsr::lower(path_text(r.package.stem()));
                t.check("surface " + r.kind + " from map " + r.map,
                        stem == r.map || (stem.starts_with(r.map) && stem[r.map.size()] == '('),
                        r.material + " in " + path_text(r.package.filename()));
            }
        t.check("surface census covers the resolved surfaces", !report.surfaces.empty(),
                std::to_string(report.surfaces.size()) + " surfaces");
    }

    clock.part("checks of the reference map");
    // Project round trip: serialize, parse, re-serialize must be byte-identical.
    const Document &source = editor.document();
    std::string saved, resaved;
    Document loaded;
    bool round = serialize_project(source, saved, error) && parse_project(saved, loaded, error) &&
                 serialize_project(loaded, resaved, error);
    t.check("project save/load round trip", round && saved == resaved,
            round ? (saved == resaved ? "" : "re-serialized project differs") : error);
    if (!round)
        return 1;
    if (!save_path.empty())
    {
        std::ofstream f(fs::path(save_path), std::ios::binary);
        f << saved;
        t.check("saved authored map " + save_path, bool(f), f ? "" : "cannot write the file");
    }

    // A work folder of this run alone: the bake reads files back from it while other runs may be going. What a failed
    // run keeps is removed by a later run.
    const auto work = new_scratch_folder("rut-reference-self-test");
    std::error_code ec;

    bsp::CandidateJobOptions options;
    auto providers = std::make_shared<const std::vector<Package>>(
        load_particle_provider_packages(std::span<const fs::path>{}));
    options.particle_precache = make_candidate_particle_precache_callback(providers);
    options.asset_isolation = make_candidate_asset_isolation_callback(providers);
    BakedLightingOptions lighting;
    auto cube_points = map_cubemap_markers(loaded);
    if (!cube_points.empty())
    {
        std::vector<std::uint8_t> rows;
        bool ok = map_cubemap_samples(cube_points, rows, error);
        if (ok)
        {
            lighting.cube_samples = work / "cubemap-samples.bin";
            std::ofstream f(lighting.cube_samples, std::ios::binary);
            f.write(reinterpret_cast<const char *>(rows.data()), std::streamsize(rows.size()));
            ok = bool(f);
            if (!ok)
                error = "cannot write cubemap samples";
            options.runtime_cubemap_samples = rows;
        }
        // The samples index the frames of the map cubemap texture. A build from ReBuild renders them in the editor
        // viewport; here a grey RGBA16F cube array of the same count goes through the same encoder and job path.
        if (ok)
        {
            constexpr std::uint32_t size = 16, mips = 5;
            std::vector<std::uint8_t> dds(148);
            const auto put32 = [&](std::size_t at, std::uint32_t value) {
                for (unsigned i = 0; i < 4; ++i)
                    dds[at + i] = std::uint8_t(value >> (i * 8));
            };
            put32(0, 0x20534444);
            put32(12, size);
            put32(16, size);
            put32(28, mips);
            put32(84, 0x30315844);
            put32(128, 10); // DXGI_FORMAT_R16G16B16A16_FLOAT
            put32(132, 3);  // TEXTURE2D
            put32(136, 4);  // TEXTURECUBE
            put32(140, std::uint32_t(cube_points.size()));
            std::size_t texels = 0;
            for (std::uint32_t mip = 0; mip < mips; ++mip)
                texels += std::size_t(size >> mip) * (size >> mip);
            for (std::size_t n = 0; n < texels * 6 * cube_points.size(); ++n)
                for (const unsigned half : {0x3800u, 0x3800u, 0x3800u, 0x3c00u}) // 0.5 grey, alpha 1
                {
                    dds.push_back(std::uint8_t(half));
                    dds.push_back(std::uint8_t(half >> 8));
                }
            ok = map_cubemap_vtf_from_dds(dds, 0, options.runtime_cubemap_vtf, error);
            options.runtime_cubemap_bake_ambient = ok;
        }
        t.check("cubemap samples generated", ok, ok ? std::to_string(cube_points.size()) + " markers" : error);
    }
    options.baked_lighting = make_candidate_baked_lighting_callback(lighting);
    // The NavMesh and AI graph a build from ReBuild bakes for the same map.
    NavMeshOptions navigation;
    bool navmesh = false, graph = false;
    const bool navigation_read = select_ai_navigation(loaded, navigation, navmesh, graph, error);
    t.check("navigation settings", navigation_read, navigation_read ? "" : error);
    if (navigation_read && graph)
        options.ai_graph = bsp::make_candidate_ai_graph_callback();
    if (navigation_read && navmesh)
        options.navmesh = make_candidate_navmesh_callback(navigation);

    options.on_stage = [](std::size_t, const char *name) {
        std::cout << "memory at the start of " << name << memory_text() << std::endl;
        rsr::alloc_trace_report(name); // who holds it, when RUT_ALLOC_TRACE names a file
    };
    clock.part("project round trip and build setup");
    bsp::CandidateJobResult result;
    const auto out_dir = work / "candidate";
    const bool compiled = bsp::compile_candidate(loaded, out_dir, "mp_rut_reference", result, error, options);
    t.check("compile candidate (Baked lighting)", compiled && result.published,
            compiled ? "" : result.stage + ": " + error);
    clock.part("compile candidate");
    for (const auto &[name, ms] : result.stage_timings)
        std::cout << "timing   " << name << ": " << std::llround(ms) << " ms\n";
    for (const auto &[name, ms] : result.concurrent_stage_timings)
        std::cout << "timing   concurrent " << name << ": " << std::llround(ms) << " ms\n";
    std::cout << "timing   staging write: " << std::llround(result.staging_write_ms) << " ms" << std::endl;
    for (const auto &[stage, phases] : result.stage_phases)
    {
        std::cout << "timing   " << stage << " parts:\n";
        print_phases(phases, 4);
    }
    std::cout << std::flush;
    if (!compiled)
    {
        std::cout << "work dir kept until a later run: " << path_text(work) << '\n';
        return 1;
    }

    // Lumps.
    fs::path bsp_path;
    for (const auto &f : result.files)
        if (lower(path_text(fs::path(f.name).extension())) == ".bsp")
            bsp_path = result.output_dir / f.name;
    bsp::Container image;
    bool parsed = !bsp_path.empty() && bsp::parse_container(read_file(bsp_path), image, error);
    t.check("compiled bsp parses", parsed, parsed ? path_text(bsp_path.filename()) : (bsp_path.empty() ? "no .bsp in output" : error));
    if (parsed)
    {
        const auto lights = image.lumps[lump_world_lights].bytes.size();
        t.check("lump 0x36 world lights non-empty", lights > 0, std::to_string(lights) + " bytes");
        // Engine page tables: more pages than they hold overwrite render state and crash the game on map load.
        const auto lightmap_pages = image.lumps[0x53].bytes.size() / 8;
        t.check("lump 0x53 lightmap pages fit the engine page tables",
                lightmap_pages > 0 && lightmap_pages <= lightmap_format().max_pages,
                std::to_string(lightmap_pages) + " pages, engine holds " + std::to_string(lightmap_format().max_pages));
        if (!cube_points.empty())
        {
            const auto cubes = image.lumps[lump_cubemap_samples].bytes.size();
            t.check("lump 0x2A cubemap samples non-empty", cubes > 0, std::to_string(cubes) + " bytes");
            // The game reads samples and texture together: the staged VTF holds 1 cube per sample and a finite
            // capture ambient for each, taken from the baked light probes.
            const auto route = "mod/" + map_cubemap_vtf_route("mp_rut_reference");
            MapCubemapVtfInfo info;
            std::string why = "not staged";
            bool good = false;
            if (std::any_of(result.files.begin(), result.files.end(), [&](const auto &f) { return f.name == route; }))
            {
                const auto vtf = read_file(result.output_dir / route);
                good = map_cubemap_vtf_inspect(vtf, info, why) && info.frames == cubes / 16;
                for (unsigned cube = 0; good && cube < info.frames; ++cube)
                {
                    float ambient;
                    std::memcpy(&ambient, vtf.data() + info.ambient_offset + cube * 4, 4);
                    good = std::isfinite(ambient) && ambient > 0;
                }
                if (!good && why.empty())
                    why = std::to_string(info.frames) + " cubes for " + std::to_string(cubes / 16) + " samples";
            }
            t.check("cubemap VTF matches lump 0x2A", good, good ? std::to_string(info.frames) + " cubes" : why);
        }
    }
    // Every brush entity is a model of its own with something to draw.
    if (parsed)
    {
        const auto &models = image.lumps[0x0e].bytes;
        const auto rows = bsp::leading_model_rows(models);
        const auto wanted = std::size_t(
            std::count_if(loaded.entities.begin(), loaded.entities.end(), bsp::is_brush_model_entity));
        std::size_t drawn = 0;
        for (std::size_t row = 1; row < rows; ++row)
        {
            std::uint32_t meshes;
            std::memcpy(&meshes, models.data() + row * 64 + 0x1c, 4);
            drawn += meshes != 0;
        }
        t.check("brush entity models", rows == wanted + 1 && drawn == wanted,
                std::to_string(drawn) + " drawn models for " + std::to_string(wanted) + " brush entities");
    }
    // A prop with a fade distance the engine cannot blend with is in the map but never drawn.
    if (parsed)
    {
        bsp::StaticPropDictionary props;
        std::string why;
        const bool read = bsp::validate_static_prop_dictionary(image.lumps[0x23].bytes, props, why);
        const auto unseen = std::count_if(props.instances.begin(), props.instances.end(),
                                          [](const auto &p) { return !bsp::static_prop_fade_draws(p.fade); });
        t.check("static prop fade distances draw", read && !unseen,
                read ? std::to_string(unseen) + " of " + std::to_string(props.instances.size()) + " never drawn" : why);
    }
    // Every surface type the map places is walked on as that type: the compiled collision holds its id.
    if (parsed)
        try
        {
            const auto types = game_surface_types();
            t.check("game surface type list", !types.empty(), std::to_string(types.size()) + " types");
            std::map<std::uint8_t, std::size_t> triangles;
            for (const auto &s : collided_surfaces(image))
                ++triangles[s.id];
            std::set<std::string> placed;
            for (const auto &r : report.surfaces)
                if (!r.fluid) // water volumes collide as the water type by format
                    placed.insert(r.surface_prop);
            for (const auto &type : placed)
            {
                const auto id = surface_type_id(types, type);
                const auto found = id ? triangles.find(*id) : triangles.end();
                t.check("collision surface type " + type, found != triangles.end(),
                        !id ? "not in the game's list"
                            : "id " + std::to_string(*id) + ", " +
                                  std::to_string(found == triangles.end() ? 0 : found->second) + " triangles");
            }
            auto matched = image;
            bsp::match_surface_flags(matched);
            t.check("collision surface flags match the textures",
                    matched.lumps[0x11].bytes == image.lumps[0x11].bytes, "");
        }
        catch (const std::exception &e)
        {
            t.check("collision surface types", false, e.what());
        }
    // Every surface the compiled map draws resolves to a material in the packages shipped with it, and that material
    // draws by itself (a pass of another material resolves too, but the game shows nothing for it).
    if (parsed)
    {
        std::vector<Package> shipped;
        for (const auto &f : result.files)
            if (lower(path_text(fs::path(f.name).extension())) == ".rpak")
                try
                {
                    shipped.push_back(open_rpak_metadata(result.output_dir / f.name));
                }
                catch (const std::exception &e)
                {
                    t.check("map package " + f.name + " opens", false, e.what());
                }
        const auto index = loaded_guid_index(shipped);
        const auto &rows = image.lumps[0x02].bytes, &names = image.lumps[0x0f].bytes;
        std::size_t drawn = 0, faults = 0;
        const auto fault = [&](const std::string &name, const std::string &why) {
            ++faults;
            t.check("surface material " + name, false, why);
        };
        // What no package of the chosen game holds cannot be in the map either. It is named, and is no fault of the map.
        std::string lookup_error;
        const auto installed = installed_asset_index(&lookup_error);
        const auto game_has = [&](std::uint64_t guid) {
            return !installed || !ReferencePackages::shared()->holders(*installed, guid).empty();
        };
        std::set<std::string> absent;
        for (std::size_t at = 0; at + 16 <= rows.size(); at += 16)
        {
            std::uint32_t name_at;
            std::memcpy(&name_at, rows.data() + at, 4);
            std::string name;
            for (std::size_t i = name_at; i < names.size() && names[i]; ++i)
                name += char(names[i]);
            if (world_material_editor_only(name))
                continue;
            ++drawn;
            WorldMaterialBindingPlan plan;
            std::string why;
            if (!plan_world_material_bindings(std::vector<std::string>{name}, plan, why))
            {
                fault(name, why);
                continue;
            }
            const auto refs = index->find(plan.requirements[0].guid);
            const auto chosen = canonical_provider(shipped, refs);
            if (chosen == SIZE_MAX && path_text(fs::path(name).generic_wstring()) == reference_absent_material())
            {
                absent.insert("a texture method's panel");
                continue;
            }
            if (chosen == SIZE_MAX)
            {
                fault(name, plan.requirements[0].asset_path + " is in no package of the map");
                continue;
            }
            const auto &package = shipped[refs[chosen].first];
            const auto &asset = package.assets[refs[chosen].second];
            try
            {
                if (asset.type != "matl")
                    fault(name, "resolves to a " + asset.type + " asset");
                else if (const auto info = material_preview_info(shipped, package, asset); info.render_states.empty())
                    fault(name, "has no render state");
                else if (!material_draws_alone(info))
                    fault(name, "is only the colour pass of another material, so the game does not show it");
            }
            catch (const std::exception &e)
            {
                fault(name, e.what());
            }
        }
        // Models: the engine finds each material by row name plus the family byte of the Studio header.
        std::size_t model_rows = 0, model_faults = 0;
        for (const auto &package : shipped)
            for (const auto &asset : package.assets)
            {
                if (asset.type != "mdl_")
                    continue;
                std::string why;
                try
                {
                    const auto studio = native_model_studio_bytes(package, asset);
                    const View sv{studio};
                    const auto &families = material_shader_families();
                    const std::uint64_t types = sv.u32(204), count = sv.u32(208), start = sv.u32(212);
                    for (std::uint64_t j = 0; j < count; ++j)
                    {
                        ++model_rows;
                        const auto row = start + j * 12;
                        const auto type = sv.u8(types + j);
                        const auto family = std::find_if(families.begin(), families.end(),
                                                         [&](const auto &x) { return x.native_type == type; });
                        const auto name = sv.cstring(row + sv.u32(row), studio.size() - row - sv.u32(row));
                        const auto suffix = family == families.end() ? std::string{} : "_" + std::string(family->code);
                        const auto wanted = string_to_guid("material/" + name +
                                                           (name.ends_with(suffix) ? std::string{} : suffix) + ".rpak");
                        const auto linked = sv.u64(row + 4);
                        if (family != families.end() && wanted == linked && !index->find(wanted).empty())
                            continue;
                        if (!game_has(wanted) && !game_has(linked))
                            absent.insert(asset.name + ": " + name);
                        else
                            why = "material " + name + suffix + " is not the one the model links";
                    }
                }
                catch (const std::exception &e)
                {
                    why = e.what();
                }
                if (!why.empty())
                    ++model_faults, t.check("model materials " + asset.name, false, why);
            }
        std::string absent_list;
        for (const auto &one : absent)
            absent_list += (absent_list.empty() ? "" : ", ") + one;
        if (!absent.empty())
            t.check("materials the chosen game does not have", true, absent_list);
        t.check("model materials resolve by name and family", !model_faults,
                std::to_string(model_rows) + " materials, " + std::to_string(model_faults) + " faults");
        t.check("surface materials resolve and draw", drawn > 0 && !faults,
                std::to_string(drawn) + " materials, " + std::to_string(faults) + " faults, " +
                    std::to_string(shipped.size()) + " packages");
    }
    // On-demand spawners are written the way the game's map loader reads them.
    {
        std::string entities(image.lumps[0].bytes.begin(), image.lumps[0].bytes.end());
        for (const auto &f : result.files)
            if (lower(path_text(fs::path(f.name).extension())) == ".ent")
            {
                const auto bytes = read_file(result.output_dir / f.name);
                entities.append(bytes.begin(), bytes.end());
            }
        std::size_t wanted = 0, found = 0;
        for (const auto &e : loaded.entities)
        {
            if (!entity_output::authored_spawner(e))
                continue;
            ++wanted;
            const auto head = "{\n\"classname\" \"" + e.property("spawnclass") + "\"\n\"spawner\" \"1\"\n\"script_name\" \"" +
                              entity_output::spawner_lookup(e) + "\"\n";
            found += entities.find(head) != std::string::npos;
        }
        t.check("spawners compiled in the game's format",
                found == wanted && entities.find("\"classname\" \"spawner\"") == std::string::npos,
                std::to_string(found) + " of " + std::to_string(wanted));
    }
    // Every emitted VScript (level script, companions, particle init) passes the game-free structure check.
    for (const auto &f : result.files)
        if (const auto ext = lower(path_text(fs::path(f.name).extension())); ext == ".nut" || ext == ".gnut")
        {
            const auto bytes = read_file(result.output_dir / f.name);
            const auto found = rewire::check_structure(
                std::string(reinterpret_cast<const char *>(bytes.data()), bytes.size()), f.name);
            t.check("script structure " + f.name, found.empty(),
                    found.empty() ? "" : "line " + std::to_string(found.front().line) + " " + found.front().vm + ": " +
                                             found.front().message);
        }
    t.check("baked lighting", result.baked_lighting && result.lighting_samples > 0,
            std::to_string(result.lighting_samples) + " samples");

    // Entities: every authored classname must come back from the compiled BSP and .ent sidecars.
    Document compiled_doc;
    BspImportReport import;
    bool reloaded = parsed && load_apex_s3_bsp(bsp_path, compiled_doc, import, error);
    t.check("compiled map reloads", reloaded, reloaded ? std::to_string(import.entities) + " entities" : error);
    if (reloaded)
    {
        // Expected: the entities the compiler keeps after its own water step (collect_water_volumes turns water
        // volumes into water meshes, checked below), not editor classes it consumes into geometry.
        WaterDocumentInput water;
        std::vector<std::pair<ObjectId, std::string>> water_findings;
        std::string water_error;
        const Document &kept = collect_water_volumes(loaded, water, water_error, &water_findings)
                                   ? water.solid_document
                                   : loaded;
        // A spawner comes back as the class it spawns, the way the game's map format stores it.
        Document expected = kept;
        for (auto &e : expected.entities)
            if (entity_output::authored_spawner(e) && !e.property("spawnclass").empty())
                e = entity_output::native_spawner(e);
        // The compiler's own record of entities it had to store under another class.
        for (auto &e : expected.entities)
            if (const auto it = result.reclassed.find(e.id); it != result.reclassed.end())
                e.set_property("classname", it->second);
        // An unnamed label comes back in the map's client script instead: 1 line per label, at its place.
        std::size_t labels = 0, shown = 0;
        std::string scripts;
        for (const auto &f : result.files)
            if (lower(path_text(fs::path(f.name).extension())) == ".gnut")
            {
                const auto bytes = read_file(result.output_dir / f.name);
                scripts.append(reinterpret_cast<const char *>(bytes.data()), bytes.size());
            }
        std::erase_if(expected.entities, [&](const Entity &e) {
            if (!entity_output::script_label_only(e))
                return false;
            ++labels;
            shown += scripts.find(map_scripts::label_start(e)) != std::string::npos;
            return true;
        });
        t.check("labels in the client script", shown == labels, std::to_string(shown) + "/" + std::to_string(labels));
        // A trigger whose shape no entity file can hold is created by the map's server script.
        Document scripted;
        std::erase_if(expected.entities, [&](const Entity &e) {
            if (!result.scripted.contains(e.id))
                return false;
            scripted.entities.push_back(e);
            return true;
        });
        for (const auto &[cls, n] : classnames(scripted))
        {
            // The block of a map trigger; other shipped scripts create the same classes.
            const auto creates = "()\n{\n    entity trigger = CreateEntity( \"" + cls + "\" )";
            std::size_t have = 0;
            for (auto at = scripts.find(creates); at != std::string::npos; at = scripts.find(creates, at + 1))
                ++have;
            t.check("entity in the server script " + cls, have >= n, std::to_string(have) + "/" + std::to_string(n));
        }
        auto want = classnames(expected), got = classnames(compiled_doc);
        for (const auto &[cls, n] : want)
        {
            // Bake inputs never reach the entity list; the NavMesh and AI graph checks below cover them.
            if (entity_io::partition_profile().compile_only(cls))
                continue;
            auto it = got.find(cls);
            std::size_t have = it == got.end() ? 0 : it->second;
            t.check("entity " + cls, have >= n, std::to_string(have) + "/" + std::to_string(n));
        }
    }

    // Per-system compile results, each tied to the authoring item it covers.
    if (authored(report, "water volume"))
        t.check("water mesh render-ready", result.water_volumes > 0 && result.water_render_ready &&
                                               result.water_collision_ready && result.water_spatial_ready,
                std::to_string(result.water_volumes) + " volumes");
    if (const auto placed = collect_placed_effects(loaded).items; std::any_of(
            placed.begin(), placed.end(), [](const auto &x) { return x.kind == PlacedEffect::Kind::particle; }))
        t.check("particle precache", result.particle_effects > 0 && result.particle_precache_ready,
                std::to_string(result.particle_effects) + " effects");
    if (options.navmesh)
        t.check("navmesh", result.navmesh_hulls > 0 && result.navmesh_polygons > 0,
                std::to_string(result.navmesh_hulls) + " hulls, " + std::to_string(result.navmesh_polygons) +
                    " polygons");
    if (options.ai_graph)
        t.check("AI graph", result.ai_graph_ready && result.ai_graph_nodes > 0,
                std::to_string(result.ai_graph_nodes) + " nodes, " + std::to_string(result.ai_graph_links) +
                    " links, " + std::to_string(result.ai_graph_traverses) + " traverses, " +
                    std::to_string(result.ai_graph_hints) + " hints");
    if (authored(report, "static prop"))
        t.check("static props", result.static_prop_instances > 0,
                std::to_string(result.static_prop_instances) + " instances");
    if (authored(report, "decals"))
        t.check("decals", result.decal_meshes > 0 && result.decal_render_ready,
                std::to_string(result.decal_meshes) + " meshes");
    if (authored(report, "static prop") || authored(report, "dynamic prop") || authored(report, "physics prop"))
        t.check("isolated assets", result.isolated_assets > 0, std::to_string(result.isolated_assets) + " assets");
    for (const auto &w : result.warnings)
        std::cout << "warning " << w << '\n';

    clock.part("compiled map checks");
    // The packaged mod: the game reads the map cubemap and every cloud mask by name from the map VPK. A map VPK without
    // them renders in the engine's error texture (magenta sun light).
    if (parsed)
    {
        MapModPackageOptions package;
        package.candidate_directory = result.output_dir;
        package.destination_parent = work / "mods";
        package.mod_folder = "mp_rut_reference_mod";
        package.map_name = "mp_rut_reference";
        package.map_version = "1.0.0";
        package.archive_map = true;
        fs::create_directories(package.destination_parent, ec);
        MapModPackageResult packaged;
        std::string why;
        const bool made = package_map_mod(package, packaged, why);
        t.check("package map mod", made, made ? "" : why);
        if (made)
        {
            std::string entities(image.lumps[0].bytes.begin(), image.lumps[0].bytes.end());
            for (const auto &f : result.files)
                if (lower(path_text(fs::path(f.name).extension())) == ".ent")
                {
                    const auto bytes = read_file(result.output_dir / f.name);
                    entities.append(bytes.begin(), bytes.end());
                }
            std::set<std::string> masks;
            const std::string key = "\"cloudmask\" \"";
            for (auto at = entities.find(key); at != entities.npos; at = entities.find(key, at + 1))
            {
                const auto from = at + key.size();
                auto name = lower(entities.substr(from, entities.find('"', from) - from));
                std::replace(name.begin(), name.end(), '\\', '/');
                if (!name.empty())
                    masks.insert("materials/" + name + ".vtf");
            }
            // The sky of the reference map comes from a retail map; its cloud mask key must survive the compile.
            std::size_t authored_masks = 0;
            for (const auto &e : loaded.entities)
                authored_masks += e.property("classname") == "light_environment" && !e.property("cloudmask").empty();
            t.check("cloud mask keys compiled", !authored_masks || !masks.empty(),
                    std::to_string(masks.size()) + " cloud masks");
            // The same mod with its files in RPAKs, for games with the RPAK-Only Maps plugin: every file the VPK holds must
            // come back out of the files package byte for byte, and no VPK may be written.
            {
                auto carried = package;
                carried.mod_folder += "_rpak";
                carried.file_store = MapFileStore::rpak;
                // Stand-ins for a game without and then with the plugin; the check reads only the names.
                carried.game_folder = work / "game";
                const auto stand_in = [](const fs::path &file) {
                    std::error_code failed;
                    fs::create_directories(file.parent_path(), failed);
                    std::ofstream(file, std::ios::binary) << 'x';
                };
                stand_in(carried.game_folder / "r5apex.exe");
                fs::remove(carried.game_folder / "bin/x64_retail/plugins" / RpakOnlyMapsPlugin::file, ec);
                MapModPackageResult refused;
                const bool built = package_map_mod(carried, refused, why);
                t.check("RPAK files are refused without the plugin",
                        !built && why.find(RpakOnlyMapsPlugin::file) != why.npos &&
                            !fs::exists(carried.destination_parent / carried.mod_folder),
                        built ? "a mod was built" : why);
                stand_in(carried.game_folder / "bin/x64_retail/plugins" / RpakOnlyMapsPlugin::file);
                MapModPackageResult packed;
                const bool good = package_map_mod(carried, packed, why);
                t.check("package map mod with RPAK files", good, good ? "" : why);
                if (good)
                    try
                    {
                        const auto vpk = open_vpk(packaged.output_directory / "vpk" /
                                                  RespawnMapVpkNaming::dir_name(RespawnMapVpkNaming::contexts[0],
                                                                                "mp_rut_reference"));
                        const auto level = open_rpak(packed.output_directory / map_layout_folder("pakFolder") /
                                                     map_files_pak_name("mp_rut_reference"));
                        std::map<std::uint64_t, const Asset *> files;
                        for (const auto &a : level.assets)
                            if (a.type == "wrap")
                                files[a.guid] = &a;
                        std::string wrong;
                        for (const auto &a : vpk.assets)
                        {
                            const auto found = files.find(string_to_guid(a.name));
                            if (found == files.end() ||
                                read_wrap(level, *found->second) != export_vpk(vpk, a, false).files.at(0).bytes)
                                wrong = a.name;
                        }
                        t.check("RPAK files match the VPK",
                                wrong.empty() && files.size() == vpk.assets.size() &&
                                    !fs::exists(packed.output_directory / "vpk") &&
                                    !read_mod_requirements(packed.output_directory).plugins.empty(),
                                wrong.empty() ? std::to_string(files.size()) + " files" : wrong);
                        // The lighting the game reads by name or by lump: lightmaps in the BSP, cubemaps beside it.
                        const auto bytes_of = [&](const std::string &name) {
                            const auto found = files.find(string_to_guid(name));
                            return found == files.end() ? Bytes{} : read_wrap(level, *found->second);
                        };
                        const auto bsp = bytes_of("maps/mp_rut_reference.bsp");
                        const auto lump = [&](std::size_t id) {
                            const auto row = 16 + id * 16;
                            if (bsp.size() < row + 16)
                                throw Error("The packed BSP has no complete header");
                            const std::uint64_t at = View{bsp}.u32(row), size = View{bsp}.u32(row + 4);
                            if (at + size > bsp.size())
                                throw Error("A lump of the packed BSP ends outside it");
                            return std::span<const std::uint8_t>(bsp).subspan(std::size_t(at), std::size_t(size));
                        };
                        const auto pages = lump(0x53), baked = lump(0x62), realtime = lump(0x69), lights = lump(0x7a);
                        const auto word = [](std::span<const std::uint8_t> bytes, std::size_t at) {
                            return std::size_t(bytes[at] | bytes[at + 1] << 8);
                        };
                        // The engine's rules: 8 bytes per texel of every type 1 page in 0x62; an id per texel, then 2 and
                        // 1/2 bytes per texel of whole 4x4 blocks in 0x69; each row an id selects exists in 0x7a (63
                        // lights of 2 bytes). 0x00ffffff selects no light, so a map without such texels has no rows.
                        constexpr std::size_t page_bytes = 8, light_row = 63 * 2;
                        std::size_t baked_size = 0, at = 0, selecting = 0, rows = 0;
                        bool whole = !pages.empty() && pages.size() % page_bytes == 0 && lights.size() % light_row == 0;
                        for (std::size_t page = 0; whole && page < pages.size(); page += page_bytes)
                        {
                            const auto width = word(pages, page + 4), height = word(pages, page + 6);
                            const auto texels = width * height, blocks = ((width + 3) & ~std::size_t(3)) *
                                                                         ((height + 3) & ~std::size_t(3));
                            if (pages[page] == 1)
                                baked_size += texels * 8;
                            const auto size = texels * 4 + blocks * 2 + blocks / 2;
                            if (realtime.empty())
                                continue;
                            whole = at + size <= realtime.size();
                            for (std::size_t i = 0; whole && i < texels; ++i)
                            {
                                const auto id = realtime.data() + at + i * 4;
                                if ((id[0] & id[1] & id[2]) == 0xff)
                                    continue;
                                ++selecting;
                                rows = (std::max)(rows, std::size_t(id[3]) + 1);
                            }
                            at += size;
                        }
                        const bool lit = whole && at == realtime.size() && baked.size() == baked_size &&
                                         std::ranges::any_of(baked, [](std::uint8_t value) { return value != 0; }) &&
                                         rows <= lights.size() / light_row;
                        t.check("lightmaps are in the RPAK files", lit,
                                std::to_string(pages.size() / page_bytes) + " pages, " + std::to_string(baked.size()) +
                                    " bytes of baked light, " + std::to_string(selecting) +
                                    " texels with realtime lights using " + std::to_string(rows) + " of " +
                                    std::to_string(lights.size() / light_row) + " light rows");
                        const auto cubemaps = bytes_of(map_cubemap_vtf_route("mp_rut_reference"));
                        t.check("cubemaps are in the RPAK files",
                                cubemaps.size() > 80 && std::memcmp(cubemaps.data(), "VTF", 4) == 0,
                                std::to_string(cubemaps.size()) + " bytes");
                    }
                    catch (const std::exception &e)
                    {
                        t.check("RPAK files match the VPK", false, e.what());
                    }
            }
            for (const auto context : RespawnMapVpkNaming::contexts)
            {
                const std::string side(context);
                try
                {
                    const auto vpk = open_vpk(packaged.output_directory / "vpk" /
                                              RespawnMapVpkNaming::dir_name(context, "mp_rut_reference"));
                    const auto member = [&](const std::string &route) -> std::vector<std::uint8_t> {
                        for (const auto &a : vpk.assets)
                            if (lower(a.name) == route)
                                return export_vpk(vpk, a, false).files.at(0).bytes;
                        throw std::runtime_error("the map VPK has no " + route);
                    };
                    for (const auto &route : masks)
                    {
                        const auto mask = VPKTexture::Decode(member(route));
                        t.check(side + " VPK cloud mask " + route, mask.faces == 1 && mask.depth == 1,
                                std::to_string(mask.width) + "x" + std::to_string(mask.height));
                    }
                    // A material the build made (camera pictures): the game never opens a loose .vmt.
                    for (const auto &f : result.files)
                    {
                        const std::string mod = "mod/";
                        if (!f.name.starts_with(mod) || !lower(f.name).ends_with(".vmt"))
                            continue;
                        const auto route = f.name.substr(mod.size());
                        t.check(side + " VPK material " + route,
                                member(lower(route)) == read_file(result.output_dir / f.name) &&
                                    !fs::exists(packaged.output_directory / route),
                                "in the map VPK only");
                    }
                    if (const auto rows = image.lumps[lump_cubemap_samples].bytes.size() / 16)
                    {
                        MapCubemapVtfInfo info;
                        std::string bad;
                        const bool good =
                            map_cubemap_vtf_inspect(member(lower(map_cubemap_vtf_route("mp_rut_reference"))), info, bad) &&
                            info.frames == rows;
                        t.check(side + " VPK map cubemap", good,
                                good ? std::to_string(rows) + " cubes"
                                     : bad.empty() ? "cube count differs from the samples" : bad);
                    }
                }
                catch (const std::exception &e)
                {
                    t.check(side + " VPK map textures", false, e.what());
                }
            }
        }
    }

    clock.part("package map mod");
    // Stream path contract: an RPAK that streams from a STARPAK shipped in the mod must name its installed path.
    try
    {
        const std::string shipped = "paks\\Win64\\shipped.starpak", external = "paks\\Win64\\external.starpak";
        std::vector<std::uint8_t> pak(128, 0);
        auto put = [&](std::size_t at, std::uint64_t value, unsigned n) {
            for (unsigned i = 0; i < n; ++i)
                pak[at + i] = std::uint8_t(value >> (i * 8));
        };
        for (const auto *path : {&shipped, &external, &shipped})
        {
            pak.insert(pak.end(), path->begin(), path->end());
            pak.push_back(0);
        }
        put(0, 0x6b615052, 4);
        put(4, 8, 2);
        put(72, shipped.size() + external.size() + 2, 2);
        put(74, shipped.size() + 1, 2);
        put(24, pak.size(), 8);
        put(48, pak.size(), 8);
        const std::map<std::string, std::string> supplied{
            {"shipped.starpak", "mods/reference/paks/Win64/shipped.starpak"}};
        const auto before = unresolved_mod_stream_paths(pak, supplied);
        const auto bound = bind_mod_stream_paths(pak, supplied);
        const auto after = unresolved_mod_stream_paths(bound, supplied);
        const std::string table(bound.begin() + 128, bound.end());
        const bool ok = before.size() == 2 && after.empty() && table.find(external) != std::string::npos &&
                        table.find(shipped) == std::string::npos;
        t.check("stream paths bind to installed STARPAKs", ok,
                std::to_string(before.size()) + " unresolved before, " + std::to_string(after.size()) + " after");
    }
    catch (const std::exception &e)
    {
        t.check("stream paths bind to installed STARPAKs", false, e.what());
    }

    if (t.failed == 0)
        fs::remove_all(work, ec);
    else
        std::cout << "work dir kept until a later run: " << path_text(work) << '\n';
    std::cout << (t.failed ? "FAILED " : "PASSED ") << t.failed << " failures\n";
    return t.failed ? 1 : 0;
}
} // namespace rsr::map
