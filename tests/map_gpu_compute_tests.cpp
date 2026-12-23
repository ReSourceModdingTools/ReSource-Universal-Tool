// Original authored fixtures, executed through the integrated diagnostic CLI.
#include "modules/ReBuild/map_gpu_compute.hpp"
#include "modules/ReBuild/map_gpu_surface.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace rsr::map
{
namespace
{
void need(bool good, const char *why)
{
    if (!good)
        throw std::runtime_error(why);
}
void need(bool passed, const std::string &text)
{
    if (!passed)
        need(false, text.c_str());
}
CompileResult fixture(bool preview)
{
    Editor editor;
    editor.add_box({-16, -16, -8}, {16, 16, 0}, "test/floor");
    editor.add_box({-4, -4, 8}, {4, 4, 16}, "test/occluder");
    auto nearest = editor.add_point_entity("light", {0, 0, 24});
    auto visible = editor.add_point_entity("light", {64, 0, 24});
    auto below = editor.add_point_entity("light", {0, 0, -64});
    need(editor.set_entity_property(nearest, "_light", "255 0 0 500"), "GPU fixture light properties failed");
    need(editor.set_entity_property(visible, "_light", "64 128 255 400"),
         "GPU fixture visible light properties failed");
    need(editor.set_entity_property(below, "_light", "255 255 255 200"), "GPU fixture below light properties failed");
    // One light per falloff: half bright, inverse square and no range.
    need(editor.set_entity_property(nearest, "_zero_percent_distance", "300") &&
             editor.set_entity_property(visible, "_zero_percent_distance", "512") &&
             editor.set_entity_property(visible, "_pbr_falloff", "1"),
         "GPU fixture light ranges failed");
    CompileOptions options;
    options.workers = 1;
    options.preview_lighting = preview;
    options.plan_lightmap_charts = false;
    auto result = compile_scene(editor.document(), options);
    need(result.success, "GPU authored fixture compile failed");
    return result;
}
}
void test_map_gpu_compute()
{
    const auto source = fixture(false), reference = fixture(true);
    MapGpuComputeOptions options;
    options.timeout_ms = 30000;
    MapGpuLightingResult result;
    std::string error;
    need(compute_map_preview_lighting_gpu(source, options, result, error), error);
    need(result.vendor_id != 0 && result.samples.size() == source.world_triangles.size() && result.dispatches > 0,
         "Hardware GPU test did not dispatch every receiver");
    bool nonzero = false, farther_visible = false, accumulated = false;
    for (std::size_t i = 0; i < result.samples.size(); ++i)
    {
        auto &gpu = result.samples[i];
        auto &cpu = reference.world_triangles[i];
        need(gpu.nearest_light == cpu.nearest_light, "GPU nearest-visible light differs from CPU reference");
        farther_visible |= gpu.nearest_light == 1;
        // Light 0 is pure red, so green on its receivers comes from another light.
        accumulated |= gpu.nearest_light == 0 && gpu.color[0] > 0 && gpu.color[1] > 0;
        for (std::size_t c = 0; c < 3; ++c)
        {
            need(std::abs(gpu.color[c] - cpu.preview_light[c]) <= .002f * std::max(1.f, std::abs(cpu.preview_light[c])),
                 "GPU preview energy exceeds float tolerance");
            nonzero |= gpu.color[c] > 0;
        }
        need(source.world_triangles[i].nearest_light == std::numeric_limits<std::size_t>::max() &&
                 source.world_triangles[i].preview_light == std::array<float, 3>{},
             "GPU preview mutated its immutable scene input");
    }
    need(nonzero && farther_visible && accumulated,
         "GPU fixture did not exercise energy, an occluded nearer light and the sum of 2 lights");
    const auto old_count = result.samples.size();
    const auto old_first = result.samples.front().color;
    // timeout_ms 0 means no wall-clock deadline; cancellation and device removal still end the job.
    auto bad = options;
    bad.timeout_ms = 0;
    MapGpuLightingResult unbounded;
    need(compute_map_preview_lighting_gpu(source, bad, unbounded, error) && unbounded.samples.size() == old_count,
         "GPU unbounded-deadline dispatch failed");
    auto malformed = source;
    malformed.collision_bvh[0].childType0 = 0;
    malformed.collision_bvh[0].index0 = 0;
    need(!compute_map_preview_lighting_gpu(malformed, options, result, error),
         "GPU visibility tree cycle guard failed");
    malformed = source;
    malformed.lights[0].position.x = std::numeric_limits<double>::quiet_NaN();
    need(!compute_map_preview_lighting_gpu(malformed, options, result, error), "GPU nonfinite light guard failed");
    std::atomic_bool cancelled{true};
    bad = options;
    bad.cancel = &cancelled;
    need(!compute_map_preview_lighting_gpu(source, bad, result, error) && error.find("cancelled") != std::string::npos,
         "GPU pre-dispatch cancellation failed");
    need(result.samples.size() == old_count && result.samples.front().color == old_first,
         "GPU refusal partially changed staged output");
    Editor grouped;
    for (int i = 0; i < 32; ++i)
        need(grouped.add_box({double(i * 32), 0, -8}, {double(i * 32 + 16), 16, 0}, "test/grouped") != 0,
             "GPU grouped fixture construction failed");
    grouped.add_point_entity("light", {0, 0, 64});
    CompileOptions compile;
    compile.workers = 1;
    compile.preview_lighting = false;
    compile.plan_lightmap_charts = false;
    auto grouped_scene = compile_scene(grouped.document(), compile);
    need(grouped_scene.success, "GPU grouped fixture compile failed");
    auto grouped_reference = grouped_scene;
    need(compute_map_preview_lighting_cpu(grouped_reference, compile, error), error);
    MapGpuLightingResult grouped_result;
    need(compute_map_preview_lighting_gpu(grouped_scene, options, grouped_result, error), error);
    need(grouped_result.dispatches == 2 && grouped_result.completion_waits == 1 &&
             grouped_result.max_in_flight_dispatches == 2,
         "GPU light batches still stall once per dispatch or exceed grouping cap");
    for (std::size_t i = 0; i < grouped_result.samples.size(); ++i)
    {
        const auto &gpu = grouped_result.samples[i];
        const auto &cpu = grouped_reference.world_triangles[i];
        need(gpu.nearest_light == cpu.nearest_light, "Grouped GPU dispatch changed nearest-light output");
        for (std::size_t c = 0; c < 3; ++c)
            need(std::abs(gpu.color[c] - cpu.preview_light[c]) <= .002f * std::max(1.f, std::abs(cpu.preview_light[c])),
                 "Grouped GPU dispatch changed lighting energy");
    }
    // Bake visibility: a trace whose rays were queued behind the trace before it, and one that follows a trace whose
    // queued rays are never asked for, give the states of traces made alone.
    {
        const auto tree = make_ray_tree(source);
        need(!tree.collision_bvh.empty(), "GPU visibility fixture has no shadow casters");
        std::vector<MapVisibilitySource> lamps;
        for (const auto &light : source.lights)
            lamps.push_back({light.position, false});
        lamps.push_back({{0, 0, 1}, true});
        const auto visibility = MapGpuVisibility::create(source, tree, lamps, options, error);
        need(visibility != nullptr, error);
        const auto none = std::uint32_t(source.world_triangles.size());
        std::vector<MapVisibilitySample> first, second;
        for (std::size_t i = 0; i < source.world_triangles.size(); ++i)
        {
            const auto &corners = source.world_triangles[i].vertices;
            const Vec3 middle = (corners[0].position + corners[1].position + corners[2].position) * (1. / 3);
            (i % 2 ? first : second).push_back({middle + corners[0].normal * .5, corners[0].normal, none});
        }
        need(!first.empty() && !second.empty(), "GPU visibility fixture needs 2 sets of samples");
        std::vector<std::uint8_t> alone_first, alone_second, queued_first, queued_second, again;
        need(visibility->trace(first, alone_first, error), error);
        need(visibility->trace(second, alone_second, error), error);
        need(visibility->trace(first, queued_first, error, &second), error);
        need(visibility->trace(second, queued_second, error, &first), error);
        need(visibility->trace(second, again, error), error); // the queued rays of `first` are not asked for
        need(alone_first.size() == first.size() * lamps.size() && alone_second.size() == second.size() * lamps.size(),
             "GPU visibility returned the wrong number of states");
        need(queued_first == alone_first && queued_second == alone_second && again == alone_second,
             "Queued GPU visibility traces changed their states");
        const auto counted = visibility->counters();
        need(counted.traces == 5 && counted.dispatches >= 5 &&
                 counted.rays == (2 * first.size() + 3 * second.size()) * lamps.size(),
             "GPU visibility counters do not match the traces made");
    }
    // Surface light: a gather finished with what the GPU found for its listed rays is the gather of the CPU alone.
    // An adapter that cannot hold the shape leaves the CPU path, which has its own tests.
    {
        ParallelOptions crew;
        const SurfaceLight surface(source, crew);
        std::string why;
        std::unique_ptr<MapGpuSurfaceRays> listed;
        if (auto shape = MapGpuSurfaceScene::create(surface, options, why))
            listed = MapGpuSurfaceRays::create(std::move(shape), MapGpuSurfaceRays::Kind::rays, {}, options, why);
        if (listed)
        {
            constexpr std::size_t each = SurfaceLight::directions;
            std::vector<std::pair<Vec3, Vec3>> points; // where, and the normal there
            for (const auto &triangle : source.world_triangles)
            {
                const auto &corners = triangle.vertices;
                const Vec3 middle = (corners[0].position + corners[1].position + corners[2].position) * (1. / 3);
                points.push_back({middle + corners[0].normal * .5, corners[0].normal});
            }
            need(!points.empty() && points.size() <= listed->max_batch_samples() / each,
                 "GPU surface fixture does not fit 1 trace");
            std::vector<SurfaceLight::SurfaceRay> rays(points.size() * each);
            for (std::size_t i = 0; i < points.size(); ++i)
                surface.gather_rays(points[i].first, points[i].second, std::span(rays).subspan(i * each, each));
            std::vector<MapSurfaceRay> asked; // the tracer's ray type, with the same fields
            asked.reserve(rays.size());
            for (const auto &ray : rays)
                asked.push_back({ray.from, ray.direction, ray.number, ray.own, ray.cull});
            std::vector<SurfaceLight::Met> met(rays.size());
            need(listed->closest(asked, met, why), why);
            need(listed->rays() == rays.size() && listed->known() > 0, "GPU surface rays proved none of the fixture");
            for (std::size_t i = 0; i < points.size(); ++i)
            {
                const auto alone = surface.gather(points[i].first, points[i].second);
                const auto through = surface.gather(
                    points[i].first, points[i].second, std::span<const SurfaceLight::Met>(met).subspan(i * each, each));
                need(alone.light == through.light && alone.nearness == through.nearness &&
                         alone.inside == through.inside && alone.bands == through.bands,
                     "Surface light gathered with GPU rays differs from the CPU gather");
            }
        }
    }
}
}
