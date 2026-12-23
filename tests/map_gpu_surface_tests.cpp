// Original authored fixtures, executed through the integrated diagnostic CLI.
#include "modules/ReBuild/map_gpu_surface.hpp"
#include "formats/map_baked_lighting.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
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
}
// Every ray the GPU answers has the answer SurfaceLight finds itself, and what the GPU leaves open changes nothing.
void test_map_gpu_surface()
{
    // A lit yard: a floor, 2 walls, a pillar whose material is half cut out, and 2 placed boards. The level board
    // lets nothing through and is seen from both sides; the turned, scaled one is half cut out and seen from below.
    Editor editor;
    editor.add_box({-128, -128, -16}, {128, 128, 0}, "author/stone");
    editor.add_box({112, -128, 0}, {128, 128, 128}, "author/wall");
    editor.add_box({-128, 112, 0}, {112, 128, 96}, "author/wall");
    editor.add_box({-24, -24, 0}, {24, 24, 72}, "author/grate");
    editor.set_entity_property(editor.add_point_entity("light", {32, 0, 96}), "_light", "255 255 255 255");
    const auto document = editor.document();
    CompileOptions compile;
    compile.plan_lightmap_charts = false;
    auto scene = compile_scene(document, compile);
    need(scene.success, "GPU surface fixture compile failed");
    for (auto &material : scene.materials)
        material.color = material.name.ends_with("grate")  ? CompileSurfaceColor{{.5f, .5f, .5f}, .5f, true}
                         : material.name.ends_with("wall") ? CompileSurfaceColor{{.8f, .7f, .02f}}
                                                           : CompileSurfaceColor{{.5f, .5f, .5f}};
    scene.sun.ambient = {.2, .2, .2};
    CompileModelSurface board;
    board.triangles = {{{{-48, -48, 0}, {48, -48, 0}, {48, 48, 0}}}, {{{-48, -48, 0}, {48, 48, 0}, {-48, 48, 0}}}};
    board.skins = {std::vector<CompileSurfaceColor>(2, CompileSurfaceColor{{.8f, .05f, .05f}, 1, true}),
                   std::vector<CompileSurfaceColor>(2, CompileSurfaceColor{{.1f, .6f, .1f}, .5f, false})};
    scene.model_surfaces.push_back(board);
    CompileModelInstance level;
    level.entity = 9000;
    level.origin = {-64, 0, 32};
    level.axes = {Vec3{1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, 0, 1}};
    scene.model_instances.push_back(level);
    const double turn = .6, tilt = .35;
    const Vec3 x{std::cos(turn), std::sin(turn), 0},
        z{-std::sin(turn) * std::sin(tilt), std::cos(turn) * std::sin(tilt), std::cos(tilt)},
        y{z.y * x.z - z.z * x.y, z.z * x.x - z.x * x.z, z.x * x.y - z.y * x.x};
    CompileModelInstance turned;
    turned.entity = 9001;
    turned.skin = 1;
    turned.origin = {40, -72, 56};
    turned.axes = {x, y * -1., z * -1.}; // its front faces down
    turned.scale = .75;
    scene.model_instances.push_back(turned);
    bsp::Container base, image;
    bsp::GeometryInfo geometry, baked_geometry;
    std::vector<bsp::EntitySidecar> sidecars;
    BakedLightingInfo info;
    BakedLightingOptions options;
    options.luxel_size = 16;
    options.ambient = .02;
    std::string error;
    need(bsp::emit_geometry(scene, base, geometry, error) && bsp::emit_single_cell_world(geometry, base, error) &&
             bsp::emit_entities(document, base, sidecars, error) &&
             bake_native_lighting(scene, base, geometry, image, baked_geometry, info, error, options),
         error);
    need(info.surface_light && info.bounces > 0, "GPU surface fixture has no light from surfaces");
    const SurfaceLight &surface = *info.surface_light;
    const std::uint32_t own = surface.instance(9000);
    need(own != SurfaceLight::none && surface.instance(9001) != SurfaceLight::none,
         "GPU surface fixture lost a placed model");

    // Points in the open, in the pillar, in a wall, just above the floor, on and under the boards.
    std::vector<MapVisibilitySample> samples;
    for (double px = -120; px <= 120; px += 40)
        for (double py = -120; py <= 120; py += 40)
            for (const double pz : {.01, 4., 40., 76., 112.})
                samples.push_back({{px + pz * .013, py - pz * .007, pz}, {}, 0, SurfaceLight::none});
    samples.push_back({{-64, 0, 32}, {}, 0, own});
    samples.push_back({{-64, 0, 32}, {}, 0, SurfaceLight::none});
    samples.push_back({{-64, 0, 31}, {}, 0, SurfaceLight::none});
    samples.push_back({{0, 0, 36}, {}, 0, SurfaceLight::none});
    samples.push_back({{40, -72, 56}, {}, 0, surface.instance(9001)});
    samples.push_back({{40, -72, 30}, {}, 0, SurfaceLight::none});
    // A point the GPU cannot trace from: all of its rays stay open.
    samples.push_back({{std::numeric_limits<double>::quiet_NaN(), 0, 0}, {}, 0, SurfaceLight::none});
    const std::size_t untraced = samples.size() - 1;
    // Straight up, level, and directions over the upper half as the bake spreads them.
    std::vector<Vec3> sky{{0, 0, 1}, {1, 0, 0}};
    for (std::size_t i = 0; i < 16; ++i)
    {
        const double height = (double(i) + .5) / 16, ring = std::sqrt(1 - height * height),
                     angle = 3.14159265358979323846 * (3 - std::sqrt(5.)) * double(i);
        sky.push_back({ring * std::cos(angle), ring * std::sin(angle), height});
    }

    MapGpuComputeOptions gpu_options;
    gpu_options.timeout_ms = 30000;
    const auto gpu_scene = MapGpuSurfaceScene::create(surface, gpu_options, error);
    if (!gpu_scene)
    {
        // No adapter that can trace these rays. A bake then traces them on the CPU and says why.
        need(!error.empty(), "GPU surface scene failed without a reason");
        return;
    }
    need(gpu_scene->has_models() && gpu_scene->resident_bytes() > 0, "GPU surface scene lost its placed models");
    // Results of every sample, `spare` bytes apart.
    const auto trace = [&](MapGpuSurfaceRays::Kind kind, std::span<const Vec3> ways, const std::string &name,
                           std::size_t spare) {
        auto rays = MapGpuSurfaceRays::create(gpu_scene, kind, ways, gpu_options, error);
        need(bool(rays), error);
        const std::size_t bytes = rays->directions() * rays->ray_bytes(), stride = bytes + spare,
                          count = samples.size();
        need(count <= rays->max_batch_samples(), "GPU " + name + " batch is smaller than the fixture");
        constexpr std::uint8_t mark = 0xee;
        std::vector<std::uint8_t> out(count * stride, mark), again(count * stride, mark);
        need(rays->trace(samples, out.data(), stride, error), error);
        // The same samples in another order, through the buffers of the first call, get the same answers.
        const std::vector<MapVisibilitySample> reversed(samples.rbegin(), samples.rend());
        need(rays->trace(reversed, again.data(), stride, error), error);
        for (std::size_t i = 0; i < count; ++i)
        {
            const auto first = out.begin() + std::ptrdiff_t(i * stride),
                       second = again.begin() + std::ptrdiff_t((count - 1 - i) * stride);
            need(std::equal(first, first + std::ptrdiff_t(bytes), second),
                 "GPU " + name + " rays depend on the batch they are traced in");
            need(std::all_of(first + std::ptrdiff_t(bytes), first + std::ptrdiff_t(stride),
                             [&](std::uint8_t value) { return value == mark; }),
                 "GPU " + name + " rays wrote past their sample");
        }
        need(rays->rays() == 2 * count * rays->directions(), "GPU " + name + " rays were miscounted");
        need(rays->known() * 2 > rays->rays(), "The GPU answered less than half of the " + name + " rays");
        return out;
    };
    constexpr std::size_t around_spare = 8,
                          around_stride = SurfaceLight::directions * sizeof(SurfaceLight::Met) + around_spare;
    const auto around = trace(MapGpuSurfaceRays::Kind::around, {}, "surface", around_spare);
    {
        std::array<std::size_t, 4> seen{};
        for (std::size_t i = 0; i < samples.size(); ++i)
        {
            std::array<SurfaceLight::Met, SurfaceLight::directions> met;
            std::memcpy(met.data(), around.data() + i * around_stride, sizeof(met));
            if (i == untraced)
            {
                need(std::all_of(met.begin(), met.end(),
                                 [](const SurfaceLight::Met &m) { return m.what == SurfaceLight::Met::unknown; }),
                     "The GPU answered surface rays of a point it cannot trace from");
                continue;
            }
            for (const auto &m : met)
                ++seen[m.what & 3];
            const auto plain = surface.all_around(samples[i].origin, samples[i].own),
                       hinted = surface.all_around(samples[i].origin, samples[i].own, met);
            need(plain.inside == hinted.inside && plain.bands == hinted.bands,
                 "GPU surface rays changed the light around a point");
        }
        need(seen[SurfaceLight::Met::nothing] && seen[SurfaceLight::Met::world] && seen[SurfaceLight::Met::placed],
             "GPU surface fixture did not meet the sky, the world and a placed model");
    }
    {
        const auto out = trace(MapGpuSurfaceRays::Kind::inside, {}, "side", 0);
        constexpr std::size_t directions = SurfaceLight::directions;
        std::array<std::size_t, 3> seen{};
        for (std::size_t i = 0; i < samples.size(); ++i)
            for (std::size_t k = 0; k < directions; ++k)
            {
                const std::uint8_t side = out[i * directions + k];
                need(i != untraced || side == SurfaceLight::side_unknown,
                     "The GPU answered side rays of a point it cannot trace from");
                if (side == SurfaceLight::side_unknown)
                    continue;
                ++seen[side];
                // The other directions vote half for a solid and 1 less against, so this one decides.
                std::array<std::uint8_t, directions> vote;
                for (std::size_t j = 0; j < directions; ++j)
                    vote[j] = j == k                              ? std::uint8_t(SurfaceLight::side_unknown)
                              : (j < k ? j : j - 1) < directions / 2 ? std::uint8_t(SurfaceLight::side_behind)
                                                                     : std::uint8_t(SurfaceLight::side_front);
                need(surface.inside(samples[i].origin, vote) == (side == SurfaceLight::side_behind),
                     "A GPU side ray differs from the CPU's");
            }
        need(seen[SurfaceLight::side_front] && seen[SurfaceLight::side_behind],
             "GPU side fixture did not meet surfaces from both sides");
    }
    {
        constexpr std::size_t spare = 3;
        const auto out = trace(MapGpuSurfaceRays::Kind::shade, sky, "sky shade", spare);
        const std::size_t stride = sky.size() + spare;
        std::array<std::size_t, 4> seen{};
        for (std::size_t i = 0; i < samples.size(); ++i)
            for (std::size_t k = 0; k < sky.size(); ++k)
            {
                const std::uint8_t found = out[i * stride + k];
                need(i != untraced || found == SurfaceLight::shade_unknown,
                     "The GPU answered sky shade rays of a point it cannot trace from");
                if (i == untraced)
                    continue;
                ++seen[found];
                const std::span<const Vec3> way(&sky[k], 1);
                const auto plain = surface.sky_shade(samples[i].origin, {}, way, samples[i].own),
                           hinted = surface.sky_shade(samples[i].origin, {}, way, samples[i].own, 0, {&found, 1});
                need(plain == hinted, "GPU sky shade rays changed the sky of a point");
                need(found != SurfaceLight::shade_none || plain == Vec3{},
                     "The GPU found no shade where the CPU finds some");
                need(found != SurfaceLight::shade_full || plain == sky[k] * 2.,
                     "The GPU found full shade where the CPU does not");
            }
        need(seen[SurfaceLight::shade_none] && seen[SurfaceLight::shade_open] && seen[SurfaceLight::shade_full],
             "GPU sky shade fixture did not meet open sky, a cut out model and a model that lets nothing through");
    }
    {
        // Rays listed 1 by 1. Those of the samples above come back as from the kernel that takes whole samples.
        auto rays = MapGpuSurfaceRays::create(gpu_scene, MapGpuSurfaceRays::Kind::rays, {}, gpu_options, error);
        need(bool(rays), error);
        need(rays->directions() == 1 && rays->ray_bytes() == sizeof(SurfaceLight::Met),
             "GPU listed rays have another layout");
        const auto sphere = surface.shape().sphere;
        need(sphere.size() == SurfaceLight::directions, "Surface shape lost its directions");
        std::vector<MapSurfaceRay> list;
        for (const auto &sample : samples)
            for (std::size_t k = 0; k < sphere.size(); ++k)
                list.push_back({sample.origin, sphere[k], std::uint32_t(k), sample.own, true});
        need(list.size() <= rays->max_batch_samples(), "GPU listed ray batch is smaller than the fixture");
        std::vector<SurfaceLight::Met> met(list.size());
        need(rays->closest(list, met, error), error);
        for (std::size_t i = 0; i < samples.size(); ++i)
            need(!std::memcmp(met.data() + i * sphere.size(), around.data() + i * around_stride,
                              sphere.size() * sizeof(SurfaceLight::Met)),
                 "GPU rays listed 1 by 1 differ from the same rays of a sample");
        need(rays->rays() == list.size(), "GPU listed rays were miscounted");
        // Straight down on the back of the turned board and straight up at its front, off the edge its 2 triangles
        // share, with and without passing surfaces seen from 1 side. The board is half cut out: which of the numbered
        // rays it stops is the same from both sides.
        const std::uint32_t cut_out = SurfaceLight::Met::placed | surface.instance(9001) << 2;
        const Vec3 on{turned.origin.x + 10 * x.x, turned.origin.y + 10 * x.y, turned.origin.z};
        list.clear();
        for (std::uint32_t k = 0; k < SurfaceLight::directions; ++k)
            for (const bool cull : {true, false})
            {
                list.push_back({{on.x, on.y, on.z + 54}, {0, 0, -1}, k, SurfaceLight::none, cull});
                list.push_back({{on.x, on.y, on.z - 36}, {0, 0, 1}, k, SurfaceLight::none, cull});
            }
        met.assign(list.size(), {});
        need(rays->closest(list, met, error), error);
        const auto known = [](const SurfaceLight::Met &m) { return m.what != SurfaceLight::Met::unknown; };
        const auto same = [](const SurfaceLight::Met &a, const SurfaceLight::Met &b) {
            return a.what == b.what && a.triangle == b.triangle;
        };
        std::size_t stopped = 0, passed = 0;
        for (std::size_t k = 0; k < SurfaceLight::directions; ++k)
        {
            const auto &down_passing = met[k * 4], &up_passing = met[k * 4 + 1], &down = met[k * 4 + 2],
                       &up = met[k * 4 + 3];
            need(!known(down_passing) || down_passing.what == SurfaceLight::Met::world,
                 "A GPU ray met a surface seen from 1 side from behind");
            need(!known(up) || up.what == cut_out || up.what == SurfaceLight::Met::nothing,
                 "A GPU ray under the turned board met something else than the board or the sky");
            need(!known(up) || !known(up_passing) || same(up, up_passing),
                 "A GPU ray at the front of a surface depends on what it passes from behind");
            need(!known(down) || down.what == cut_out || !known(down_passing) || same(down, down_passing),
                 "A GPU ray through a cut out surface met something else than the ray that passes it");
            need(!known(down) || !known(up) || (down.what == cut_out) == (up.what == cut_out),
                 "A cut out surface stops other GPU rays from behind than from the front");
            stopped += known(down) && down.what == cut_out;
            passed += known(down) && down.what != cut_out;
        }
        need(stopped && passed, "GPU listed ray fixture did not meet a cut out surface from behind both ways");
    }
}
}
