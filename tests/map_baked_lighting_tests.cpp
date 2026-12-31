#include "formats/map_baked_lighting.hpp"
#include "modules/ReBuild/map_baked_bounce.hpp"
#include "modules/ReBuild/map_baked_cache.hpp"
#include "modules/ReBuild/map_brush_shape_edit.hpp"
#include "modules/ReBuild/map_decal_compile.hpp"
#include "formats/map_decal_tool.hpp"
#include "modules/ReBuild/map_water_document.hpp"
#include "modules/ReBuild/map_water_pipeline.hpp"
#include "modules/ReBuild/map_water_profile.hpp"
#include "modules/ReBuild/map_apex_lightprobes.hpp"
#include "modules/ReBuild/map_gpu_compute.hpp"
#include "modules/ReBuild/map_light_mask.hpp"
#include "modules/ReBuild/map_lightmap_format.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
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
std::vector<std::uint8_t> encoded(const bsp::Container &image)
{
    std::vector<std::uint8_t> bytes;
    std::string error;
    need(bsp::encode_container(image, bytes, error), error);
    return bytes;
}
std::uint16_t w(const std::vector<std::uint8_t> &b, std::size_t p)
{
    return std::uint16_t(b.at(p)) | std::uint16_t(b.at(p + 1)) << 8;
}
}
void test_map_baked_contacts()
{
    // A box whose top is split by an inset into a mitred ring and an inner face, with a smaller box on the inner one.
    struct Baked
    {
        CompileResult scene;
        bsp::Container image;
        BakedLightingInfo info;
        // Red of the first plane at a point of a chart, filtered as the engine does.
        double light(const BakedLightingChart &chart, Vec3 p) const
        {
            const auto &v = scene.world_triangles.at(chart.triangle).vertices;
            const auto a = v[0].position, ab = v[1].position - a, ac = v[2].position - a, n = cross(ab, ac);
            const double c1 = dot(cross(p - a, ac), n) / dot(n, n), c2 = dot(cross(ab, p - a), n) / dot(n, n);
            const auto &headers = image.lumps[0x53].bytes;
            std::size_t offset = 0;
            for (std::size_t page = 0; page < chart.page; ++page)
                offset += std::size_t(w(headers, page * 8 + 4)) * w(headers, page * 8 + 6) * 8;
            const int width = w(headers, chart.page * 8 + 4), height = w(headers, chart.page * 8 + 6);
            auto at = [&](std::size_t axis) {
                return chart.uv[0][axis] * (1 - c1 - c2) + chart.uv[1][axis] * c1 + chart.uv[2][axis] * c2;
            };
            const double x = at(0) * width - .5, y = at(1) * height - .5;
            const int x0 = int(std::floor(x)), y0 = int(std::floor(y));
            double sum = 0;
            for (int j = 0; j < 2; ++j)
                for (int i = 0; i < 2; ++i)
                {
                    std::array<std::uint8_t, 4> pixel{};
                    std::copy_n(image.lumps[0x62].bytes.begin() +
                                    std::ptrdiff_t(offset + (std::size_t(y0 + j) * width + x0 + i) * 4),
                                4, pixel.begin());
                    sum += decode_native_lightmap_color(pixel)[0] * (i ? x - x0 : 1 - (x - x0)) *
                           (j ? y - y0 : 1 - (y - y0));
                }
            return sum;
        }
        // Charts of the split top face, z 0 and facing up.
        std::vector<const BakedLightingChart *> top() const
        {
            std::vector<const BakedLightingChart *> out;
            for (const auto &chart : info.charts)
            {
                const auto &v = scene.world_triangles.at(chart.triangle).vertices;
                const auto n = cross(v[1].position - v[0].position, v[2].position - v[0].position);
                if (n.z > 0 && std::all_of(v.begin(), v.end(), [](const auto &c) { return std::abs(c.position.z) < 1e-6; }))
                    out.push_back(&chart);
            }
            return out;
        }
        double top_light(Vec3 p) const
        {
            for (const auto *chart : top())
            {
                const auto &v = scene.world_triangles.at(chart->triangle).vertices;
                bool inside = true;
                for (std::size_t k = 0; k < 3; ++k)
                    inside = inside && cross(v[(k + 1) % 3].position - v[k].position, p - v[k].position).z >= 0;
                if (inside)
                    return light(*chart, p);
            }
            throw std::runtime_error("Bake contact fixture has no surface at its probe point");
        }
    };
    auto bake = [](bool with_box) {
        Editor editor;
        std::string error;
        editor.add_box({-128, -128, -16}, {128, 128, 0}, "author/stone");
        if (with_box)
            editor.add_box({-58, -58, 0}, {58, 58, 64}, "author/stone");
        const auto lamp = editor.add_point_entity("light", {-200, 30, 200});
        editor.set_entity_property(lamp, "_light", "255 255 255 400");
        auto document = editor.document();
        for (auto &entity : document.entities)
        {
            if (entity.brushes.empty())
                continue;
            const auto source = entity.brushes.front();
            std::size_t up = 0;
            for (std::size_t i = 0; i < source.faces.size(); ++i)
            {
                const auto &p = source.faces[i].points;
                if (normalized(cross(p[2] - p[0], p[1] - p[0])).z > .5)
                    up = i;
            }
            BrushShapeResult split;
            need(inset_brush_faces(source, std::span<const std::size_t>(&up, 1), 70, split, error), error);
            entity.brushes.front() = split.brushes.front();
            for (std::size_t i = 1; i < split.brushes.size(); ++i)
            {
                split.brushes[i].id = document.next_id++;
                entity.brushes.push_back(split.brushes[i]);
            }
        }
        CompileOptions compile;
        compile.plan_lightmap_charts = false;
        Baked out;
        out.scene = compile_scene(document, compile);
        need(out.scene.success, "Bake contact fixture failed to compile");
        bsp::Container base;
        bsp::GeometryInfo geometry, baked_geometry;
        std::vector<bsp::EntitySidecar> sidecars;
        need(bsp::emit_geometry(out.scene, base, geometry, error) &&
                 bsp::emit_single_cell_world(geometry, base, error) &&
                 bsp::emit_entities(document, base, sidecars, error),
             error);
        BakedLightingOptions options;
        options.workers = 1;
        options.luxel_size = 16;
        need(bake_native_lighting(out.scene, base, geometry, out.image, baked_geometry, out.info, error, options),
             error);
        return out;
    };
    const auto open = bake(false), covered = bake(true);
    std::size_t edges = 0;
    const auto top = covered.top();
    for (std::size_t i = 0; i < top.size(); ++i)
        for (std::size_t j = i + 1; j < top.size(); ++j)
            for (std::size_t a = 0; a < 3; ++a)
                for (std::size_t b = 0; b < 3; ++b)
                {
                    const auto &v = covered.scene.world_triangles.at(top[i]->triangle).vertices,
                               &u = covered.scene.world_triangles.at(top[j]->triangle).vertices;
                    const auto p = v[a].position, q = v[(a + 1) % 3].position;
                    if (length(p - u[(b + 1) % 3].position) > 1e-6 || length(q - u[b].position) > 1e-6)
                        continue;
                    ++edges;
                    for (double t = .05; t < 1; t += .1)
                    {
                        const auto at = p * (1 - t) + q * t;
                        const double x = covered.light(*top[i], at), y = covered.light(*top[j], at);
                        need(std::abs(x - y) <= .01 * std::max(x, y), "Light steps across an edge of a flat surface");
                    }
                }
    need(edges >= 8, "Bake contact fixture lost its split surface");
    for (double y = -40; y <= 40; y += 10)
    {
        const double lit = covered.top_light({-58.5, y, 0}), wanted = open.top_light({-58.5, y, 0});
        need(lit > .9 * wanted, "A solid darkens the lit surface it stands on");
    }
    need(covered.top_light({80, 0, 0}) < .5 * open.top_light({80, 0, 0}), "A solid casts no baked shadow");
}
// Surfaces and models send light on in their own colour, and models hold back the sky.
void test_map_baked_bounce()
{
    struct Bake
    {
        CompileResult scene;
        bsp::Container image;
        BakedLightingInfo info;
        // Mean of 1 plane over the floor's top texels within reach of a point.
        std::array<double, 4> floor(Vec3 at, double reach, bool sky) const
        {
            std::array<double, 4> sum{};
            double count = 0;
            for (const auto &chart : info.charts)
            {
                const auto &v = scene.world_triangles.at(chart.triangle).vertices;
                const auto a = v[0].position, ab = v[1].position - a, ac = v[2].position - a, n = cross(ab, ac);
                if (std::abs(v[0].position.z) > .01 || std::abs(v[1].position.z) > .01 ||
                    std::abs(v[2].position.z) > .01 || normalized(n).z < .9)
                    continue;
                const auto &headers = image.lumps[0x53].bytes;
                std::size_t offset = 0;
                for (std::size_t page = 0; page < chart.page; ++page)
                    offset += std::size_t(w(headers, page * 8 + 4)) * w(headers, page * 8 + 6) * 8;
                const std::size_t width = w(headers, chart.page * 8 + 4), height = w(headers, chart.page * 8 + 6);
                if (sky)
                    offset += width * height * 4;
                for (int i = 0; i <= 32; ++i)
                    for (int j = 0; i + j <= 32; ++j)
                    {
                        const double c1 = i / 32., c2 = j / 32.;
                        if (length(a + ab * c1 + ac * c2 - at) > reach)
                            continue;
                        std::array<std::size_t, 2> texel{};
                        for (std::size_t axis = 0; axis < 2; ++axis)
                            texel[axis] = std::size_t((chart.uv[0][axis] * (1 - c1 - c2) + chart.uv[1][axis] * c1 +
                                                       chart.uv[2][axis] * c2) *
                                                      double(axis ? height : width));
                        std::array<std::uint8_t, 4> pixel{};
                        std::copy_n(image.lumps[0x62].bytes.begin() +
                                        std::ptrdiff_t(offset + (texel[1] * width + texel[0]) * 4),
                                    4, pixel.begin());
                        const auto light = decode_native_lightmap_color(pixel);
                        for (std::size_t c = 0; c < 3; ++c)
                            sum[c] += sky ? pixel[c] / 127. - 1 : light[c];
                        ++count;
                    }
            }
            need(count > 0, "Bounce fixture has no floor there");
            for (auto &c : sum)
                c /= count;
            return sum;
        }
    };
    BakedLightingOptions options;
    options.luxel_size = 16;
    options.ambient = .02;
    using Color = std::array<float, 3>;
    const auto bake = [&](std::optional<Color> wall, std::optional<Color> floor, bool light, bool prop) {
        Editor editor;
        editor.add_box({-128, -128, -16}, {128, 128, 0}, "author/stone");
        editor.add_box({112, -128, 0}, {128, 128, 128}, "author/wall");
        if (light)
            editor.set_entity_property(editor.add_point_entity("light", {32, 0, 96}), "_light", "255 255 255 255");
        const auto document = editor.document();
        CompileOptions compile;
        compile.plan_lightmap_charts = false;
        Bake out;
        out.scene = compile_scene(document, compile);
        need(out.scene.success, "Bounce fixture scene failed");
        for (auto &material : out.scene.materials)
            if (const auto &color = material.name.ends_with("wall") ? wall : floor)
                material.color = CompileSurfaceColor{*color};
        if (light)
            out.scene.sun.ambient = {.2, .2, .2};
        if (prop)
        {
            // A red board 32 units above the floor.
            CompileModelSurface board;
            board.triangles = {{{{-48, -48, 0}, {48, -48, 0}, {48, 48, 0}}}, {{{-48, -48, 0}, {48, 48, 0}, {-48, 48, 0}}}};
            board.skins = {{2, CompileSurfaceColor{{.8f, .05f, .05f}, 1, true}}};
            out.scene.model_surfaces.push_back(board);
            CompileModelInstance placed;
            placed.entity = 9000;
            placed.origin = {-64, 0, 32};
            placed.axes = {Vec3{1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, 0, 1}};
            out.scene.model_instances.push_back(placed);
        }
        bsp::Container base;
        bsp::GeometryInfo geometry, baked_geometry;
        std::vector<bsp::EntitySidecar> sidecars;
        std::string error;
        need(bsp::emit_geometry(out.scene, base, geometry, error) && bsp::emit_single_cell_world(geometry, base, error) &&
                 bsp::emit_entities(document, base, sidecars, error) &&
                 bake_native_lighting(out.scene, base, geometry, out.image, baked_geometry, out.info, error, options),
             error);
        out.scene.surface_light = out.info.surface_light;
        return out;
    };
    const Vec3 by_wall{96, 0, 0}, below{-64, 0, 0};
    const Color grey{.5f, .5f, .5f}, yellow{.8f, .7f, .02f};
    const auto plain = bake({}, {}, true, false), white = bake(Color{.8f, .8f, .8f}, grey, true, false),
               tinted = bake(yellow, grey, true, false);
    need(plain.info.bounces == 0 && tinted.info.bounces > 1, "Light bounced without colours, or did not with them");
    const auto none = plain.floor(by_wall, 24, false), neutral = white.floor(by_wall, 24, false),
               warm = tinted.floor(by_wall, 24, false);
    need(neutral[0] > none[0] * 1.02 && std::abs(neutral[0] - neutral[2]) < .03 * neutral[0],
         "A white wall adds no light to the floor, or tints it");
    need(warm[0] - none[0] > 3 * (warm[2] - none[2]) && warm[0] > none[0] * 1.02,
         "A yellow wall does not tint the grey floor");
    // Colours alone make no light.
    need(bake(yellow, grey, false, false).image.lumps[0x62].bytes == bake({}, {}, false, false).image.lumps[0x62].bytes,
         "Surfaces send on light nothing gave them");
    // A prop tints the floor below it, and takes sky from it. Far from it the sky stays.
    const auto open = bake(grey, grey, true, false), covered = bake(grey, grey, true, true);
    const auto before = open.floor(below, 32, false), after = covered.floor(below, 32, false);
    need(after[0] - after[2] > .001 && std::abs(before[0] - before[2]) < .03 * before[0],
         "A red model does not tint the floor below it");
    need(covered.floor(below, 32, true)[2] < .8 * open.floor(below, 32, true)[2] &&
             covered.floor({64, -112, 0}, 16, true)[2] > .8 * open.floor({64, -112, 0}, 16, true)[2],
         "A model does not shade the sky on the floor below it");
    // Probes near the wall take its colour too.
    auto lit = tinted;
    lit.scene.probe_markers = {{96, 0, 16}};
    const auto callback = make_candidate_baked_lighting_callback(options);
    bsp::CandidateBakedLightingOutput output;
    {
        bsp::Container base;
        bsp::GeometryInfo geometry;
        std::vector<bsp::EntitySidecar> sidecars;
        std::string error;
        need(bsp::emit_geometry(lit.scene, base, geometry, error) && bsp::emit_single_cell_world(geometry, base, error) &&
                 bsp::emit_entities(Editor{}.document(), base, sidecars, error) &&
                 callback(lit.scene, base, geometry, output, error, nullptr),
             error);
        std::size_t count = 0;
        need(output.surface_light && output.bake_probes(lit.scene, {}, base, count, error, nullptr), error);
        ApexLightProbeSet probes;
        std::vector<std::string> warnings;
        const auto &l = base.lumps;
        need(apex_lightprobes_from_lumps(l[0x65].bytes, l[0x66].bytes, l[0x67].bytes, l[0x68].bytes, l[4].bytes, {}, 0,
                                         probes, warnings) &&
                 warnings.empty(),
             "Bounce probe readback failed");
        const float at[] = {96, 0, 16};
        const auto ref = apex_lightprobe_lookup(probes, at);
        need(ref >= 0, "Bounce probe is not in the lookup");
        ModelInstanceGpu model{};
        apex_probe_lighting(probes.probes.at(probes.refs.at(ref).probe), model);
        // Light travelling from the wall: the wall is toward +x and sends no blue.
        need(model.sh[0][0] > model.sh[2][0] + .002, "A probe by a yellow wall does not see its colour");
    }
    // Kept bakes (modules/ReBuild/map_baked_cache.hpp). A build whose bakes read what the last build's read takes
    // the kept lumps back, byte for byte, with the light the surfaces send on. Anything a bake reads makes a new bake.
    {
        const auto folder =
            std::filesystem::temp_directory_path() /
            ("rut-kept-bakes-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        struct Cleanup
        {
            std::filesystem::path path;
            ~Cleanup()
            {
                std::error_code ignored;
                std::filesystem::remove_all(path, ignored);
            }
        } cleanup{folder};
        // Colours, a lamp and a placed model: the light is solved and the model has cells in it.
        auto world = covered.scene;
        world.surface_light.reset();
        std::string error;
        std::vector<bsp::EntitySidecar> sidecars;
        const auto image_of = [&](const Document &document, bsp::GeometryInfo &geometry) {
            bsp::Container image;
            need(bsp::emit_geometry(world, image, geometry, error) &&
                     bsp::emit_single_cell_world(geometry, image, error) &&
                     bsp::emit_entities(document, image, sidecars, error),
                 error);
            return image;
        };
        bsp::GeometryInfo geometry, lamp_geometry;
        const auto base = image_of(Editor{}.document(), geometry);
        struct Built
        {
            bsp::Container image;
            bsp::GeometryInfo geometry;
            bsp::CandidateBakedLightingOutput output;
            // What the build says last: why a kept bake was not taken back, or that it was.
            std::string note() const
            {
                return output.warnings.empty() ? std::string("The build left no note") : output.warnings.back();
            }
        };
        const auto build = [&](const bsp::CandidateBakedLightingCallback &bakes, const CompileResult &scene,
                               const bsp::Container &source, const bsp::GeometryInfo &source_geometry) {
            Built out;
            out.image = source;
            out.geometry = source_geometry;
            need(bakes(scene, out.image, out.geometry, out.output, error, nullptr), error);
            return out;
        };
        // The scene of a bake that is given the light of the world's bake, as the brush entities of a build are.
        const auto lit_by = [&](const Built &whole) {
            auto scene = world;
            scene.surface_light = whole.output.surface_light;
            return scene;
        };
        const auto same_receipt = [](const Built &a, const Built &b) {
            return a.geometry.profile == b.geometry.profile && a.geometry.warnings == b.geometry.warnings &&
                   a.output.pages == b.output.pages && a.output.samples == b.output.samples &&
                   a.output.shadow_rays == b.output.shadow_rays && a.output.shadowed_rays == b.output.shadowed_rays &&
                   a.output.alerts == b.output.alerts;
        };
        auto keeping = options;
        keeping.cache = folder;
        const auto baking = make_candidate_baked_lighting_callback(options);
        const auto fresh = build(baking, world, base, geometry);
        const auto fresh_part = build(baking, lit_by(fresh), base, geometry);
        const auto bytes = encoded(fresh.image), part_bytes = encoded(fresh_part.image);
        need(fresh.output.surface_light && fresh.output.surface_light->solved() && !fresh.output.reused &&
                 !fresh_part.output.reused,
             "Kept bake fixture has no solved surface light");
        {
            // The first build bakes and keeps: its output is the one of a build that keeps nothing.
            const auto keeps = make_candidate_baked_lighting_callback(keeping);
            const auto first = build(keeps, world, base, geometry);
            const auto first_part = build(keeps, lit_by(first), base, geometry);
            need(!first.output.reused && !first_part.output.reused, "A bake was taken back before any was kept");
            need(first.output.warnings == fresh.output.warnings, first.note());
            need(first_part.output.warnings == fresh_part.output.warnings, first_part.note());
            need(encoded(first.image) == bytes && encoded(first_part.image) == part_bytes,
                 "A bake that is kept differs from one that is not");
        }
        {
            // The next build takes both back.
            const auto keeps = make_candidate_baked_lighting_callback(keeping);
            const auto again = build(keeps, world, base, geometry);
            const auto again_part = build(keeps, lit_by(again), base, geometry);
            need(again.output.reused, again.note());
            need(again_part.output.reused, again_part.note());
            need(encoded(again.image) == bytes && encoded(again_part.image) == part_bytes,
                 "A kept bake came back with other bytes than it was baked with");
            need(same_receipt(again, fresh) && same_receipt(again_part, fresh_part) &&
                     again.output.warnings.size() == fresh.output.warnings.size() + 1 &&
                     std::equal(fresh.output.warnings.begin(), fresh.output.warnings.end(),
                                again.output.warnings.begin()),
                 "A kept bake came back with another receipt than it was baked with");
            // The light that came back is the solved one: the same state, and the same light at a point.
            need(again.output.surface_light != nullptr, "A kept bake came back without its surface light");
            const auto &solved = *fresh.output.surface_light, &taken = *again.output.surface_light;
            need(taken.solved() && taken.kept() == solved.kept() && taken.cells() == solved.cells() &&
                     taken.model_cells() == solved.model_cells() && taken.bounces() == solved.bounces(),
                 "The surface light of a kept bake is not the solved one");
            const auto same = [](const auto &a, const auto &b) { return std::memcmp(&a, &b, sizeof a) == 0; };
            for (const auto &point : {Vec3{96, 0, 1}, Vec3{-64, 0, 1}})
            {
                const auto a = solved.gather(point, {0, 0, 1}), b = taken.gather(point, {0, 0, 1});
                need(same(a.light, b.light) && same(a.nearness, b.nearness) && same(a.bands, b.bands) &&
                         a.inside == b.inside,
                     "The surface light of a kept bake lights a point differently");
            }
        }
        {
            // The light probes of a build are taken back the same way, and baked again when a lit model moved.
            const auto probes = [&](const bsp::CandidateBakedLightingCallback &bakes, const Vec3 &model) {
                auto built = build(bakes, world, base, geometry);
                auto lit = lit_by(built);
                lit.lit_models.push_back({model, model, {Vec3{8, 0, 0}, Vec3{0, 8, 0}, Vec3{0, 0, 8}}});
                std::size_t count = 0;
                need(built.output.bake_probes(lit, {}, built.image, count, error, nullptr), error);
                need(count == lit.world_triangles.size() + 1, "The probes of a kept bake have another count");
                return built;
            };
            const auto taken = [](const Built &built) { return built.output.probe_phases->size() == 1; };
            const auto cached = make_candidate_baked_lighting_callback(keeping);
            const auto unkept = probes(baking, {32, 0, 32}), first = probes(cached, {32, 0, 32}),
                       second = probes(cached, {32, 0, 32}), moved = probes(cached, {40, 0, 32});
            need(!taken(first) && taken(second) && !taken(moved), "Light probes were kept or baked at the wrong time");
            need(encoded(first.image) == encoded(unkept.image) && encoded(second.image) == encoded(unkept.image),
                 "Kept light probes differ from baked ones");
            need(encoded(moved.image) == encoded(probes(baking, {40, 0, 32}).image) &&
                     moved.output.probe_notes->back().find("lit models") != std::string::npos,
                 "Probes of a moved model were not baked again, or the build did not say why");
            std::filesystem::remove(folder / "probes.rutkept");
        }
        {
            // How a bake is run is not what it makes: other workers and another budget take the kept bake back.
            auto otherwise = keeping;
            otherwise.workers = 1;
            otherwise.memory_budget = map_memory_budget(0) / 2;
            const auto run = build(make_candidate_baked_lighting_callback(otherwise), world, base, geometry);
            need(run.output.reused, run.note());
            need(encoded(run.image) == bytes, "A kept bake came back with other bytes for other workers");
        }
        {
            // A build that changed entity text only keeps its lighting, and has the lighting a new bake would make.
            Editor editor;
            editor.add_box({-128, -128, -16}, {128, 128, 0}, "author/stone");
            editor.add_box({112, -128, 0}, {128, 128, 128}, "author/wall");
            editor.set_entity_property(editor.add_point_entity("light", {32, 0, 96}), "_light", "255 255 255 255");
            const auto lamp = image_of(editor.document(), lamp_geometry);
            need(lamp.lumps[0].bytes != base.lumps[0].bytes || lamp.lumps[0x18].bytes != base.lumps[0x18].bytes,
                 "Kept bake fixture: both documents wrote the same entity text");
            const auto entity = build(make_candidate_baked_lighting_callback(keeping), world, lamp, lamp_geometry);
            need(entity.output.reused, entity.note());
            need(entity.image.lumps[0].bytes == lamp.lumps[0].bytes &&
                     entity.image.lumps[0x18].bytes == lamp.lumps[0x18].bytes &&
                     encoded(entity.image) == encoded(build(baking, world, lamp, lamp_geometry).image),
                 "A build that changed entity text only did not get the lighting a new bake makes");
        }
        {
            // A kept file that is not whole is never taken back; the bake that follows keeps a whole one again.
            std::size_t files = 0;
            for (const auto &entry : std::filesystem::directory_iterator(folder))
            {
                std::fstream file(entry.path(), std::ios::binary | std::ios::in | std::ios::out);
                char last{};
                file.seekg(-1, std::ios::end);
                file.get(last);
                file.seekp(-1, std::ios::end);
                file.put(char(last ^ 1));
                file.flush();
                need(bool(file), "Kept bake fixture: a kept file could not be changed");
                ++files;
            }
            need(files == 2, "A build with 2 bakes did not keep 2 files");
            const auto mended = build(make_candidate_baked_lighting_callback(keeping), world, base, geometry);
            need(!mended.output.reused && encoded(mended.image) == bytes, "A damaged kept bake was taken back");
            const auto healed = build(make_candidate_baked_lighting_callback(keeping), world, base, geometry);
            need(healed.output.reused, healed.note());
            need(encoded(healed.image) == bytes, "The bake kept in place of a damaged one came back with other bytes");
        }
        {
            // What a bake reads makes a new bake, and the build says which of it changed.
            auto brighter = keeping;
            brighter.ambient = options.ambient * 2;
            auto dimmer = world;
            dimmer.lights.at(0).intensity *= .5;
            const auto other = build(make_candidate_baked_lighting_callback(brighter), dimmer, base, geometry);
            need(!other.output.reused && other.note().find("bake options") != std::string::npos &&
                     other.note().find("lights") != std::string::npos,
                 "Another scene and other options took the kept bake back, or did not say what changed: " +
                     other.note());
        }
        {
            // The bake copies the rows of the cube samples into the map as the file has them, so the content of the
            // file is part of the key. Its name is not: the build panel writes the rows under a new name every time.
            const auto cubes = folder / "cubes";
            std::filesystem::create_directories(cubes);
            const auto samples = [&](const char *name, char height) {
                const auto file = cubes / name;
                std::array<char, 16> row{}; // int32 x, y, z, then 4 bytes that are 0
                row[8] = height;
                std::ofstream(file, std::ios::binary).write(row.data(), std::streamsize(row.size()));
                return file;
            };
            const auto ticket_with = [&](const std::filesystem::path &file) {
                auto named = options;
                named.cube_samples = file;
                return baked_cache::admit(*baked_cache::open(cubes), world, base, geometry, named);
            };
            const auto rows_a = ticket_with(samples("a.bin", 64)), renamed = ticket_with(samples("b.bin", 64)),
                       rows_b = ticket_with(samples("c.bin", 96)), unnamed = ticket_with({}),
                       unreadable = ticket_with(cubes / "missing.bin");
            need(!rows_a.file.empty() && !renamed.file.empty() && !rows_b.file.empty() && !unnamed.file.empty(),
                 "Kept bake fixture: " + rows_a.unusable + renamed.unusable + rows_b.unusable + unnamed.unusable);
            need(rows_a.key == renamed.key, "The name of the cube samples file changed the key of a bake");
            need(rows_a.key != rows_b.key && rows_a.key != unnamed.key, "Other cube samples have the key of these");
            need(unreadable.file.empty() && !unreadable.unusable.empty(),
                 "A bake whose cube samples cannot be read was given a key");
        }
    }
}
// Light through a plate with holes: 128 units wide, 64 above a floor.
void test_map_see_through_light()
{
    using Mask = std::shared_ptr<const LightMask>;
    const auto plain = [](std::uint8_t share) {
        return std::make_shared<const LightMask>(make_light_mask(1, 1, {share}));
    };
    {
        // Every level keeps the mean of the picture, also where a size is odd.
        std::vector<std::uint8_t> picture(5 * 3);
        double mean = 0;
        for (std::size_t i = 0; i < picture.size(); ++i)
            mean += picture[i] = std::uint8_t(i * 17);
        mean /= double(picture.size()) * 255;
        const auto mask = make_light_mask(5, 3, picture);
        need(mask.levels.size() == 3 && mask.levels.back().width == 1 && mask.levels.back().height == 1 &&
                 std::abs(mask.at(.3, .7, 1000) - mean) < .01 && mask.at(.3, .5, 0) == picture[6] / 255.,
             "A light mask loses its mean or its texels");
    }
    Editor editor;
    editor.add_box({-128, -128, -16}, {128, 128, 0}, "author/stone");
    editor.add_box({-64, -64, 64}, {64, 64, 72}, "author/fence");
    editor.set_entity_property(editor.add_point_entity("light", {0, 0, 1024}), "_light", "255 255 255 30000");
    CompileOptions compile;
    compile.plan_lightmap_charts = false;
    const auto document = editor.document();
    const auto compiled = compile_scene(document, compile);
    need(compiled.success, "See-through fixture scene failed");
    BakedLightingOptions options;
    options.luxel_size = 16;
    options.ambient = 0;
    struct Seen
    {
        double lamp{}, sky{};
        std::vector<std::uint8_t> bytes;
    };
    enum class Plate
    {
        world,
        model,
        none
    };
    const auto place = [&](CompileResult scene, Plate plate, const Mask &mask) {
        scene.sun.ambient = {.2, .2, .2};
        for (auto &material : scene.materials)
            if (material.name.ends_with("fence"))
                material.light_mask = mask;
        if (plate == Plate::model)
        {
            CompileModelSurface board;
            board.triangles = {{{{-64, -64, 0}, {64, -64, 0}, {64, 64, 0}}}, {{{-64, -64, 0}, {64, 64, 0}, {-64, 64, 0}}}};
            board.skins = {{2, CompileSurfaceColor{{0, 0, 0}, 1, true}}};
            if (mask)
            {
                board.uvs = {{{{0, 0}, {1, 0}, {1, 1}}}, {{{0, 0}, {1, 1}, {0, 1}}}};
                board.masks = {mask};
                board.skin_masks = {{0, 0}};
            }
            scene.model_surfaces.push_back(board);
            CompileModelInstance placed;
            placed.entity = 9000;
            placed.origin = {0, 0, 64};
            placed.axes = {Vec3{1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, 0, 1}};
            scene.model_instances.push_back(placed);
        }
        return scene;
    };
    // What the floor gets around a point below the plate.
    const auto bake = [&](const CompileResult &scene, Vec3 at) {
        bsp::Container base, image;
        bsp::GeometryInfo geometry, baked;
        BakedLightingInfo info;
        std::vector<bsp::EntitySidecar> sidecars;
        std::string error;
        need(bsp::emit_geometry(scene, base, geometry, error) && bsp::emit_single_cell_world(geometry, base, error) &&
                 bsp::emit_entities(document, base, sidecars, error) &&
                 bake_native_lighting(scene, base, geometry, image, baked, info, error, options),
             error);
        Seen out;
        out.bytes = image.lumps[0x62].bytes;
        const auto &headers = image.lumps[0x53].bytes;
        std::size_t count = 0;
        for (const auto &chart : info.charts)
        {
            const auto &v = scene.world_triangles.at(chart.triangle).vertices;
            const auto a = v[0].position, ab = v[1].position - a, ac = v[2].position - a;
            if (std::abs(a.z) > .01 || normalized(cross(ab, ac)).z < .9)
                continue;
            std::size_t offset = 0;
            for (std::size_t page = 0; page < chart.page; ++page)
                offset += std::size_t(w(headers, page * 8 + 4)) * w(headers, page * 8 + 6) * 8;
            const std::size_t width = w(headers, chart.page * 8 + 4), height = w(headers, chart.page * 8 + 6);
            for (int i = 0; i <= 64; ++i)
                for (int j = 0; i + j <= 64; ++j)
                {
                    const double c1 = i / 64., c2 = j / 64.;
                    if (length(a + ab * c1 + ac * c2 - at) > 16)
                        continue;
                    std::array<std::size_t, 2> texel{};
                    for (std::size_t axis = 0; axis < 2; ++axis)
                        texel[axis] = std::size_t(
                            (chart.uv[0][axis] * (1 - c1 - c2) + chart.uv[1][axis] * c1 + chart.uv[2][axis] * c2) *
                            double(axis ? height : width));
                    const auto pixel = out.bytes.begin() + std::ptrdiff_t(offset + (texel[1] * width + texel[0]) * 4);
                    out.lamp += decode_native_lightmap_color({pixel[0], pixel[1], pixel[2], pixel[3]})[0];
                    out.sky += pixel[std::ptrdiff_t(width * height * 4) + 2] / 127. - 1;
                    ++count;
                }
        }
        need(count > 0, "See-through fixture has no floor there");
        out.lamp /= double(count);
        out.sky /= double(count);
        return out;
    };
    const auto near = [](double value, double wanted) { return std::abs(value - wanted) < .04 * std::max(wanted, .05); };
    const auto at = [&](Plate plate, const Mask &mask, Vec3 point = {}) {
        return bake(place(compiled, plate, mask), point);
    };
    const auto solid = at(Plate::world, nullptr), open = at(Plate::world, plain(0)), half = at(Plate::world, plain(128));
    need(open.lamp > .01 && solid.lamp < .01 * open.lamp && solid.sky < .8 * open.sky,
         "A solid plate does not shade the floor, or a clear one does");
    // Both faces of the plate stop their half.
    const double passed = 127. / 255;
    need(near(half.lamp / open.lamp, passed * passed) && half.sky > solid.sky && half.sky < open.sky,
         "A see-through plate does not dim the light by what it stops");
    // Small holes give their mean: a board with half of its texels open is as bright as a plain one of that share.
    std::vector<std::uint8_t> board(256 * 256);
    for (std::size_t i = 0; i < board.size(); ++i)
        board[i] = (i / 256 + i) % 2 ? 255 : 0;
    const auto checks = std::make_shared<const LightMask>(make_light_mask(256, 256, board));
    need(near(at(Plate::world, checks).lamp / open.lamp, .25), "Holes smaller than a lightmap texel do not add up");
    // A mask that stops everything changes no byte.
    need(at(Plate::world, plain(255)).lamp == solid.lamp && at(Plate::world, plain(255)).sky == solid.sky,
         "A mask without holes differs from a solid surface");
    // A static prop: the left half of its picture is open.
    std::vector<std::uint8_t> sides(256 * 256);
    for (std::size_t i = 0; i < sides.size(); ++i)
        sides[i] = i % 256 < 128 ? 0 : 255;
    const auto left = std::make_shared<const LightMask>(make_light_mask(256, 256, sides));
    const Vec3 below_open{-40, 0, 0}, below_closed{40, 0, 0};
    const auto cleared = place(compiled, Plate::none, plain(0));
    for (const auto &[mask, name] : {std::pair(Mask{}, "solid"), std::pair(Mask(left), "half open"),
                                     std::pair(Mask(plain(0)), "clear")})
    {
        auto scene = place(compiled, Plate::model, mask);
        for (auto &material : scene.materials) // leaves only the model between floor and sky
            if (material.name.ends_with("fence"))
                material.light_mask = plain(0);
        const double free = bake(cleared, below_open).sky, one = bake(scene, below_open).sky,
                     other = bake(scene, below_closed).sky;
        const bool good = std::string_view(name) == "solid"       ? one < .8 * free && other < .8 * free
                          : std::string_view(name) == "half open" ? one > other * 1.1 && one < free
                                                                  : near(one, free) && near(other, free);
        need(good, std::string("The sky below a ") + name + " model is wrong");
    }
    // An undrawn face of a brush that is see-through elsewhere stops nothing; in a solid brush it does.
    {
        auto scene = place(compiled, Plate::world, plain(0));
        auto hidden = scene.materials.front();
        hidden.drawn = false;
        hidden.light_mask = nullptr;
        scene.materials.push_back(hidden);
        std::size_t first = scene.world_triangles.size();
        for (std::size_t i = 0; i < scene.world_triangles.size(); ++i)
            if (scene.materials[scene.world_triangles[i].material].light_mask && scene.world_triangles[i].vertices[0].normal.z < -.9)
            {
                scene.world_triangles[i].material = std::uint32_t(scene.materials.size() - 1);
                first = std::min(first, i);
            }
        need(first < scene.world_triangles.size() && world_light_masks(scene)[first],
             "The undrawn back of a fence blocks light");
        for (auto &material : scene.materials)
            material.light_mask = nullptr;
        need(world_light_masks(scene).empty(), "Solid surfaces have light masks");
    }
    // The GPU proves nothing about a ray that meets a see-through surface, so the bake traces it on the CPU.
    MapGpuComputeOptions gpu;
    std::string error;
    for (const bool see_through : {false, true})
    {
        const auto scene = place(compiled, Plate::world, see_through ? plain(128) : nullptr);
        const auto tree = make_ray_tree(scene);
        const auto tracer = MapGpuVisibility::create(scene, tree, {{{0, 0, 1024}, false}}, gpu, error);
        if (!tracer)
            break; // no graphics device: the CPU does all rays
        const auto nothing = std::uint32_t(scene.world_triangles.size());
        std::vector<std::uint8_t> states;
        need(tracer->trace({{{3, 5, .05}, {}, nothing}, {{100, 101, .05}, {}, nothing}}, states, error), error);
        need(states.size() == 2 && states[1] == map_visibility_clear &&
                 (see_through ? states[0] != map_visibility_clear && states[0] != map_visibility_blocked
                              : states[0] == map_visibility_blocked),
             "The GPU decides a ray through a see-through surface, or not one without");
    }
}
void test_map_baked_lighting()
{
    test_map_baked_contacts();
    test_map_baked_bounce();
    test_map_see_through_light();
    // Independently authored visibility scene: a point lamp illuminates one side
    // of the floor while a tall central wall shadows the other side.
    Editor editor;
    editor.add_box({-128, -128, -16}, {128, 128, 0}, "author/stone");
    editor.add_box({-8, -128, 0}, {8, 128, 128}, "author/wall");
    auto light = editor.add_point_entity("light", {-64, 0, 96});
    editor.set_entity_property(light, "_light", "255 128 64 255");
    auto document = editor.document();
    CompileOptions compile;
    compile.plan_lightmap_charts = false;
    auto scene = compile_scene(document, compile);
    need(scene.success && scene.world_triangles.size() == 24 && scene.lights.size() == 1, "Baked fixture scene failed");
    bsp::Container base;
    bsp::GeometryInfo geometry;
    std::string error;
    need(bsp::emit_geometry(scene, base, geometry, error) && bsp::emit_single_cell_world(geometry, base, error), error);
    std::vector<bsp::EntitySidecar> sidecars;
    need(bsp::emit_entities(document, base, sidecars, error) && bsp::validate_authored_candidate(base, error), error);
    auto original = encoded(base);
    BakedLightingOptions options;
    options.workers = 1;
    options.luxel_size = 16;
    options.ambient = .02;
    bsp::Container baked;
    bsp::GeometryInfo baked_geometry;
    BakedLightingInfo info;
    need(bake_native_lighting(scene, base, geometry, baked, baked_geometry, info, error, options), error);
    need(info.baked && info.structural_ready && !info.engine_ready && info.charts.size() == 24 &&
             info.added_pages == 1 && info.samples && info.shadow_rays && info.shadowed_rays,
         "Bake did not produce actual chart samples and occlusion");
    need(encoded(base) == original && baked.lumps[0x47].bytes.empty() &&
             baked.lumps[0x49].bytes.size() == 24 * 3 * 32 && baked.lumps[0x62].bytes.size() > 8 &&
             baked_geometry.profile == "s3-native32-baked-direct-light-experimental",
         "Bake did not preserve source or emit native32/lightmap output");
    // Decode actual BSP first-plane pixels, not preview colors or counters.
    double low = 4, high = 0;
    std::size_t offset = 0;
    for (std::size_t page = 0; page < info.added_pages; ++page)
    {
        auto count = std::size_t(w(baked.lumps[0x53].bytes, page * 8 + 4)) * w(baked.lumps[0x53].bytes, page * 8 + 6);
        for (std::size_t i = 0; i < count; ++i)
        {
            auto at = offset + i * 4;
            std::array<std::uint8_t, 4> pixel{};
            std::copy_n(baked.lumps[0x62].bytes.begin() + at, 4, pixel.begin());
            auto value = decode_native_lightmap_color(pixel);
            if (pixel[3])
            {
                low = std::min(low, value[0]);
                high = std::max(high, value[0]);
            }
        }
        offset += count * 8;
    }
    need(low < .03 && high > .2 && high > low * 8, "Actual BSP atlas lacks measured light/shadow contrast");
    need(encode_native_lightmap_sky({}, 0) == std::array<std::uint8_t, 4>{127, 127, 127, 0} &&
             encode_native_lightmap_sky({0, 0, 1}, 1) == std::array<std::uint8_t, 4>{127, 127, 254, 255},
         "Sky plane encoding differs from the engine decode");
    const auto open_floor = native_lightmap_sky_irradiance({127, 127, 254, 255}, {0, 0, 1}, {0, 0, 1}, {2, 2, 2},
                                                           {.5, .5, .5});
    const auto closed = native_lightmap_sky_irradiance({127, 127, 127, 0}, {0, 0, 1}, {0, 0, 1}, {2, 2, 2},
                                                       {.5, .5, .5});
    need(std::abs(open_floor[0] - 2.5) < 1e-9 && closed[0] == 0, "Sky plane irradiance differs from the shader");
    auto white = decode_native_lightmap_color(encode_native_lightmap_color({1, .25, 2}));
    need(std::abs(white[0] - 1) < .02 && std::abs(white[1] - .25) < .01 && std::abs(white[2] - 2) < .02,
         "Native sRGB/alpha lighting transfer changed");
    std::vector<std::uint8_t> bytes = encoded(baked);
    bsp::Container readback;
    need(bsp::parse_container(bytes, readback, error) && validate_baked_candidate(readback, error) &&
             validate_baked_lighting(base, readback, info, error),
         error);
    // Independent S3 loader contract: one W*H R32_UINT light-ID texture (unlit = 0x00ffffff),
    // a W*(2H) BC5 block image, then a half-byte-per-aligned-texel block plane; pages contiguous.
    // This same first-plane size is the PS t65 denominator for lightmap coordinates.
    std::size_t realtime = 0;
    for (std::size_t page = 0; page < baked.lumps[0x53].bytes.size() / 8; ++page)
    {
        auto width = w(baked.lumps[0x53].bytes, page * 8 + 4), height = w(baked.lumps[0x53].bytes, page * 8 + 6);
        need(width % 4 == 0 && height % 4 == 0, "Native realtime page alignment changed");
        auto ids = std::size_t(width) * height * 4,
             visibility = std::size_t((width + 3) / 4) * ((height * 2 + 3) / 4) * 16,
             third = std::size_t((width + 3) / 4) * ((height + 3) / 4) * 8;
        need(realtime + ids + visibility + third <= baked.lumps[0x69].bytes.size(),
             "Native realtime upload would overrun encoded bytes");
        for (std::size_t i = 0; i < ids; ++i)
            need(baked.lumps[0x69].bytes[realtime + i] == (i % 4 == 3 ? 0 : 255),
                 "Native empty light-ID sentinel changed");
        realtime += ids + visibility + third;
    }
    need(realtime == baked.lumps[0x69].bytes.size(), "Native realtime companion has trailing or missing page bytes");
    options.workers = 8;
    bsp::Container parallel;
    bsp::GeometryInfo parallel_geometry;
    BakedLightingInfo parallel_info;
    need(bake_native_lighting(scene, base, geometry, parallel, parallel_geometry, parallel_info, error, options) &&
             encoded(parallel) == bytes,
         "Baked native output differs across worker counts");
    // Engine page tables: a map with more materials than the engine holds lightmap pages still
    // bakes onto pages the engine can index, at the preferred page size and at one too small for a single chart.
    {
        Editor many;
        const auto held = lightmap_format().max_pages;
        for (std::size_t i = 0; i < held + 8; ++i)
            many.add_box({double(i) * 96, 0, 0}, {double(i) * 96 + 64, 64, 64}, "author/page" + std::to_string(i));
        auto many_light = many.add_point_entity("light", {0, -64, 96});
        many.set_entity_property(many_light, "_light", "255 255 255 255");
        auto many_document = many.document();
        auto many_scene = compile_scene(many_document, compile);
        need(many_scene.success, "Page budget fixture scene failed");
        bsp::Container many_base;
        bsp::GeometryInfo many_geometry;
        need(bsp::emit_geometry(many_scene, many_base, many_geometry, error) &&
                 bsp::emit_single_cell_world(many_geometry, many_base, error),
             error);
        std::vector<bsp::EntitySidecar> many_sidecars;
        need(bsp::emit_entities(many_document, many_base, many_sidecars, error) &&
                 bsp::validate_authored_candidate(many_base, error),
             error);
        for (const std::uint16_t preferred : {std::uint16_t(256), std::uint16_t(2 * lightmap_format().alignment)})
        {
            BakedLightingOptions many_options;
            many_options.workers = 1;
            many_options.luxel_size = 16;
            many_options.page_limit = preferred;
            bsp::Container many_baked;
            bsp::GeometryInfo many_baked_geometry;
            BakedLightingInfo many_info;
            need(bake_native_lighting(many_scene, many_base, many_geometry, many_baked, many_baked_geometry, many_info,
                                      error, many_options),
                 error);
            need(many_info.added_pages && many_baked.lumps[0x53].bytes.size() / 8 <= held &&
                     validate_baked_candidate(many_baked, error) &&
                     validate_baked_lighting(many_base, many_baked, many_info, error),
                 "Bake of more materials than engine lightmap pages overran the engine page tables: " + error);
        }
    }
    // A tangent the source vertex carries (an imported map) is kept by the bake: it is written across the vertex
    // normal with its own binormal sign, where the UVs give another direction. A carried tangent along the normal
    // gives no direction, so that vertex keeps the UV tangent like every vertex that carries none.
    {
        auto u = [](const std::vector<std::uint8_t> &b, std::size_t p) {
            return std::uint32_t(w(b, p)) | std::uint32_t(w(b, p + 2)) << 16;
        };
        auto row = [&](const bsp::Container &image, std::size_t index) {
            std::array<double, 3> out{};
            for (std::size_t n = 0; n < 3; ++n)
                out[n] = std::bit_cast<float>(u(image.lumps[0x1e].bytes, index * 12 + n * 4));
            return Vec3{out[0], out[1], out[2]};
        };
        auto packed = [&](const bsp::Container &image, std::size_t vertex) {
            return u(image.lumps[0x49].bytes, vertex * 32 + 28);
        };
        auto normal = [&](const bsp::Container &image, std::size_t vertex) {
            return row(image, u(image.lumps[0x49].bytes, vertex * 32 + 4));
        };
        // Corner 0 of chart 0 carries a tangent a quarter turn from the UV one, tilted toward the normal, with the
        // sign the UVs do not give. Corner 1 carries one along its normal.
        const bool uv_negative = (packed(baked, 0) & 0x80000000u) != 0;
        const float sign = uv_negative ? 1.f : -1.f;
        const auto turned = cross(normal(baked, 0), row(baked, packed(baked, 0) & 0x7fffffffu));
        const auto oblique = turned + normal(baked, 0) * .5, along = normal(baked, 1);
        auto carried_scene = compile_scene(document, compile);
        need(carried_scene.success && carried_scene.world_triangles.size() == scene.world_triangles.size(),
             "Baked fixture scene failed");
        auto &corners = carried_scene.world_triangles[info.charts[0].triangle].vertices;
        corners[0].tangent = {float(oblique.x), float(oblique.y), float(oblique.z), sign};
        corners[1].tangent = {float(along.x), float(along.y), float(along.z), sign};
        bsp::Container carried;
        bsp::GeometryInfo carried_geometry;
        BakedLightingInfo carried_info;
        need(bake_native_lighting(carried_scene, base, geometry, carried, carried_geometry, carried_info, error,
                                  options) &&
                 validate_baked_candidate(carried, error) &&
                 validate_baked_lighting(base, carried, carried_info, error),
             "Bake refused a source tangent: " + error);
        need(length(row(carried, packed(carried, 0) & 0x7fffffffu) - turned) < 1e-5 &&
                 bool(packed(carried, 0) & 0x80000000u) == !uv_negative,
             "Bake lost the tangent or binormal sign the source vertex carries");
        for (std::size_t vertex = 1; vertex < info.charts.size() * 3; ++vertex)
            need(packed(carried, vertex) == packed(baked, vertex) &&
                     row(carried, packed(carried, vertex) & 0x7fffffffu) ==
                         row(baked, packed(baked, vertex) & 0x7fffffffu),
                 "Bake changed the UV tangent of a vertex that carries no usable tangent");
    }
    auto corrupt = readback;
    corrupt.lumps[0x49].bytes[20] = 0xff;
    corrupt.lumps[0x49].bytes[21] = 0xff;
    corrupt.lumps[0x49].bytes[22] = 0xff;
    corrupt.lumps[0x49].bytes[23] = 0x7f;
    need(!validate_baked_candidate(corrupt, error), "Baked validator accepted nonfinite secondary UV");
    corrupt = readback;
    auto first_pixels = std::size_t(w(corrupt.lumps[0x53].bytes, 4)) * w(corrupt.lumps[0x53].bytes, 6);
    corrupt.lumps[0x62].bytes[first_pixels * 4] = 255;
    need(!validate_baked_candidate(corrupt, error), "Baked validator accepted unsupported directional channel");
    corrupt = readback;
    corrupt.lumps[0x69].bytes.clear();
    need(!validate_baked_candidate(corrupt, error),
         "Baked validator accepted1x1 fallback dimensions for a varying atlas");
    corrupt = readback;
    corrupt.lumps[0x69].bytes[0] = 0;
    need(!validate_baked_candidate(corrupt, error), "Baked validator accepted unverified realtime light IDs");
    corrupt = readback;
    corrupt.lumps[0x13].bytes.back() ^= 1;
    need(!validate_baked_lighting(base, corrupt, info, error), "Bake changed SOLID collision without rejection");
    std::atomic_bool cancel{true};
    options.cancel = &cancel;
    auto sentinel = readback;
    BakedLightingInfo sentinel_info;
    sentinel_info.samples = 999;
    auto sentinel_geometry = geometry;
    need(!bake_native_lighting(scene, base, geometry, sentinel, sentinel_geometry, sentinel_info, error, options) &&
             encoded(sentinel) == bytes && sentinel_info.samples == 999,
         "Cancelled bake partially published output");
    // One combined profile check covers both pre-existing native32 intervals and
    // atlaspage0: neither the water nor decal surface may acquire SOLID collision.
    DecalOptions decal_options;
    decal_options.material = "world/decal/sign_warning_yellow";
    decal_options.width = 16;
    decal_options.height = 16;
    TerrainMesh decal;
    need(generate_decal_mesh({64, 0, 0}, {0, 0, 1}, decal_options, decal, error) &&
             editor.add_terrain(decal, error) != 0,
         error);
    auto mixed_document = editor.document();
    ObjectId water_id{};
    need(make_water_volume(mixed_document, {{-96, -32, 0}, {-32, 32, 32}}, "world/water/water_dirty_01_depth_blend",
                           water_id, error),
         error);
    auto mixed_scene = compile_scene(mixed_document, compile);
    WaterDocumentInput water_input;
    need(mixed_scene.success && collect_water_volumes(mixed_document, water_input, error), error);
    bsp::Container mixed;
    bsp::GeometryInfo mixed_geometry;
    need(bsp::emit_geometry(mixed_scene, mixed, mixed_geometry, error) &&
             bsp::emit_single_cell_world(mixed_geometry, mixed, error) &&
             bsp::emit_entities(water_input.solid_document, mixed, sidecars, error),
         error);
    S3WaterProfileBindings bindings;
    WaterPipelineInfo water_info;
    need(make_s3_depth_blend_water_profile(mixed_scene, bindings, error) &&
             compile_water_pipeline(mixed_scene, mixed_geometry, mixed, bindings.meshes, bindings.opaque_row_words,
                                    water_info, error),
         error);
    bsp::DecalCompileInfo decal_info;
    need(bsp::append_decal_bsp(mixed_scene.decal_triangles, mixed, mixed_geometry, decal_info, error,
                               &water_info.partition),
         error);
    auto mixed_before = mixed;
    BakedLightingOptions mixed_options;
    mixed_options.luxel_size = 16;
    mixed_options.workers = 2;
    auto callback = make_candidate_baked_lighting_callback(mixed_options);
    bsp::CandidateBakedLightingOutput callback_output;
    need(callback(mixed_scene, mixed, mixed_geometry, callback_output, error, nullptr) &&
             validate_baked_candidate(mixed, error),
         error);
    need(callback_output.pages && callback_output.samples && callback_output.shadow_rays &&
             mixed.lumps[0x53].bytes.size() ==
                 mixed_before.lumps[0x53].bytes.size() + std::size_t(callback_output.pages) * 8 &&
             mixed.lumps[0x13].bytes == mixed_before.lumps[0x13].bytes &&
             mixed.lumps[0x24].bytes == mixed_before.lumps[0x24].bytes,
         "Mixed native bake changed collision/fluid rows or omitted actual atlas pages");
    need(std::equal(mixed_before.lumps[0x49].bytes.begin(), mixed_before.lumps[0x49].bytes.end(),
                    mixed.lumps[0x49].bytes.begin() + 24 * 3 * 32) &&
             std::equal(mixed_before.lumps[0x62].bytes.begin(), mixed_before.lumps[0x62].bytes.end(),
                        mixed.lumps[0x62].bytes.begin()),
         "Mixed bake modified existing water/decal vertices or fallback atlas");
    std::size_t probe_count = 0;
    need(callback_output.bake_probes(mixed_scene, {}, mixed, probe_count, error, nullptr) &&
             probe_count == mixed_scene.world_triangles.size(),
         error);
    auto mixed_bytes = encoded(mixed);
    need(bsp::parse_container(mixed_bytes, readback, error) && validate_baked_candidate(readback, error), error);
    auto damaged = readback;
    damaged.lumps[0x68].bytes[15] = 255;
    need(!validate_baked_candidate(damaged, error), "Baked candidate accepted an invalid world probe reference");
    // Use the shadow wall to distinguish two lighting origins; the markers force a tree split.
    bsp::StaticPropDictionary props;
    props.instances.resize(42);
    for (std::size_t i = 0; i < props.instances.size(); ++i)
        props.instances[i].lighting_origin = {i % 2 ? 64. : -64., double(i), 16};
    auto marked = scene;
    for (std::size_t i = 0; i < 42; ++i)
        marked.probe_markers.push_back({i % 2 ? 64. : -64., double(i), 24});
    auto lit = baked;
    need(callback_output.bake_probes(marked, props, lit, probe_count, error, nullptr), error);
    ApexLightProbeSet probes;
    std::vector<std::string> warnings;
    const auto &l = lit.lumps;
    need(apex_lightprobes_from_lumps(l[0x65].bytes, l[0x66].bytes, l[0x67].bytes, l[0x68].bytes, l[4].bytes, {},
                                     props.instances.size(), probes, warnings) &&
             warnings.empty() && probes.tree.size() > 1 && probes.prop_probe.size() == props.instances.size(),
         "Generated S3 probe readback failed");
    ModelInstanceGpu front{}, behind{};
    apex_probe_lighting(probes.probes.at(probes.prop_probe[0]), front);
    apex_probe_lighting(probes.probes.at(probes.prop_probe[1]), behind);
    need(front.sh[0][2] > front.sh[1][2] && front.sh[1][2] > 0 && behind.sh[0][2] == 0 &&
             std::abs(behind.sh[0][3] - mixed_options.ambient) < .0002,
         "Probe color, shadow or ambient mismatch");
    const float pos[] = {-64, 0, 16};
    const auto ref = apex_lightprobe_lookup(probes, pos);
    // As in retail maps, the lookup of moving models holds the space around them, not the probes static props name.
    need(ref >= 0 && probes.refs.at(ref).origin[2] == 24.f, "Probe lookup lost the nearest marker");
    for (const auto &listed : probes.refs)
        need(std::find(probes.prop_probe.begin(), probes.prop_probe.end(), listed.probe) ==
                 probes.prop_probe.end(),
             "Probe lookup holds the probe of a static prop");
    // A prop whose lighting origin is below the ground takes the light of the space it fills.
    bsp::StaticPropDictionary sunk;
    sunk.instances.resize(1);
    sunk.instances[0].lighting_origin = {-64, 0, -4};
    sunk.instances[0].light_space =
        CompileLightSpace{{-64, 0, -4}, {-64, 0, 16}, {Vec3{16, 0, 0}, Vec3{0, 16, 0}, Vec3{0, 0, 20}}};
    auto sunk_image = baked;
    need(callback_output.bake_probes(scene, sunk, sunk_image, probe_count, error, nullptr), error);
    const auto &k = sunk_image.lumps;
    ApexLightProbeSet sunk_probes;
    need(apex_lightprobes_from_lumps(k[0x65].bytes, k[0x66].bytes, k[0x67].bytes, k[0x68].bytes, k[4].bytes, {}, 1,
                                     sunk_probes, warnings) &&
             warnings.empty(),
         "Sunk prop probe readback failed");
    ModelInstanceGpu sunk_light{};
    apex_probe_lighting(sunk_probes.probes.at(sunk_probes.prop_probe.at(0)), sunk_light);
    need(sunk_light.sh[0][3] > 2 * mixed_options.ambient || sunk_light.sh[0][2] > 2 * mixed_options.ambient,
         "A model with its lighting origin below the ground is black");
    // The wall shades part of the floor from a low sun: a model on either side must find a probe that knows it.
    auto sunny = scene;
    sunny.sun.enabled = true;
    sunny.sun.direction = normalized(Vec3{-1, 0, 1});
    auto day = baked;
    need(callback_output.bake_probes(sunny, {}, day, probe_count, error, nullptr) &&
             probe_count > sunny.world_triangles.size(),
         "Sun shadow edge added no probes: " + error);
    const auto &s = day.lumps;
    need(apex_lightprobes_from_lumps(s[0x65].bytes, s[0x66].bytes, s[0x67].bytes, s[0x68].bytes, s[4].bytes, {}, 0,
                                     probes, warnings) &&
             warnings.empty(),
         "Refined probe readback failed");
    for (const float x : {-60.f, 60.f})
    {
        const bool lit_by_sun = x < 0;
        const float at[] = {x, 0, 1};
        const auto nearest = apex_lightprobe_lookup(probes, at);
        need(nearest >= 0 && (probes.probes.at(probes.refs.at(nearest).probe).sky[3] > 0) == lit_by_sun,
             "Nearest probe has the wrong sun visibility");
    }
    // A model lit from a shaded point but standing partly in the sun has its own probe there, and that one knows the sun.
    sunny.lit_models.push_back({{8, 0, 1}, {0, 0, 1}, {Vec3{64, 0, 0}, Vec3{0, 1, 0}, Vec3{0, 0, .5}}});
    auto model_day = baked;
    need(callback_output.bake_probes(sunny, {}, model_day, probe_count, error, nullptr), error);
    const auto &m = model_day.lumps;
    need(apex_lightprobes_from_lumps(m[0x65].bytes, m[0x66].bytes, m[0x67].bytes, m[0x68].bytes, m[4].bytes, {}, 0,
                                     probes, warnings) &&
             warnings.empty(),
         "Model probe readback failed");
    const float model_at[] = {8, 0, 1};
    const auto own = apex_lightprobe_lookup(probes, model_at);
    need(own >= 0 && probes.refs.at(own).origin[0] == 8.f && probes.refs.at(own).origin[2] == 1.f &&
             probes.probes.at(probes.refs.at(own).probe).sky[3] > 0,
         "A placed model is not lit from its own probe");
}
}
