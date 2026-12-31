// Original scene-lighting compiler. Layout and transfer are described
// in docs/map-editor-baked-lighting.md; no third-party implementation is used.
#include "formats/map_baked_lighting.hpp"
#include "foundation/job_log.hpp"
#include "formats/map_lighting_volumes.hpp"
#include "modules/ReBuild/map_baked_bounce.hpp"
#include "modules/ReBuild/map_baked_cache.hpp"
#include "modules/ReBuild/map_water_atlas.hpp"
#include "modules/ReBuild/map_water_vertex.hpp"
#include "modules/ReBuild/map_water_candidate_validate.hpp"
#include "foundation/map_parallel_sort.hpp"
#include <string_view>
#include <map>
#include <numeric>
#if __has_include("modules/ReBuild/map_compiler/original_helpers/apex_lighting_patch.h")
#include "modules/ReBuild/map_compiler/original_helpers/apex_lighting_patch.h"
#else
// Standalone lighting builds may omit the optional chart planner. Preserve
// input order and reserve both gutters when placing charts on each shelf.
namespace ApexLightingPatch
{
struct ChartRect
{
    int x, y, width, height;
};
static bool packCharts(std::vector<ChartRect> &charts, int limit, int gutter, int &width, int &height)
{
    int x = 0, y = 0;
    width = height = 0;
    for (auto &chart : charts)
    {
        const int w = chart.width + 2 * gutter, h = chart.height + 2 * gutter;
        if (x + w > limit)
        {
            x = 0;
            y = height;
        }
        if (w > limit || y + h > limit)
            return false;
        chart.x = x + gutter;
        chart.y = y + gutter;
        x += w;
        if (x > width)
            width = x;
        if (y + h > height)
            height = y + h;
    }
    return true;
}
}
#endif
#include "modules/ReBuild/map_apex_lightprobes.hpp"
#include "foundation/map_apex_worldlights.hpp"
#include "modules/ReBuild/map_lightmap_format.hpp"
#include "modules/ReBuild/map_gpu_compute.hpp"
#include "modules/ReBuild/map_gpu_surface.hpp"
#include "foundation/load_trace.hpp"
#include "rb_compile_lumps_s3.hpp"
#include <atomic>
#include <condition_variable>
#include <deque>
#include <execution>
#include <future>
#include <functional>
#include <mutex>
#include <new>
#include <emmintrin.h>
#include <thread>
#include <fstream>
#include <limits>
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <memory>
#include <unordered_map>
#include <type_traits>
namespace rsr::map
{
namespace
{
using Bytes = std::vector<std::uint8_t>;
// A literal costs nothing while the check passes; a string is read only after the check has filled it.
void need(bool value, const char *why)
{
    if (!value)
        throw std::runtime_error(std::string(why));
}
void need(bool value, const std::string &why)
{
    if (!value)
        throw std::runtime_error(std::string(why));
}
std::uint16_t w(const Bytes &b, std::size_t p)
{
    return std::uint16_t(b.at(p)) | std::uint16_t(b.at(p + 1)) << 8;
}
std::uint32_t d(const Bytes &b, std::size_t p)
{
    return w(b, p) | (std::uint32_t(w(b, p + 2)) << 16);
}
float f(const Bytes &b, std::size_t p)
{
    return std::bit_cast<float>(d(b, p));
}
void put(Bytes &b, std::size_t p, std::uint32_t value, unsigned n = 4)
{
    for (unsigned j = 0; j < n; ++j)
        b.at(p + j) = std::uint8_t(value >> (j * 8));
}
void add(Bytes &b, std::uint32_t value)
{
    for (unsigned j = 0; j < 4; ++j)
        b.push_back(std::uint8_t(value >> (j * 8)));
}
void point(Bytes &b, Vec3 v)
{
    for (double x : {v.x, v.y, v.z})
        add(b, std::bit_cast<std::uint32_t>(float(x)));
}
Vec3 point(const Bytes &b, std::size_t p)
{
    return {f(b, p), f(b, p + 4), f(b, p + 8)};
}
double srgb(double x)
{
    return x <= .0031308 ? 12.92 * x : 1.055 * std::pow(x, 1 / 2.4) - .055;
}
double linear(double x)
{
    return x <= .04045 ? x / 12.92 : std::pow((x + .055) / 1.055, 2.4);
}
// Vec3 arithmetic of the shadow-ray test, defined here so the compiler can put it in the test: the operators of Vec3
// are in another translation unit, and calling one costs more than what it computes. The same operations in the same
// order, so every result keeps its bits.
inline double dot3(const Vec3 &a, const Vec3 &b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
inline Vec3 cross3(const Vec3 &a, const Vec3 &b)
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline Vec3 minus(const Vec3 &a, const Vec3 &b)
{
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}
// Shadow-ray view of the scene: only the triangle origin and edges, computed once
// with the same double arithmetic the per-test path used, packed so a leaf test
// touches one record instead of three full CompileVertex rows.
struct RayTriangle
{
    Vec3 a, e1, e2;
};
// 4 child boxes of a ray tree node, tested together. Floats are enough to choose what to visit: every box has 1 quantum of
// room and float rounding stays under a hundredth of a quantum at any map size, since the quantum grows with the map.
// A node is 2 cache lines long and starts on one, so a visit never loads a third.
struct alignas(std::hardware_destructive_interference_size) RayNode
{
    __m128 low[3], high[3];
    std::uint32_t child[4];
    int type[4];
};
static_assert(sizeof(RayNode) % std::hardware_destructive_interference_size == 0);
std::atomic<std::uint64_t> ray_scene_serial{0};
struct RayScene
{
    const CompileResult &scene;
    MapRayTree tree;
    std::vector<RayNode> nodes;
    std::vector<std::uint8_t> loose; // triangles of no convex brush
    std::vector<RayTriangle> triangles;
    static constexpr std::uint32_t solid = 0xffffffffu;
    std::vector<std::uint32_t> mask; // per triangle its place in masked, or solid; empty when nothing is see-through
    std::vector<MaskedTriangle> masked;
    std::size_t sources{};
    std::uint64_t id{};
    // workers: the cores that build it. Nothing in it depends on them.
    RayScene(const CompileResult &source, std::size_t source_count, const ParallelOptions &workers)
        : scene(source), tree(make_ray_tree(source, workers)), sources(source_count),
          id(ray_scene_serial.fetch_add(1, std::memory_order_relaxed) + 1)
    {
        triangles.resize(source.world_triangles.size());
        loose.resize(source.world_triangles.size());
        nodes.resize(tree.collision_bvh.size());
        const auto finish = [](const ParallelStats &stats) { need(!stats.cancelled, "Shadow ray scene cancelled"); };
        finish(map_parallel_for(nodes.size(), workers, [&](std::size_t index) {
            const auto &node = tree.collision_bvh[index];
            RayNode n;
            alignas(16) float low[4], high[4];
            for (std::size_t axis = 0; axis < 3; ++axis)
            {
                for (std::size_t slot = 0; slot < 4; ++slot)
                {
                    low[slot] = float(node.bounds[axis * 8 + slot] * tree.collision_quantum);
                    high[slot] = float(node.bounds[axis * 8 + 4 + slot] * tree.collision_quantum);
                }
                n.low[axis] = _mm_load_ps(low);
                n.high[axis] = _mm_load_ps(high);
            }
            const int types[4]{node.childType0, node.childType1, node.childType2, node.childType3};
            const std::uint32_t children[4]{node.index0, node.index1, node.index2, node.index3};
            std::copy_n(types, 4, n.type);
            std::copy_n(children, 4, n.child);
            nodes[index] = n;
        }));
        for (const auto &primitive : source.collision_primitives)
            if (primitive.kind != CompileCollision::Kind::ConvexBrush)
                std::fill_n(loose.begin() + std::ptrdiff_t(primitive.first_triangle), primitive.triangle_count,
                            std::uint8_t(1));
        finish(map_parallel_for(triangles.size(), workers, [&](std::size_t i) {
            const auto &v = source.world_triangles[i].vertices;
            triangles[i] = {v[0].position, minus(v[1].position, v[0].position), minus(v[2].position, v[0].position)};
        }));
        if (const auto masks = world_light_masks(source); !masks.empty())
        {
            mask.assign(triangles.size(), solid);
            for (std::size_t i = 0; i < masks.size(); ++i)
            {
                if (!masks[i])
                    continue;
                const auto &v = source.world_triangles[i].vertices;
                const auto n = cross3(triangles[i].e1, triangles[i].e2);
                const MaskedTriangle laid(*masks[i], {v[0].uv, v[1].uv, v[2].uv}, std::sqrt(dot3(n, n)) * .5);
                if (!laid.mask)
                    continue;
                mask[i] = std::uint32_t(masked.size());
                masked.push_back(laid);
            }
        }
    }
    bool see_through(std::size_t triangle) const
    {
        return !mask.empty() && mask[triangle] != solid;
    }
};
// What is left of a ray at its end.
struct RayLight
{
    double share{1};
    bool crossed{}; // it went through a see-through surface, so the points beside it can get another share
};
// Hits closer than this to either end of a ray are contact, not occlusion.
constexpr double ray_contact_distance = 1e-4;
inline bool triangle_distance(const RayTriangle &t, const Vec3 &origin, const Vec3 &dir, double &distance)
{
    const auto &e1 = t.e1, &e2 = t.e2;
    const auto h = cross3(dir, e2);
    const double determinant = dot3(e1, h);
    if (std::abs(determinant) < 1e-10)
        return false;
    const auto s = minus(origin, t.a);
    const double u = dot3(s, h) / determinant;
    if (u < 0 || u > 1)
        return false;
    const auto q = cross3(s, e1);
    const double v = dot3(dir, q) / determinant;
    if (v < 0 || u + v > 1)
        return false;
    distance = dot3(e2, q) / determinant;
    return true;
}
inline bool triangle_hit(const RayTriangle &t, const Vec3 &origin, const Vec3 &dir, double maximum)
{
    double distance = 0;
    return triangle_distance(t, origin, dir, distance) && distance > ray_contact_distance &&
           distance < maximum - ray_contact_distance;
}
// Share of a ray that see-through triangle j, which it meets, lets through. Only called on a hit.
double mask_passes(const RayScene &rays, std::size_t j, const Vec3 &origin, const Vec3 &dir, LightRayWidth width)
{
    const auto &t = rays.triangles[j];
    const auto h = cross3(dir, t.e2);
    const double determinant = dot3(t.e1, h);
    const auto s = minus(origin, t.a), q = cross3(s, t.e1);
    return 1 - rays.masked[rays.mask[j]].stops(dot3(s, h) / determinant, dot3(dir, q) / determinant,
                                               width.at(dot3(t.e2, q) / determinant));
}
// Any-hit query: the answer is independent of traversal order, so a solid hit found
// anywhere ends the walk. hit receives the solid occluding triangle; light what see-through ones leave.
bool blocked(const RayScene &rays, Vec3 origin, Vec3 direction, double maximum, std::size_t ignored,
             LightRayWidth width, std::vector<std::uint32_t> &stack, std::size_t &hit_triangle, RayLight &light)
{
    const auto &scene = rays.tree;
    stack.clear();
    if (rays.nodes.empty())
        return false;
    stack.push_back(0);
    __m128 from[3], inverse[3];
    const double o[3]{origin.x, origin.y, origin.z}, v[3]{direction.x, direction.y, direction.z};
    for (std::size_t axis = 0; axis < 3; ++axis)
    {
        // Smallest slope whose reciprocal times any map coordinate stays a finite float; flatter is parallel.
        constexpr double flat = 1e-30;
        from[axis] = _mm_set1_ps(float(o[axis]));
        inverse[axis] = _mm_set1_ps(float(1 / (std::abs(v[axis]) < flat ? std::copysign(flat, v[axis]) : v[axis])));
    }
    const __m128 reach = _mm_set1_ps(
        maximum < double((std::numeric_limits<float>::max)())
            ? std::nextafter(float(maximum), std::numeric_limits<float>::infinity())
            : std::numeric_limits<float>::infinity());
    std::size_t visited = 0;
    while (!stack.empty())
    {
        need(++visited <= rays.nodes.size(), "Cyclic or multiply referenced bake BVH");
        const auto index = stack.back();
        stack.pop_back();
        need(index < rays.nodes.size(), "Invalid bake BVH node");
        const auto &node = rays.nodes[index];
        __m128 near_t = _mm_setzero_ps(), far_t = reach;
        for (std::size_t axis = 0; axis < 3; ++axis)
        {
            const __m128 a = _mm_mul_ps(_mm_sub_ps(node.low[axis], from[axis]), inverse[axis]),
                         b = _mm_mul_ps(_mm_sub_ps(node.high[axis], from[axis]), inverse[axis]);
            near_t = _mm_max_ps(near_t, _mm_min_ps(a, b));
            far_t = _mm_min_ps(far_t, _mm_max_ps(a, b));
        }
        for (unsigned hits = unsigned(_mm_movemask_ps(_mm_cmple_ps(near_t, far_t))); hits; hits &= hits - 1)
        {
            const auto slot = std::countr_zero(hits);
            if (node.type[slot] == 1)
                continue;
            if (node.type[slot] == 0)
            {
                stack.push_back(node.child[slot]);
                continue;
            }
            need(node.child[slot] < scene.collision_primitives.size(), "Invalid bake collision primitive");
            const auto &leaf = scene.collision_primitives[node.child[slot]];
            for (std::size_t j = leaf.first_triangle; j < leaf.first_triangle + leaf.triangle_count; ++j)
                if (j != ignored && triangle_hit(rays.triangles[j], origin, direction, maximum))
                {
                    if (rays.see_through(j))
                    {
                        light.crossed = true;
                        light.share *= mask_passes(rays, j, origin, direction, width);
                        if (light.share < least_light_passed)
                            return true;
                        continue;
                    }
                    hit_triangle = j;
                    return true;
                }
        }
    }
    return false;
}
using Profile = ApexProbeProfile;
constexpr unsigned probe_lumps[] = {Profile::parents, Profile::probes, Profile::indices, Profile::tree, Profile::refs};

// to_light: unit direction from the lit point to the light.
double point_energy(const CompileLight &light, double distance, Vec3 to_light)
{
    // A light with a range falls off as its realtime row does; the others keep the profile curve.
    const auto &profile = bsp::s3_lumps::profile();
    return light.intensity / profile.color_scale * worldlights::cone_weight(light.authored, to_light) *
           worldlights::attenuation(light.authored, distance, profile.light_constant, profile.light_quadratic);
}
// Ray sources in bake order: every point light, then the sun, then the sky directions.
// Sky directions have equal solid angle over the upper hemisphere, the part the engine's sky color lights.
std::vector<MapVisibilitySource> visibility_sources(const CompileResult &scene, const BakedLightingOptions &options)
{
    std::vector<MapVisibilitySource> sources;
    const auto &ambient = scene.sun.ambient;
    const bool sky = std::any_of(std::begin(ambient), std::end(ambient), [](double c) { return c > 0; });
    const std::size_t directions = sky ? options.sky_directions : 0;
    sources.reserve(scene.lights.size() + 1 + directions);
    for (const auto &light : scene.lights)
        sources.push_back({light.position, false});
    if (scene.sun.enabled)
        sources.push_back({scene.sun.direction, true});
    for (std::size_t i = 0; i < directions; ++i)
    {
        const double z = (double(i) + .5) / double(directions), r = std::sqrt(1 - z * z),
                     turn = 3.14159265358979323846 * (3 - std::sqrt(5.)) * double(i); // golden angle
        sources.push_back({{r * std::cos(turn), r * std::sin(turn), z}, true});
    }
    return sources;
}
// Sky vector of one point: cosine form factor (1/pi) * integral of visible directions, so an open floor
// stores (0,0,1) and an open wall half up, half outward, as retail pages do. share(k) traces direction k and
// tells how much of its light arrives.
template <class Share>
Vec3 sky_vector(const std::vector<MapVisibilitySource> &sources, std::size_t first, Share &&share)
{
    Vec3 sum{};
    for (std::size_t k = first; k < sources.size(); ++k)
        if (const double passed = share(k); passed > 0)
            sum = sum + sources[k].position * passed;
    return first < sources.size() ? sum * (2. / double(sources.size() - first)) : sum;
}
// Width of the rays that share the upper hemisphere, for each unit of their way.
double sky_spread(std::size_t directions)
{
    return directions ? std::sqrt(2 * 3.14159265358979323846 / double(directions)) : 0;
}
// How much of a ray's light arrives: a proven GPU state when the job has one, else the exact CPU double test. The GPU
// leaves rays that meet a see-through surface to the CPU.
// source is the ray source (light index, then sun). Each worker remembers the
// last occluder per source; neighboring texels and probes usually share it, so
// it is tested first with the same exact triangle test before the BVH walk.
RayLight ray_light(const RayScene &rays, const std::uint8_t *states, std::size_t ray, std::size_t source, Vec3 origin,
                   Vec3 direction, double maximum, std::size_t ignored, LightRayWidth width)
{
    constexpr RayLight dark{0, false};
    if (states && states[ray] == map_visibility_clear)
        return {};
    if (states && states[ray] == map_visibility_blocked)
        return dark;
    struct Scratch
    {
        std::uint64_t scene{};
        std::vector<std::uint32_t> stack;
        std::vector<std::size_t> occluder;
    };
    thread_local Scratch scratch;
    constexpr auto none = (std::numeric_limits<std::size_t>::max)();
    if (scratch.scene != rays.id)
    {
        scratch.scene = rays.id;
        scratch.occluder.assign(rays.sources, none);
    }
    need(source < scratch.occluder.size(), "Invalid bake ray source");
    auto &last = scratch.occluder[source];
    if (last != none && last != ignored && triangle_hit(rays.triangles[last], origin, direction, maximum))
        return dark;
    std::size_t hit = none;
    RayLight light;
    if (!blocked(rays, origin, direction, maximum, ignored, width, scratch.stack, hit, light))
        return light;
    if (hit != none)
        last = hit;
    return dark;
}
using JobSamples = std::function<void(std::size_t, std::vector<MapVisibilitySample> &)>;
using JobRun = std::function<void(std::size_t, const std::uint8_t *)>;
// What answers the listed samples of jobs on the GPU. The thread that makes it uses it and lets it go.
struct JobTracer
{
    virtual ~JobTracer() = default;
    virtual std::size_t max_batch_samples() const = 0;
    virtual std::size_t sample_bytes() const = 0; // of 1 sample in states
    // states: sample_bytes() per sample, 0 where the CPU decides. False when it can trace no more: the CPU then traces
    // this batch and all later ones.
    virtual bool trace(const std::vector<MapVisibilitySample> &samples, std::vector<std::uint8_t> &states) = 0;
    // True when 1 trace() takes any number of samples, which the tracer cuts up itself: a job larger than a batch is
    // then a batch of its own. Else the CPU traces such a job.
    virtual bool any_size() const
    {
        return false;
    }
    // True when it makes use of ahead().
    virtual bool looks_ahead() const
    {
        return false;
    }
    // Called before a trace(): the samples the trace() after that one gets, when they are listed already, else null.
    // The tracer puts their rays behind those of that call, so it works on while the workers use its states. Any
    // other trace may follow just the same.
    virtual void ahead(const std::vector<MapVisibilitySample> *)
    {
    }
    // What it did so far and why it stopped, for the trace log.
    virtual std::string report() const
    {
        return {};
    }
};
using JobTracerMaker = std::function<std::unique_ptr<JobTracer>(const MapGpuComputeOptions &)>;
// Ray jobs on CPU and GPU at once. Every worker does what is most useful next: finish a job whose GPU states are
// back, list samples for the GPU while it would otherwise run dry, or else trace a job itself. How many batches keep the
// GPU busy follows from the measured time of both, so a fast GPU traces nearly everything and a slow one only its share.
// samples(job) lists the job's samples in the order run(job, states) consumes them; states holds the tracer's
// sample_bytes() per sample, or is null (no tracer, failed batch, no samples) and the CPU traces all.
// Output is independent of the split and identical to an all-CPU bake.
ParallelStats run_traced_jobs(std::size_t jobs, const ParallelOptions &workers, const JobTracerMaker &make,
                              const JobSamples &samples, const JobRun &run)
{
    const std::size_t worker_scratch = std::size_t(map_worker_hard_limit) * workers.bytes_per_worker,
                      batch_budget =
                          workers.memory_budget_bytes > worker_scratch ? workers.memory_budget_bytes - worker_scratch : 0;
    if (!jobs || !make || !batch_budget)
    {
        if (jobs && make)
            rsr::load_trace("traced jobs: " + std::to_string(jobs) + " jobs on the CPU, no GPU batches: budget " +
                            std::to_string(workers.memory_budget_bytes) + " bytes leaves nothing beside " +
                            std::to_string(worker_scratch) + " bytes of worker scratch");
        return map_parallel_for(jobs, workers, [&](std::size_t job) { run(job, nullptr); });
    }
    using Clock = std::chrono::steady_clock;
    struct Batch
    {
        std::vector<std::size_t> jobs, offsets;
        std::vector<MapVisibilitySample> list;
        std::vector<std::uint8_t> states;
        std::size_t claimed{}, finished{};
        std::size_t weight{1}; // batches of memory it takes: more than 1 for a job larger than a batch
        bool pinned{};         // its samples are with the tracer already (ahead()): no job leaves it any more
    };
    using Shared = std::shared_ptr<Batch>;
    std::mutex mutex;
    std::condition_variable changed;
    std::deque<Shared> to_trace, to_finish;
    std::unique_ptr<JobTracer> gpu;
    std::atomic_size_t next{}, completed{}, cpu_jobs{}; // cpu_jobs: jobs whose rays the CPU traced itself
    std::size_t preparing = 0, alive = 0, listed = 0, traced = 0; // alive: batches not yet finished
    double list_seconds = 0, trace_seconds = 0;
    bool over = false;
    std::size_t batch_samples = 0, batch_limit = 0, stride = 0;
    bool any_size = false, looks_ahead = false; // the tracer takes a job larger than a batch, and samples ahead
    std::string gpu_report;                     // what the tracer did, and why it traces nothing more
    const auto place = rsr::job_log::here;
    std::thread feeder([&]() noexcept {
        const rsr::job_log::Bind bound(place);
        std::unique_lock lock(mutex, std::defer_lock);
        Shared batch;
        // What the tracer did, kept for the trace log before it goes.
        const auto keep_report = [&]() noexcept {
            try
            {
                if (gpu)
                    gpu_report = gpu->report();
            }
            catch (...)
            {
            }
        };
        try
        {
            MapGpuComputeOptions options;
            options.cancel = workers.cancel;
            auto created = make(options);
            lock.lock();
            if (created)
            {
                // A worker lists up to 2 batches at a time. A batch is as large as the tracer takes, or smaller when the
                // budget does not hold 2 of those.
                const std::size_t sample_bytes = sizeof(MapVisibilitySample) + created->sample_bytes();
                batch_samples = std::min(created->max_batch_samples(), batch_budget / sample_bytes / 2);
                if (batch_samples)
                {
                    stride = created->sample_bytes();
                    batch_limit = batch_budget / (batch_samples * sample_bytes);
                    any_size = created->any_size();
                    looks_ahead = created->looks_ahead();
                    gpu = std::move(created);
                }
            }
            while (gpu)
            {
                changed.wait(lock, [&] { return over || !to_trace.empty(); });
                if (to_trace.empty())
                    break;
                batch = to_trace.front();
                to_trace.pop_front();
                // The batch after this one, when it is listed already: its rays go to the GPU behind these. It is
                // pinned, so no worker takes a job from it and its samples stay as they are until its own trace.
                const std::vector<MapVisibilitySample> *later = nullptr;
                if (looks_ahead && !to_trace.empty())
                {
                    to_trace.front()->pinned = true;
                    later = &to_trace.front()->list;
                }
                lock.unlock();
                const auto began = Clock::now();
                if (looks_ahead)
                    gpu->ahead(later);
                const bool good = gpu->trace(batch->list, batch->states);
                const std::chrono::duration<double> spent = Clock::now() - began;
                batch->list = {};
                lock.lock();
                if (!good)
                {
                    batch->states.clear();
                    keep_report();
                    gpu.reset();
                }
                ++traced;
                trace_seconds += spent.count();
                to_finish.push_back(std::move(batch));
                batch.reset();
                changed.notify_all();
            }
        }
        catch (...)
        {
            if (!lock.owns_lock())
                lock.lock();
        }
        // Batches the GPU did not trace resolve on the CPU.
        keep_report();
        gpu.reset();
        if (batch)
        {
            batch->states.clear();
            to_finish.push_back(std::move(batch));
        }
        to_finish.insert(to_finish.end(), to_trace.begin(), to_trace.end());
        to_trace.clear();
        changed.notify_all();
        // The workers are done when `over` is set unless one of them failed, so the counts are final whenever the bake
        // goes on.
        try
        {
            changed.wait(lock, [&] { return over; });
            rsr::load_trace("traced jobs: " + std::to_string(jobs) + " jobs, " + std::to_string(cpu_jobs.load()) +
                            " traced on the CPU" + (gpu_report.empty() ? std::string() : "; " + gpu_report));
        }
        catch (...)
        {
        }
    });
    struct Join
    {
        std::thread &thread;
        std::mutex &mutex;
        std::condition_variable &changed;
        bool &over;
        ~Join()
        {
            {
                std::lock_guard lock(mutex);
                over = true;
            }
            changed.notify_all();
            thread.join();
        }
    } join{feeder, mutex, changed, over};
    const std::size_t crew = std::min<std::size_t>(
        jobs, workers.workers ? std::min(workers.workers, map_available_cpus()) : map_available_cpus());
    auto post = [&](Shared &batch, double seconds) {
        std::lock_guard lock(mutex);
        list_seconds += seconds;
        ++listed;
        alive += batch->weight;
        (gpu ? to_trace : to_finish).push_back(std::move(batch));
        changed.notify_all();
    };
    // Lists the samples of whole jobs until 1 batch is full. A job that no longer fits opens the next batch.
    auto prepare = [&] {
        auto batch = std::make_shared<Batch>();
        auto began = Clock::now();
        auto send = [&] {
            const std::chrono::duration<double> spent = Clock::now() - began;
            post(batch, spent.count());
            batch = std::make_shared<Batch>();
            began = Clock::now();
        };
        bool full = false;
        std::vector<MapVisibilitySample> own;
        while (!full && batch->list.size() < batch_samples && !(workers.cancel && workers.cancel->load()))
        {
            const auto job = next.fetch_add(1);
            if (job >= jobs)
                break;
            own.clear();
            samples(job, own);
            if (own.empty())
            {
                run(job, nullptr); // nothing to trace
                ++completed;
                continue;
            }
            if (own.size() > batch_samples)
            {
                // More samples than 1 batch holds: a batch of its own, counted as the batches its samples would
                // fill, when the tracer takes it and that much memory is left beside what the preparers may still
                // post. Else the CPU traces it. Either way this preparer is done, and the workers decide again what
                // the GPU needs.
                const std::size_t weight = (own.size() + batch_samples - 1) / batch_samples;
                const std::chrono::duration<double> spent = Clock::now() - began;
                bool sent = false;
                {
                    std::lock_guard lock(mutex);
                    if (gpu && any_size && weight <= batch_limit && alive + 2 * preparing <= batch_limit - weight)
                    {
                        auto alone = std::make_shared<Batch>();
                        alone->weight = weight;
                        alone->jobs.push_back(job);
                        alone->offsets.push_back(0);
                        alone->list.swap(own);
                        list_seconds += spent.count();
                        ++listed;
                        alive += weight;
                        to_trace.push_back(std::move(alone));
                        changed.notify_all();
                        sent = true;
                    }
                }
                if (!sent)
                {
                    run(job, nullptr);
                    ++completed;
                    ++cpu_jobs;
                }
                began = Clock::now();
                full = true;
                continue;
            }
            if (batch->list.size() + own.size() > batch_samples)
            {
                send();
                full = true;
            }
            batch->jobs.push_back(job);
            batch->offsets.push_back(batch->list.size());
            batch->list.insert(batch->list.end(), own.begin(), own.end());
        }
        if (!batch->jobs.empty())
            send();
    };
    auto work = [&] {
        std::unique_lock lock(mutex);
        while (!over && !(workers.cancel && workers.cancel->load()))
        {
            if (!to_finish.empty())
            {
                const auto batch = to_finish.front();
                const std::size_t left = batch->jobs.size() - batch->claimed, first = batch->claimed,
                                  count = std::max<std::size_t>(1, left / (2 * crew));
                batch->claimed += count;
                if (count == left)
                    to_finish.pop_front();
                lock.unlock();
                for (std::size_t k = first; k < first + count; ++k)
                    run(batch->jobs[k],
                        batch->states.empty() ? nullptr : batch->states.data() + batch->offsets[k] * stride);
                completed += count;
                if (batch->states.empty())
                    cpu_jobs += count;
                lock.lock();
                if ((batch->finished += count) == batch->jobs.size())
                {
                    alive -= batch->weight;
                    changed.notify_all();
                }
                continue;
            }
            if (next.load() < jobs)
            {
                // Batches the GPU traces while 1 is listed, and the one it starts on next.
                const double wanted = listed && traced && trace_seconds > 0
                                          ? list_seconds / double(listed) / (trace_seconds / double(traced)) + 1
                                          : double(crew);
                // A preparer can post 2 batches.
                if (gpu && double(to_trace.size() + preparing) < wanted && alive + 2 * (preparing + 1) <= batch_limit)
                {
                    ++preparing;
                    lock.unlock();
                    prepare();
                    lock.lock();
                    --preparing;
                    changed.notify_all();
                    continue;
                }
                lock.unlock();
                if (const auto job = next.fetch_add(1); job < jobs)
                {
                    run(job, nullptr);
                    ++completed;
                    ++cpu_jobs;
                }
                lock.lock();
                continue;
            }
            // Every job is listed. A worker with nothing to finish traces the job the GPU would reach last, so
            // neither waits for the other while there is work.
            if (!to_trace.empty() && !to_trace.back()->pinned)
            {
                const auto batch = to_trace.back();
                const auto job = batch->jobs.back();
                batch->list.resize(batch->offsets.back());
                batch->jobs.pop_back();
                batch->offsets.pop_back();
                if (batch->jobs.empty())
                {
                    to_trace.pop_back();
                    alive -= batch->weight;
                    changed.notify_all();
                }
                lock.unlock();
                run(job, nullptr);
                ++completed;
                ++cpu_jobs;
                lock.lock();
                continue;
            }
            if (!preparing && !alive)
                break;
            // Timed, as cancellation signals nobody.
            changed.wait_for(lock, std::chrono::milliseconds(20));
        }
    };
    auto stats = map_parallel_for(crew, workers, [&](std::size_t) {
        try
        {
            work();
        }
        catch (...)
        {
            {
                std::lock_guard lock(mutex);
                over = true;
            }
            changed.notify_all();
            throw;
        }
    });
    stats.jobs = jobs;
    stats.completed = completed.load();
    return stats;
}
// Shadow rays to the sources: states holds sample * sources + source.
struct ShadowTracer final : JobTracer
{
    std::unique_ptr<MapGpuVisibility> gpu;
    const std::vector<MapVisibilitySample> *next = nullptr; // of the trace after the one that follows (ahead())
    std::string failure;
    explicit ShadowTracer(std::unique_ptr<MapGpuVisibility> made) : gpu(std::move(made))
    {
    }
    bool any_size() const override
    {
        return true;
    }
    bool looks_ahead() const override
    {
        return true;
    }
    void ahead(const std::vector<MapVisibilitySample> *samples) override
    {
        next = samples;
    }
    std::string report() const override
    {
        const auto did = gpu->counters();
        return "GPU " + std::to_string(did.traces) + " traces, " + std::to_string(did.dispatches) + " dispatches, " +
               std::to_string(did.rays) + " rays, " + std::to_string(did.proven) + " proven, " +
               std::to_string(did.seconds) + " s" + (failure.empty() ? std::string() : "; GPU dropped: " + failure);
    }
    std::size_t max_batch_samples() const override
    {
        return gpu->max_batch_samples();
    }
    std::size_t sample_bytes() const override
    {
        return gpu->source_count();
    }
    bool trace(const std::vector<MapVisibilitySample> &samples, std::vector<std::uint8_t> &states) override
    {
        const auto *then = next;
        next = nullptr;
        return gpu->trace(samples, states, failure, then);
    }
};
// Shadow-ray jobs: states holds sample * sources + source rays, or is null (no device, failed batch) and the CPU
// traces all.
ParallelStats run_visibility_jobs(const RayScene &rays, const std::vector<MapVisibilitySource> &sources,
                                  std::size_t jobs, const ParallelOptions &workers,
                                  const JobSamples &samples, const JobRun &run)
{
    JobTracerMaker make;
    if (!sources.empty() && !rays.tree.collision_bvh.empty())
        make = [&](const MapGpuComputeOptions &options) -> std::unique_ptr<JobTracer> {
            std::string error;
            auto gpu = MapGpuVisibility::create(rays.scene, rays.tree, sources, options, error);
            if (!gpu)
            {
                rsr::load_trace("bake visibility: no GPU: " + error);
                return nullptr;
            }
            return std::make_unique<ShadowTracer>(std::move(gpu));
        };
    return run_traced_jobs(jobs, workers, make, samples, run);
}

#include "map_baked_worldlights.inl"

// Store siblings consecutively. Leaf offsets address references, never sprp rows.
using Ref = ApexLightProbeSet::Ref;
// Lightmap bounds: modules/ReBuild/map_lightmap_format.hpp.
// The engine searches the whole tree and has no leaf size limit, only a depth limit. Retail leaves hold at most 8 refs.
constexpr unsigned probe_leaf_refs = 8;
struct ProbeSplit
{
    unsigned axis{}, mid{};
    float plane{};
};
// References along an axis, those at 1 coordinate by probe. The references of a tree each name their own probe, so no
// 2 of them are equal and a range has 1 such order, however it is reached.
struct ProbeOrder
{
    unsigned axis{};
    bool operator()(const Ref &a, const Ref &b) const
    {
        return a.origin[axis] == b.origin[axis] ? a.probe < b.probe : a.origin[axis] < b.origin[axis];
    }
};
// The axis of a root: nothing split above it, so its references stay as they were given.
constexpr unsigned probe_no_axis = 3;
// Parts refs first to end across their longest axis, the low child first, and picks the plane between the 2 children;
// false makes a leaf. The children and the plane are those of a sort of the range by ProbeOrder. Selection finds them
// in time linear in the range, and the order inside a child is left to the node that takes it.
bool split_probes(std::vector<Ref> &refs, unsigned first, unsigned end, unsigned depth, ProbeSplit &out)
{
    if (first == end)
        return false;
    float low[3], high[3];
    for (unsigned k = 0; k < 3; ++k)
        low[k] = high[k] = refs[first].origin[k];
    for (unsigned i = first + 1; i < end; ++i)
        for (unsigned k = 0; k < 3; ++k)
        {
            low[k] = std::min(low[k], refs[i].origin[k]);
            high[k] = std::max(high[k], refs[i].origin[k]);
        }
    unsigned axis = 0;
    double longest = -1;
    for (unsigned k = 0; k < 3; ++k)
        if (const double span = double(high[k]) - low[k]; span > longest)
        {
            axis = k;
            longest = span;
        }
    // References at one point cannot be split, and the deepest level keeps whatever is left.
    if (end - first <= probe_leaf_refs || !(longest > 0) || depth + 1 >= lightmap_format().probe_tree_depth)
        return false;
    // The engine takes child + (position >= split). Coplanar samples stay together, and the plane is the lowest
    // coordinate of the high child, so a lookup at a sample goes straight to its side.
    const ProbeOrder before{axis};
    const auto begin = refs.begin() + first, middle = begin + (end - first) / 2, last = refs.begin() + end;
    std::nth_element(begin, middle, last, before);
    const auto pivot = middle->origin[axis];
    const auto at_pivot = [&](const Ref &ref) { return ref.origin[axis] == pivot; };
    // lo and hi bound the references at the middle coordinate where a sort lays them.
    const auto lo = middle - std::count_if(begin, middle, at_pivot),
               hi = middle + 1 + std::count_if(middle + 1, last, at_pivot);
    const auto mid = lo == begin || (hi < last && hi - middle < middle - lo)
                         ? std::partition(middle + 1, last, at_pivot)
                         : std::partition(begin, middle, [&](const Ref &ref) { return ref.origin[axis] < pivot; });
    out = {axis, unsigned(mid - refs.begin()), std::min_element(mid, last, before)->origin[axis]};
    return true;
}
// along: the axis the parent of this range split, which orders the references of a leaf (a sort of every split range
// leaves them so).
void build_probe_tree(std::vector<Ref> &refs, Bytes &nodes, unsigned node, unsigned first, unsigned end,
                      unsigned depth = 0, unsigned along = probe_no_axis)
{
    const auto at = std::size_t(node) * 8;
    ProbeSplit split;
    if (!split_probes(refs, first, end, depth, split))
    {
        if (along != probe_no_axis)
            std::sort(refs.begin() + first, refs.begin() + end, ProbeOrder{along});
        put(nodes, at, (first << 2) | 3);
        put(nodes, at + 4, end - first);
        return;
    }
    const auto child = unsigned(nodes.size() / 8);
    put(nodes, at, (child << 2) | split.axis);
    put(nodes, at + 4, std::bit_cast<std::uint32_t>(split.plane));
    nodes.resize(nodes.size() + 16);
    build_probe_tree(refs, nodes, child, first, split.mid, depth + 1, split.axis);
    build_probe_tree(refs, nodes, child + 1, split.mid, end, depth + 1, split.axis);
}

// The same tree as build_probe_tree over all refs, node for node; ranges above 1 worker's share split over the workers.
Bytes probe_tree(std::vector<Ref> &refs, unsigned first, unsigned end, unsigned depth, std::size_t share,
                 unsigned along = probe_no_axis)
{
    Bytes nodes(8);
    ProbeSplit split;
    if (end - first <= share || !split_probes(refs, first, end, depth, split))
    {
        build_probe_tree(refs, nodes, 0, first, end, depth, along);
        return nodes;
    }
    auto beside = std::async(std::launch::async,
                             rsr::job_log::carried(
                                 [&] { return probe_tree(refs, first, split.mid, depth + 1, share, split.axis); }));
    const auto high = probe_tree(refs, split.mid, end, depth + 1, share, split.axis);
    const auto low = beside.get();
    // Depth first: the 2 children, then everything below the low one, then everything below the high one.
    put(nodes, 0, (1u << 2) | split.axis);
    put(nodes, 4, std::bit_cast<std::uint32_t>(split.plane));
    const auto moved = [](Bytes part, unsigned by) {
        for (std::size_t at = 0; at < part.size(); at += 8)
            if (const auto word = d(part, at); (word & 3) != 3)
                put(part, at, word + (by << 2));
        return part;
    };
    const auto a = moved(low, 2), b = moved(high, unsigned(low.size() / 8) + 1);
    nodes.reserve(a.size() + b.size() + 8);
    nodes.insert(nodes.end(), a.begin(), a.begin() + 8);
    nodes.insert(nodes.end(), b.begin(), b.begin() + 8);
    nodes.insert(nodes.end(), a.begin() + 8, a.end());
    nodes.insert(nodes.end(), b.begin() + 8, b.end());
    return nodes;
}
// Workers a probe pass deals its work to: the caller's count within the CPUs this process may run on.
std::size_t probe_workers(const ParallelOptions &workers)
{
    return workers.workers ? std::min(workers.workers, map_available_cpus()) : map_available_cpus();
}
Bytes probe_tree(std::vector<Ref> &refs, const ParallelOptions &workers)
{
    const std::size_t threads = probe_workers(workers);
    return probe_tree(refs, 0, unsigned(refs.size()), 0, std::max<std::size_t>(probe_leaf_refs, refs.size() / threads));
}

// Points that stand for the space a model fills: 2 per axis, placed so that their mean is the mean over the box
// (Gauss-Legendre).
constexpr std::size_t light_space_points = 8;
std::array<Vec3, light_space_points> light_space_samples(const CompileLightSpace &space)
{
    const double at = 1 / std::sqrt(3.);
    std::array<Vec3, light_space_points> points;
    for (std::size_t i = 0; i < points.size(); ++i)
        points[i] = space.center + space.half[0] * (i & 1 ? at : -at) + space.half[1] * (i & 2 ? at : -at) +
                    space.half[2] * (i & 4 ? at : -at);
    return points;
}
// What the probes below each node of a lookup tree say of the sun: bit 0 some are shaded, bit 1 some are lit.
std::vector<std::uint8_t> probe_sun_sides(const ApexLightProbeSet &placed, const std::vector<std::uint8_t> &lit)
{
    std::vector<std::uint8_t> sides(placed.tree.size());
    // build_probe_tree stores children after their parent, so 1 pass from the end meets them first.
    for (std::size_t node = sides.size(); node-- > 0;)
    {
        const std::size_t first = placed.tree[node].tag >> 2;
        if ((placed.tree[node].tag & 3) == 3)
        {
            need(placed.tree[node].value <= placed.refs.size() - std::min(first, placed.refs.size()),
                 "Probe lookup leaf outside the references");
            for (std::size_t i = first; i < first + placed.tree[node].value; ++i)
                sides[node] |= std::uint8_t(lit.at(placed.refs[i].probe) ? 2 : 1);
        }
        else
        {
            need(first > node && first + 1 < sides.size(), "Probe lookup tree is not in build order");
            sides[node] = sides[first] | sides[first + 1];
        }
    }
    return sides;
}
// True when every probe the lookup can return at pos says of the sun what own says, so the nearest need not be found
// to know that it agrees. The lookup scans the leaf of pos first, so what it returns is no farther than the nearest
// reference there (reach). A tree of build_probe_tree keeps the lower coordinates in the low child, so no reference
// across a plane is nearer than the plane, in the float sums of the lookup itself: nothing past reach is looked at.
// false: a probe within reach disagrees, or the leaf of pos gives no reach, and the lookup has to answer.
bool probes_agree(const ApexLightProbeSet &placed, const std::vector<std::uint8_t> &lit,
                  const std::vector<std::uint8_t> &sides, const float pos[3], std::uint8_t own)
{
    struct Far
    {
        std::uint32_t node;
        float across; // squared distance from pos to the plane the node lies behind
    };
    thread_local std::vector<Far> stack;
    stack.clear();
    if (!placed.has_tree() || sides.size() != placed.tree.size() || lit.size() != placed.probes.size())
        return false;
    const std::uint8_t other = own ? 1 : 2; // the bit of probe_sun_sides for the probes that disagree
    // As apex_lightprobe_lookup sums it.
    const auto distance = [&](const Ref &ref) {
        float d = 0;
        for (unsigned k = 0; k < 3; ++k)
        {
            const float e = ref.origin[k] - pos[k];
            d += e * e;
        }
        return d;
    };
    float reach = std::numeric_limits<float>::infinity();
    bool arrived = false; // at the leaf of pos
    std::size_t visits = 0;
    stack.push_back({placed.tree_head, 0.f});
    while (!stack.empty())
    {
        auto [node, across] = stack.back();
        stack.pop_back();
        if (across > reach)
            continue;
        for (;;)
        {
            if (node >= placed.tree.size() || ++visits > placed.tree.size())
                return false;
            // Past the leaf of pos, a part of the tree where nothing disagrees needs no look.
            if (arrived && !(sides[node] & other))
                break;
            const auto &entry = placed.tree[node];
            const unsigned type = entry.tag & 3;
            const std::uint32_t first = entry.tag >> 2;
            if (type == 3)
            {
                if (entry.value > placed.refs.size() - std::min<std::size_t>(first, placed.refs.size()))
                    return false;
                if (!arrived)
                {
                    for (std::uint32_t i = first; i < first + entry.value; ++i)
                        reach = std::min(reach, distance(placed.refs[i]));
                    // The lookup takes a reference only at a distance below infinity.
                    if (!(reach < std::numeric_limits<float>::infinity()))
                        return false;
                }
                arrived = true;
                for (std::uint32_t i = first; i < first + entry.value; ++i)
                    if (const auto &ref = placed.refs[i];
                        ref.probe >= lit.size() || ((lit[ref.probe] != 0) != (own != 0) && distance(ref) <= reach))
                        return false;
                break;
            }
            // As the lookup: a point exactly on the plane belongs to the low child.
            const float delta = pos[type] - std::bit_cast<float>(entry.value);
            const bool high = delta > 0;
            if (const float past = delta * delta; !(past > reach))
                stack.push_back({first + (high ? 0u : 1u), past});
            node = first + (high ? 1u : 0u);
        }
    }
    return arrived;
}
// Extra probe positions (with their triangle) wherever the nearest probe disagrees about the sun. The engine lights
// a model from the nearest probe alone, so one probe per triangle leaves large faces with a single answer for all
// their ground. Every triangle is split down to the lightmap texel area, coarse first, and a cell gets a probe when
// its own sun ray differs from the probe the engine would pick there. unlisted: probes the lookup will not hold.
void refine_sun_probes(const CompileResult &scene, const RayScene &rays, const ParallelOptions &workers,
                       double luxel_size, std::size_t capacity, const std::vector<const CompileLightSpace *> &spaces,
                       const std::vector<std::uint8_t> &unlisted, std::vector<Vec3> &origins,
                       std::vector<std::size_t> &faces)
{
    if (!scene.sun.enabled || !(luxel_size > 0) || origins.empty())
        return;
    const std::size_t sun = scene.lights.size();
    const auto sunlit = [&](Vec3 origin, std::size_t face) {
        return ray_light(rays, nullptr, sun, sun, origin, scene.sun.direction,
                         std::numeric_limits<double>::infinity(), face, {luxel_size, 0})
                   .share > 0;
    };
    const auto finish = [&](const ParallelStats &stats) {
        need(!stats.cancelled && !(workers.cancel && workers.cancel->load()), "Probe bake cancelled");
    };
    std::vector<std::uint8_t> lit(origins.size());
    finish(map_parallel_for(origins.size(), workers, [&](std::size_t i) {
        if (!spaces[i])
        {
            lit[i] = sunlit(origins[i], faces[i]);
            return;
        }
        const auto points = light_space_samples(*spaces[i]);
        lit[i] = std::any_of(points.begin(), points.end(), [&](Vec3 at) { return sunlit(at, faces[i]); });
    }));

    // Splits of each triangle until a cell is no larger than half a square texel, the area of a texel triangle.
    std::vector<unsigned> levels(scene.world_triangles.size());
    finish(map_parallel_for(levels.size(), workers, [&](std::size_t i) {
        const auto normal = cross3(rays.triangles[i].e1, rays.triangles[i].e2);
        double area = std::sqrt(dot3(normal, normal)) * .5;
        for (; area > luxel_size * luxel_size * .5; area *= .25)
            ++levels[i];
    }));
    const unsigned deepest = levels.empty() ? 0 : *std::max_element(levels.begin(), levels.end());
    // Faces by depth, deepest first: the faces split more than l times are the first deeper[l] of that order, and
    // rank is the place of a face in it.
    std::vector<std::size_t> deeper(deepest + 1), rank(levels.size());
    for (const auto depth : levels)
        if (depth)
            ++deeper[depth - 1];
    for (unsigned l = deepest; l-- > 0;)
        deeper[l] += deeper[l + 1];
    {
        auto next = deeper; // the rank of the next face of each depth
        for (std::size_t face = 0; face < levels.size(); ++face)
            rank[face] = next[levels[face]]++;
    }
    struct Found
    {
        Vec3 origin;
        std::uint8_t lit{};
    };
    // Cells first to end of 1 face. Every face of a level has as many cells, so a level that few faces reach is dealt
    // in pieces of a face, 1 worker's count of them for each worker: no worker then holds a whole face while the
    // others have none.
    struct Piece
    {
        std::size_t face{};
        std::uint64_t first{}, end{};
    };
    std::vector<Piece> pieces;
    std::vector<std::vector<Found>> found;
    const std::uint64_t threads = probe_workers(workers);
    // The sun ray of every cell of the level before and of this one, for the faces that go deeper, by rank. The
    // middle child of a cell has the cell's own center, so it takes the cell's ray instead of tracing it again.
    std::vector<std::uint8_t> before, now;
    ApexLightProbeSet placed;
    std::vector<std::uint8_t> sides; // probe_sun_sides of placed
    std::size_t placed_origins = 0;  // origins the lookup is built over; none before the first level
    for (unsigned level = 1; level <= deepest && origins.size() < capacity; ++level)
    {
        // The engine's own lookup over the probes placed so far. A level that added none leaves it as it is.
        const bool same_probes = placed_origins == origins.size();
        if (!same_probes)
        {
            placed.refs.clear();
            placed.refs.reserve(origins.size());
            for (std::size_t i = 0; i < origins.size(); ++i)
                if (i >= unlisted.size() || !unlisted[i])
                    placed.refs.push_back(
                        {{float(origins[i].x), float(origins[i].y), float(origins[i].z)}, std::uint32_t(i), -1});
            placed.probes.resize(origins.size());
            const auto nodes = probe_tree(placed.refs, workers);
            placed.tree.resize(nodes.size() / 8);
            for (std::size_t i = 0; i < placed.tree.size(); ++i)
                placed.tree[i] = {d(nodes, i * 8), d(nodes, i * 8 + 4)};
            sides = probe_sun_sides(placed, lit);
            placed_origins = origins.size();
        }
        const std::uint64_t cells = std::uint64_t(1) << (2 * level), quarter = cells / 4;
        const std::size_t here = deeper[level - 1], on = deeper[level]; // faces of this level, and those that go deeper
        const bool known = !before.empty();
        // The rays are kept in the scratch budget the workers cannot claim, and the workers are dealt the rest, so
        // as many run as without the rays. A level they do not fit traces every cell.
        const std::size_t claimed = std::min<std::size_t>(
            workers.memory_budget_bytes,
            std::max<std::size_t>(threads * workers.bytes_per_worker, map_parallel_min_memory));
        const std::size_t room = workers.memory_budget_bytes - claimed;
        const bool keep = on && before.size() <= room && on <= (room - before.size()) / cells;
        now.assign(keep ? on * std::size_t(cells) : 0, std::uint8_t{});
        ParallelOptions dealt = workers;
        dealt.memory_budget_bytes -= before.size() + now.size();
        const std::uint64_t parts = std::max<std::uint64_t>(1, threads * threads / here);
        const std::uint64_t grain = (cells + parts - 1) / parts;
        pieces.clear();
        for (std::size_t face = 0; face < levels.size(); ++face)
            if (levels[face] >= level)
                for (std::uint64_t first = 0; first < cells; first += grain)
                    pieces.push_back({face, first, std::min(cells, first + grain)});
        if (found.size() < pieces.size())
            found.resize(pieces.size());
        finish(map_parallel_for(pieces.size(), dealt, [&](std::size_t job) {
            const auto face = pieces[job].face;
            const auto &t = rays.triangles[face];
            const auto lift = normalized(cross(t.e1, t.e2)) * .01;
            const std::uint8_t *parent = known ? before.data() + rank[face] * std::size_t(quarter) : nullptr;
            std::uint8_t *kept = keep && levels[face] > level ? now.data() + rank[face] * std::size_t(cells) : nullptr;
            for (std::uint64_t cell = pieces[job].first; cell < pieces[job].end; ++cell)
            {
                if (!(cell & 1023) && workers.cancel && workers.cancel->load(std::memory_order_relaxed))
                    return;
                // Each base-4 digit picks a corner child, or the middle one, which is the parent mirrored about
                // its center: (u, v) is the cell center and size its signed edge fraction.
                double u = 1. / 3, v = 1. / 3, size = 1;
                for (unsigned k = 0; k < level; ++k)
                {
                    const unsigned child = unsigned(cell >> (2 * k)) & 3;
                    size *= .5;
                    if (child == 3)
                        size = -size;
                    else
                    {
                        u += size * ((child == 1 ? 1. : 0.) - 1. / 3);
                        v += size * ((child == 2 ? 1. : 0.) - 1. / 3);
                    }
                }
                // The last digit is the middle child: the point and the sun ray of the cell it splits.
                const bool middle = parent && cell / quarter == 3;
                if (middle && same_probes)
                {
                    // The lookup is the one that cell had too, and no cell of its level disagreed with its probe.
                    if (kept)
                        kept[cell] = parent[cell % quarter];
                    continue;
                }
                // t.a + t.e1 * u + t.e2 * v + lift, written out so it needs no call.
                const Vec3 origin{t.a.x + t.e1.x * u + t.e2.x * v + lift.x, t.a.y + t.e1.y * u + t.e2.y * v + lift.y,
                                  t.a.z + t.e1.z * u + t.e2.z * v + lift.z};
                const float at[3]{float(origin.x), float(origin.y), float(origin.z)};
                const std::uint8_t own = middle ? parent[cell % quarter] : std::uint8_t(sunlit(origin, face));
                if (kept)
                    kept[cell] = own;
                // Only a probe that disagrees with the cell adds one: where none in reach does, neither does the
                // nearest, whichever it is.
                if (probes_agree(placed, lit, sides, at, own))
                    continue;
                const auto nearest = apex_lightprobe_lookup(placed, at);
                if (nearest < 0 || lit[placed.refs[std::size_t(nearest)].probe] != own)
                    found[job].push_back({origin, own});
            }
        }));
        for (std::size_t job = 0; job < pieces.size(); ++job)
        {
            for (const auto &probe : found[job])
                if (origins.size() < capacity)
                {
                    origins.push_back(probe.origin);
                    faces.push_back(pieces[job].face);
                    lit.push_back(probe.lit);
                }
            found[job].clear();
        }
        before.swap(now);
    }
}

// What the GPU traced of the probe rays to surfaces, and why it traced less than it could.
struct ProbeGpuReport
{
    std::uint64_t rays{}, known{};
    std::vector<std::string> notes;
};
// The GPU side of the probe jobs. Of every sample it writes 1 record: what each kind of ray found, 1 block after the
// other, 0 where the CPU has to decide. A kind the GPU cannot trace, or fails at, leaves its block 0.
class ProbeTracer final : public JobTracer
{
  public:
    explicit ProbeTracer(ProbeGpuReport &to) : report(to)
    {
    }
    ~ProbeTracer() override
    {
        for (const auto &block : blocks)
            count(block);
    }
    // light: the rays find light from surfaces; samples whose light is known go without.
    void add(std::size_t bytes, const char *name, std::unique_ptr<MapGpuSurfaceRays> surface, bool light = false)
    {
        blocks.push_back({record, bytes, name, std::move(surface), nullptr, light});
        record += bytes;
    }
    void add(std::size_t bytes, const char *name, std::unique_ptr<MapGpuVisibility> shadows)
    {
        blocks.push_back({record, bytes, name, nullptr, std::move(shadows), false});
        record += bytes;
    }
    bool live() const
    {
        return std::any_of(blocks.begin(), blocks.end(),
                           [](const Block &block) { return block.surface || block.shadows; });
    }
    std::size_t max_batch_samples() const override
    {
        std::size_t most = live() ? (std::numeric_limits<std::size_t>::max)() : 0;
        for (const auto &block : blocks)
        {
            if (block.surface)
                most = std::min(most, block.surface->max_batch_samples());
            if (block.shadows)
                most = std::min(most, block.shadows->max_batch_samples());
        }
        return most;
    }
    std::size_t sample_bytes() const override
    {
        return record;
    }
    bool trace(const std::vector<MapVisibilitySample> &samples, std::vector<std::uint8_t> &states) override
    {
        std::vector<std::uint8_t> out(samples.size() * record), packed;
        std::string error;
        for (auto &block : blocks)
        {
            if (block.surface && !(block.light ? trace_light(block, samples, out.data(), error)
                                               : block.surface->trace(samples, out.data() + block.offset, record, error)))
                drop(block, error);
            if (!block.shadows)
                continue;
            if (!block.shadows->trace(samples, packed, error))
                drop(block, error);
            else if (packed.size() != samples.size() * block.bytes)
                drop(block, "its states are not 1 per source");
            else
                for (std::size_t i = 0; i < samples.size(); ++i)
                    std::memcpy(out.data() + i * record + block.offset, packed.data() + i * block.bytes, block.bytes);
        }
        if (!live())
            return false;
        states = std::move(out);
        return true;
    }

  private:
    struct Block
    {
        std::size_t offset{}, bytes{};
        const char *name{};
        std::unique_ptr<MapGpuSurfaceRays> surface;
        std::unique_ptr<MapGpuVisibility> shadows;
        bool light{};
    };
    // Of the samples whose light is not known yet.
    bool trace_light(Block &block, const std::vector<MapVisibilitySample> &samples, std::uint8_t *out,
                     std::string &error) const
    {
        std::vector<MapVisibilitySample> asked;
        std::vector<std::size_t> place;
        for (std::size_t i = 0; i < samples.size(); ++i)
            if (!samples[i].light_known)
            {
                asked.push_back(samples[i]);
                place.push_back(i);
            }
        if (asked.size() == samples.size())
            return block.surface->trace(samples, out + block.offset, record, error);
        std::vector<std::uint8_t> found(asked.size() * block.bytes);
        if (!block.surface->trace(asked, found.data(), block.bytes, error))
            return false;
        for (std::size_t i = 0; i < asked.size(); ++i)
            std::memcpy(out + place[i] * record + block.offset, found.data() + i * block.bytes, block.bytes);
        return true;
    }
    void count(const Block &block)
    {
        if (!block.surface)
            return;
        report.rays += block.surface->rays();
        report.known += block.surface->known();
    }
    void drop(Block &block, const std::string &why)
    {
        report.notes.push_back(std::string("The GPU stopped tracing the ") + block.name + " rays of the probes: " + why);
        count(block);
        block.surface.reset();
        block.shadows.reset();
    }
    ProbeGpuReport &report;
    std::vector<Block> blocks;
    std::size_t record{};
};

// notes: what the user should know of how the probes were traced.
void emit_probes(const CompileResult &scene, const bsp::StaticPropDictionary &props, bsp::Container &image,
                 BakedLightingOptions options, std::size_t samples, std::size_t &count,
                 std::vector<std::string> *notes = nullptr, std::vector<PhaseTiming> *timings = nullptr)
{
    std::vector<PhaseTiming> phases;
    PhaseClock clock{phases};
    for (auto id : probe_lumps)
        need(image.lumps[id].bytes.empty(), "Cannot replace an existing probe binding");
    options.memory_budget = map_memory_budget(options.memory_budget);
    auto total = scene.world_triangles.size() + props.instances.size() + scene.probe_markers.size() +
                 scene.lit_models.size();
    // Packed shadow-ray triangles are staged next to the probe rows.
    const std::size_t ray_bytes = scene.world_triangles.size() * sizeof(RayTriangle);
    need(total && total <= options.memory_budget / 128 && ray_bytes <= options.memory_budget - total * 128 &&
             scene.collision_bvh.size() <= (options.memory_budget - total * 128 - ray_bytes) / 4,
         "Probe staging exceeds bake budget");
    const auto sources = visibility_sources(scene, options);
    const auto ray_sources = sources.size(), first_sky = scene.lights.size() + std::size_t(scene.sun.enabled);
    // A probe of a placed model traces from every point of the model's space, the others from their own.
    const std::size_t space_rays =
        (light_space_points - 1) *
        (scene.lit_models.size() + std::size_t(std::count_if(props.instances.begin(), props.instances.end(),
                                                             [](const auto &p) { return p.light_space.has_value(); })));
    need(!ray_sources || !options.max_light_tests ||
             samples + total + space_rays <= options.max_light_tests / ray_sources,
         "Probe visibility exceeds the requested bake ray budget");
    const auto cubes = cube_origins(image.lumps[42].bytes);
    Bytes probes, indices, nodes(8), references, parent(28);
    // One probe per world triangle (centroid lifted off the face), one per static prop, one per info_lightprobe, one per
    // model entity, then the sun refinement. The game lights a model from the nearest probe alone, and a surface probe
    // knows its surface only (below a lintel it sees neither sky nor sun), so each model has one where it is lit.
    const std::size_t triangles = scene.world_triangles.size();
    ParallelOptions probing;
    probing.workers = options.workers;
    probing.cancel = options.cancel;
    probing.memory_budget_bytes = options.memory_budget - total * 128 - ray_bytes;
    std::vector<Vec3> origins(total);
    {
        const auto centered = map_parallel_for(triangles, probing, [&](std::size_t i) {
            const auto &v = scene.world_triangles[i].vertices;
            auto a = v[0].position, b = v[1].position, c = v[2].position;
            origins[i] = (a + b + c) * (1. / 3) + normalized(cross(b - a, c - a)) * .01;
        });
        need(!centered.cancelled && !(options.cancel && options.cancel->load()), "Probe bake cancelled");
    }
    for (std::size_t k = 0; k < props.instances.size(); ++k)
        origins[triangles + k] = props.instances[k].lighting_origin;
    std::copy(scene.probe_markers.begin(), scene.probe_markers.end(),
              origins.begin() + std::ptrdiff_t(triangles + props.instances.size()));
    std::vector<const CompileLightSpace *> spaces(total);
    for (std::size_t k = 0; k < props.instances.size(); ++k)
        if (const auto &space = props.instances[k].light_space)
            spaces[triangles + k] = &*space;
    for (std::size_t k = 0, first = total - scene.lit_models.size(); k < scene.lit_models.size(); ++k)
    {
        origins[first + k] = scene.lit_models[k].origin;
        spaces[first + k] = &scene.lit_models[k];
    }
    // The triangle each probe lies on, which its rays skip; props and markers lie on none.
    std::vector<std::size_t> faces(total, triangles);
    std::iota(faces.begin(), faces.begin() + std::ptrdiff_t(triangles), std::size_t{});
    const RayScene rays(scene, ray_sources, probing);
    const auto surface = scene.surface_light ? scene.surface_light : std::make_shared<const SurfaceLight>(scene, probing);
    // Light from surfaces at a probe: the sum over its points outside solids, and how many those are.
    struct ProbeBounce
    {
        std::array<std::array<double, 4>, 3> bands{};
        std::uint32_t in_open{};
        bool known{}; // gathered at every point of the probe
    };
    const auto add_bounce = [](ProbeBounce &to, const SurfaceLight::Gathered &around) {
        if (around.inside)
            return;
        ++to.in_open;
        for (unsigned c = 0; c < 3; ++c)
            for (unsigned k = 0; k < 4; ++k)
                to.bands[c][k] += around.bands[c][k];
    };
    // The rays that tell whether a point is in a solid are the rays that gather its surface light, so 1 pass asks
    // both and the answer is kept for the probe's row. It is kept in what the budget leaves beside the probe rows and
    // the scratch of every worker; a probe without one gathers when its row is worked out, which gives the same row.
    const std::size_t worker_bytes =
        std::max(map_parallel_min_memory, scene.collision_bvh.size() * sizeof(std::uint32_t));
    const auto spare = [&](std::size_t rows) {
        const std::size_t left = options.memory_budget - rows * 128 - ray_bytes,
                          scratch = std::size_t(map_worker_hard_limit) * worker_bytes;
        return left > scratch ? left - scratch : 0;
    };
    std::vector<ProbeBounce> gathered;
    if (total <= spare(total) / sizeof(ProbeBounce))
        gathered.resize(total);
    probing.memory_budget_bytes -= gathered.size() * sizeof(ProbeBounce);
    // The surface light's shape in GPU memory, the one the bake of that light traced against when it did. Both passes
    // below trace against it.
    // The threads that trace run one after the other, each ended before the pass returns.
    ProbeGpuReport gpu_report;
    std::shared_ptr<MapGpuSurfaceScene> gpu_scene;
    bool gpu_scene_tried = false;
    const auto surface_rays = [&](MapGpuSurfaceRays::Kind kind, const char *name, std::span<const Vec3> ways,
                                  std::size_t directions,
                                  const MapGpuComputeOptions &gpu_options) -> std::unique_ptr<MapGpuSurfaceRays> {
        std::string error;
        if (!gpu_scene_tried)
        {
            gpu_scene_tried = true;
            gpu_scene = MapGpuSurfaceScene::shared(*surface, gpu_options, error);
            if (!gpu_scene)
                gpu_report.notes.push_back("The CPU traced the rays from the probes to surfaces: " + error);
        }
        if (!gpu_scene)
            return nullptr;
        auto made = MapGpuSurfaceRays::create(gpu_scene, kind, ways, gpu_options, error);
        if (made && made->directions() != directions)
        {
            made.reset();
            error = "its directions are not those of the surface light";
        }
        if (!made)
            gpu_report.notes.push_back(std::string("The CPU traced the ") + name + " rays of the probes: " + error);
        return made;
    };
    const auto of_prop = [&](std::size_t probe) {
        return probe >= triangles && probe < triangles + props.instances.size();
    };
    // The placed model a probe belongs to: its rays to surfaces pass through that model.
    const auto own_of = [&](std::size_t probe) {
        return of_prop(probe) ? surface->instance(props.instances[probe - triangles].entity) : SurfaceLight::none;
    };
    clock.mark("ray scene");
    // The game finds the probe of a moving model by distance alone, so probes that do not speak for the open space
    // around them stay out of that lookup: those inside solids, and those of static props, which name their probe
    // themselves (retail maps list none of theirs either).
    std::vector<std::uint8_t> unlisted(total);
    std::fill_n(unlisted.begin() + std::ptrdiff_t(triangles), props.instances.size(), std::uint8_t(1));
    {
        // What the GPU knows of 1 point: the side each direction of the surface light meets the world from and, where
        // the light is kept, the surface each meets first.
        const std::size_t side_bytes = SurfaceLight::directions,
                          met_bytes = gathered.empty() ? 0 : SurfaceLight::directions * sizeof(SurfaceLight::Met);
        const auto side_samples = [&](std::size_t i, std::vector<MapVisibilitySample> &list) {
            if (unlisted[i])
                return;
            if (!spaces[i])
                list.push_back({origins[i], {}, std::uint32_t(faces[i])});
            else
                for (const auto at : light_space_samples(*spaces[i]))
                    list.push_back({at, {}, std::uint32_t(faces[i])});
        };
        const auto side_job = [&](std::size_t i, const std::uint8_t *record) {
            if (unlisted[i])
                return;
            const auto known = [&](std::size_t point) {
                return record ? std::span<const std::uint8_t>(record + point * (side_bytes + met_bytes), side_bytes)
                              : std::span<const std::uint8_t>();
            };
            if (gathered.empty())
            {
                if (!spaces[i])
                    unlisted[i] = surface->inside(origins[i], known(0));
                else
                {
                    const auto points = light_space_samples(*spaces[i]);
                    bool all = true;
                    for (std::size_t k = 0; all && k < points.size(); ++k)
                        all = surface->inside(points[k], known(k));
                    unlisted[i] = all;
                }
                return;
            }
            const auto around_at = [&](std::size_t point, Vec3 at, bool stop_in_solid) {
                std::array<SurfaceLight::Met, SurfaceLight::directions> met;
                std::span<const SurfaceLight::Met> met_around;
                if (record)
                {
                    std::memcpy(met.data(), record + point * (side_bytes + met_bytes) + side_bytes, met_bytes);
                    met_around = met;
                }
                return surface->around(at, SurfaceLight::none, stop_in_solid, met_around, known(point));
            };
            auto &bounce = gathered[i];
            if (!spaces[i])
            {
                // In a solid no model is given this probe and nobody asks for its light: the rays end there.
                const auto around = around_at(0, origins[i], true);
                unlisted[i] = around.in_solid;
                if (!around.complete)
                    return;
                add_bounce(bounce, around.light);
            }
            else
            {
                bool in_solid = true;
                const auto points = light_space_samples(*spaces[i]);
                for (std::size_t k = 0; k < points.size(); ++k)
                {
                    const auto around = around_at(k, points[k], false);
                    in_solid = in_solid && around.in_solid;
                    add_bounce(bounce, around.light);
                }
                unlisted[i] = in_solid;
            }
            bounce.known = true;
        };
        const JobTracerMaker side_tracer = [&](const MapGpuComputeOptions &gpu_options) -> std::unique_ptr<JobTracer> {
            auto tracer = std::make_unique<ProbeTracer>(gpu_report);
            tracer->add(side_bytes, "side",
                        surface_rays(MapGpuSurfaceRays::Kind::inside, "side", {}, SurfaceLight::directions, gpu_options));
            if (met_bytes)
                tracer->add(met_bytes, "surface",
                            surface_rays(MapGpuSurfaceRays::Kind::around, "surface", {}, SurfaceLight::directions,
                                         gpu_options));
            if (!tracer->live())
                return nullptr;
            return tracer;
        };
        const auto checked = run_traced_jobs(total, probing, side_tracer, side_samples, side_job);
        need(!checked.cancelled && !(options.cancel && options.cancel->load()), "Probe bake cancelled");
    }
    clock.mark("points inside solids");
    std::size_t total_placed = total; // probes there before the sun refinement
    // A map whose every probe is in a solid still needs a lookup.
    if (std::all_of(unlisted.begin(), unlisted.end(), [](auto x) { return x != 0; }))
        std::fill(unlisted.begin(), unlisted.end(), std::uint8_t(0));
    {
        std::size_t capacity =
            (options.memory_budget - ray_bytes - scene.collision_bvh.size() * sizeof(std::uint32_t)) / 128;
        if (options.max_light_tests && ray_sources)
            capacity = std::min(capacity, options.max_light_tests / ray_sources - samples - space_rays);
        ParallelOptions workers;
        workers.workers = options.workers;
        workers.cancel = options.cancel;
        workers.memory_budget_bytes =
            options.memory_budget - total * 128 - ray_bytes - gathered.size() * sizeof(ProbeBounce);
        workers.bytes_per_worker = worker_bytes;
        refine_sun_probes(scene, rays, workers, options.luxel_size, capacity, spaces, unlisted, origins, faces);
        total_placed = total;
        total = origins.size();
        spaces.resize(total);
        unlisted.resize(total);
        // The new probes take budget too; what was kept gives way when both no longer fit.
        if (gathered.size() > spare(total) / sizeof(ProbeBounce))
            gathered = std::vector<ProbeBounce>(); // frees it
    }
    clock.mark("probes where the sun changes");
    std::vector<ApexProbe48> packed_probes(total);
    std::vector<Ref> refs(total);
    std::vector<Vec3> sky_ways;
    for (std::size_t k = first_sky; k < sources.size(); ++k)
        sky_ways.push_back(sources[k].position);
    // What the GPU knows of 1 point: the surface each direction of the surface light meets first, the state of the
    // ray to each source, then the shade placed models cast along each sky direction.
    const std::size_t around_bytes = SurfaceLight::directions * sizeof(SurfaceLight::Met),
                      record_bytes = around_bytes + ray_sources + sky_ways.size();
    // The light from surfaces is kept from the pass above, so no ray asks for it again.
    const auto light_known = [&](std::size_t probe) { return probe < gathered.size() && gathered[probe].known; };
    auto probe_samples = [&](std::size_t probe, std::vector<MapVisibilitySample> &list) {
        const auto own = own_of(probe);
        const bool known = light_known(probe);
        if (!spaces[probe])
            list.push_back({origins[probe], {}, std::uint32_t(faces[probe]), own, known});
        else
            for (const auto at : light_space_samples(*spaces[probe]))
                list.push_back({at, {}, std::uint32_t(faces[probe]), own, known});
    };
    // lit false: no model is given the probe, so nothing is traced for it and its row holds the ambient light alone.
    auto sample = [&](std::size_t probe, const std::uint8_t *states, bool lit) {
        if (options.cancel && options.cancel->load(std::memory_order_relaxed))
            return;
        const std::size_t ignored = faces[probe];
        std::array<std::array<double, 4>, 3> sh{};
        Vec3 sky{};
        bool sunlit = false;
        // Points of a model's space that see no light at all are inside a solid or in the dark. They say nothing about
        // the rest of the model, so the mean is over the points that see some.
        std::size_t seeing = 0;
        const auto own = own_of(probe);
        // The surfaces the GPU found around a point, from the point's record.
        const auto met_of = [&](const std::uint8_t *record, auto &met) {
            if (!record)
                return std::span<const SurfaceLight::Met>();
            std::memcpy(met.data(), record, around_bytes);
            return std::span<const SurfaceLight::Met>(met);
        };
        std::array<SurfaceLight::Met, SurfaceLight::directions> met;
        // Light from surfaces, over the points outside solids: it reaches those that see no lamp, sun or sky too.
        ProbeBounce bounce = lit && probe < gathered.size() ? gathered[probe] : ProbeBounce{};
        // A point of the sun refinement in a solid leaves the lookup below. The surfaces tell, so they are asked
        // first and the rest is left out for such a point.
        if (lit && probe >= total_placed)
        {
            add_bounce(bounce, surface->all_around(origins[probe], own, met_of(states, met)));
            bounce.known = true;
            lit = bounce.in_open != 0;
        }
        const bool gathered_before = bounce.known;
        const auto gather = [&](Vec3 origin, const std::uint8_t *record) {
            const std::uint8_t *seen = record ? record + around_bytes : nullptr;
            const auto shade =
                record ? std::span<const std::uint8_t>(seen + ray_sources, sky_ways.size()) : std::span<const std::uint8_t>();
            bool sees = false;
            for (std::size_t source = 0; source < scene.lights.size(); ++source)
            {
                const auto &light = scene.lights[source];
                auto delta = light.position - origin;
                double distance = length(delta);
                if (distance < 1e-6)
                    continue;
                auto dir = delta * (1 / distance);
                if (seen && seen[source] == map_visibility_blocked)
                    continue;
                // A light that sends nothing this far or this way adds nothing, whatever is in between: no ray.
                const double power = point_energy(light, distance, dir);
                if (power == 0)
                    continue;
                const double share = ray_light(rays, seen, source, source, origin, dir, distance, ignored,
                                               {options.luxel_size, -options.luxel_size / distance})
                                         .share;
                if (share <= 0)
                    continue;
                // First two Legendre bands of max(0, N.L).
                for (unsigned c = 0; c < 3; ++c)
                {
                    const double energy = power * share * light.color[c];
                    sees |= energy > 0;
                    sh[c][0] += .5 * energy * dir.x;
                    sh[c][1] += .5 * energy * dir.y;
                    sh[c][2] += .5 * energy * dir.z;
                    sh[c][3] += .25 * energy;
                }
            }
            sky = sky + sky_vector(sources, first_sky, [&](std::size_t k) {
                      const double share = ray_light(rays, seen, k, k, origin, sources[k].position,
                                                     std::numeric_limits<double>::infinity(), ignored,
                                                     {options.luxel_size, sky_spread(ray_sources - first_sky)})
                                               .share;
                      sees |= share > 0;
                      return share;
                  });
            sky = sky - surface->sky_shade(origin, {}, sky_ways, own, options.luxel_size, shade);
            if (!gathered_before)
                add_bounce(bounce, surface->all_around(origin, own, met_of(record, met)));
            // The game shadows the sun on a model per pixel and only skips it when the probe says 0, so 1 sunlit point
            // is enough.
            if (scene.sun.enabled &&
                ray_light(rays, seen, scene.lights.size(), scene.lights.size(), origin, scene.sun.direction,
                          std::numeric_limits<double>::infinity(), ignored, {options.luxel_size, 0})
                        .share > 0)
                sees = sunlit = true;
            seeing += sees;
        };
        if (lit)
        {
            if (const auto *space = spaces[probe])
            {
                const auto points = light_space_samples(*space);
                for (std::size_t i = 0; i < points.size(); ++i)
                    gather(points[i], states ? states + i * record_bytes : nullptr);
            }
            else
                gather(origins[probe], states);
        }
        const double share = seeing ? 1 / double(seeing) : 0;
        for (auto &channel : sh)
        {
            for (auto &value : channel)
                value *= share;
            channel[3] += options.ambient;
        }
        if (bounce.in_open)
            for (unsigned c = 0; c < 3; ++c)
                for (unsigned k = 0; k < 4; ++k)
                    sh[c][k] += bounce.bands[c][k] / double(bounce.in_open);
        else if (probe >= total_placed) // a refined point; the others were settled before
            unlisted[probe] = 1;
        const auto origin = origins[probe];
        ApexProbe48 packed{};
        for (auto &id : packed.light)
            id = -1;
        // ApexProbe48 sky.xyz is sky direction x visibility and sky.w sun visibility, all Q13. The engine lights
        // both with its own sky and sun colors, so neither goes into the ambient SH.
        const double sky_axes[3]{sky.x * share, sky.y * share, sky.z * share};
        for (unsigned axis = 0; axis < 3; ++axis)
            packed.sky[axis] = std::int16_t(std::lround(sky_axes[axis] * Profile::sky_unit));
        if (sunlit)
            packed.sky[3] = std::int16_t(Profile::sky_unit);
        for (unsigned c = 0; c < 3; ++c)
            for (unsigned k = 0; k < 4; ++k)
                packed.sh[c][k] = std::int16_t(std::round(std::clamp(sh[c][k] * Profile::sh_unit, -32768., 32767.)));
        packed_probes[probe] = packed;
        // A reference names the cubemap; a probe out of the lookup has none.
        std::int16_t cube = -1;
        if (!unlisted[probe])
        {
            const auto chosen = bsp::cubemap_volume_row(image, origin, cubes.size());
            cube = chosen ? std::int16_t(*chosen) : nearest_cube(cubes, origin);
        }
        refs[probe] = {{float(origin.x), float(origin.y), float(origin.z)}, std::uint32_t(probe), cube};
    };
    // Probes a model can be given are those of static props and those in the lookup; only they are traced. A point of
    // the sun refinement is in the lookup until its own rays say it is in a solid.
    std::vector<std::uint32_t> lit_probes;
    lit_probes.reserve(total);
    for (std::size_t probe = 0; probe < total; ++probe)
        if (of_prop(probe) || !unlisted[probe])
            lit_probes.push_back(std::uint32_t(probe));
        else
            sample(probe, nullptr, false);
    // What was kept and the list of jobs come out of the share of the visibility batches, never out of the workers'.
    const std::size_t kept = gathered.size() * sizeof(ProbeBounce),
                      listed = std::min(spare(total) - kept, lit_probes.size() * sizeof(std::uint32_t));
    ParallelOptions workers;
    workers.workers = options.workers;
    workers.cancel = options.cancel;
    workers.memory_budget_bytes = options.memory_budget - total * 128 - ray_bytes - kept - listed;
    workers.bytes_per_worker = worker_bytes;
    const JobTracerMaker probe_tracer = [&](const MapGpuComputeOptions &gpu_options) -> std::unique_ptr<JobTracer> {
        auto tracer = std::make_unique<ProbeTracer>(gpu_report);
        tracer->add(around_bytes, "surface",
                    surface_rays(MapGpuSurfaceRays::Kind::around, "surface", {}, SurfaceLight::directions, gpu_options),
                    true);
        std::unique_ptr<MapGpuVisibility> shadows;
        if (ray_sources && !rays.tree.collision_bvh.empty())
        {
            std::string error;
            shadows = MapGpuVisibility::create(rays.scene, rays.tree, sources, gpu_options, error);
            if (!shadows)
                rsr::load_trace("LightProbes: no GPU for the shadow rays: " + error);
        }
        tracer->add(ray_sources, "shadow", std::move(shadows));
        // Only placed models shade the sky; without them sky_shade() traces nothing.
        tracer->add(sky_ways.size(), "sky shade",
                    gpu_scene && gpu_scene->has_models() && !sky_ways.empty()
                        ? surface_rays(MapGpuSurfaceRays::Kind::shade, "sky shade", sky_ways, sky_ways.size(),
                                       gpu_options)
                        : nullptr);
        if (!tracer->live())
            return nullptr;
        return tracer;
    };
    const auto parallel = run_traced_jobs(
        lit_probes.size(), workers, probe_tracer,
        [&](std::size_t job, std::vector<MapVisibilitySample> &list) { probe_samples(lit_probes[job], list); },
        [&](std::size_t job, const std::uint8_t *states) { sample(lit_probes[job], states, true); });
    need(!parallel.cancelled && !(options.cancel && options.cancel->load()), "Probe bake cancelled");
    clock.mark("light of every probe");
    rsr::load_trace("LightProbes: the GPU traced " + std::to_string(gpu_report.rays) + " rays to surfaces and answered " +
                    std::to_string(gpu_report.known) + ", the CPU traced the others");
    if (notes)
        notes->insert(notes->end(), gpu_report.notes.begin(), gpu_report.notes.end());
    // The rows are the lump as it stands.
    static_assert(std::is_trivially_copyable_v<ApexProbe48>);
    probes.resize(total * sizeof(ApexProbe48));
    std::memcpy(probes.data(), packed_probes.data(), probes.size());
    for (std::size_t k = 0; k < props.instances.size(); ++k)
        add(indices, std::uint32_t(triangles + k));
    std::erase_if(refs, [&](const Ref &ref) { return unlisted[ref.probe] != 0; });
    nodes = probe_tree(refs, workers);
    // 5 dwords a row: the origin, the probe, and the cubemap in the low half of the last.
    constexpr std::size_t reference_bytes = 5 * sizeof(std::uint32_t);
    references.resize(refs.size() * reference_bytes);
    for (std::size_t i = 0; i < refs.size(); ++i)
    {
        std::uint32_t row[5];
        for (unsigned axis = 0; axis < 3; ++axis)
            row[axis] = std::bit_cast<std::uint32_t>(refs[i].origin[axis]);
        row[3] = refs[i].probe;
        row[4] = std::uint16_t(refs[i].cubemap);
        std::memcpy(references.data() + i * reference_bytes, row, reference_bytes);
    }
    put(parent, 16, unsigned(refs.size()));
    put(parent, 24, unsigned(nodes.size() / 8));
    image.lumps[Profile::parents].bytes = std::move(parent);
    image.lumps[Profile::probes].bytes = std::move(probes);
    image.lumps[Profile::indices].bytes = std::move(indices);
    image.lumps[Profile::tree].bytes = std::move(nodes);
    image.lumps[Profile::refs].bytes = std::move(references);
    count = total;
    clock.mark("probe lookup");
    if (timings)
        *timings = std::move(phases);
}

void project_probes(bsp::Container &image)
{
    if (std::none_of(std::begin(probe_lumps), std::end(probe_lumps),
                     [&](unsigned id) { return !image.lumps[id].bytes.empty(); }))
        return;
    bsp::StaticPropDictionary props;
    std::string error;
    need(bsp::validate_static_prop_dictionary(image.lumps[0x23].bytes, props, error), error);
    auto &l = image.lumps;
    ApexLightProbeSet set;
    std::vector<std::string> warnings;
    const auto &parent = l[Profile::parents].bytes;
    const bool read = apex_lightprobes_from_lumps(l[Profile::probes].bytes, l[Profile::indices].bytes,
                                                  l[Profile::tree].bytes, l[Profile::refs].bytes, parent, {},
                                                  props.instances.size(), set, warnings);
    if (!(read && warnings.empty() && set.has_tree() && set.prop_probe.size() == props.instances.size() &&
          parent.size() == 28 && bsp::check_probe_parents(image, error)))
    {
        std::string why = "Invalid native baked probe binding: " + std::to_string(set.probes.size()) + " probes, " +
                          std::to_string(set.prop_probe.size()) + " prop rows for " +
                          std::to_string(props.instances.size()) + " props, " + std::to_string(set.refs.size()) +
                          " references, " + std::to_string(set.tree.size()) + " tree nodes, " +
                          std::to_string(parent.size()) + " bytes of parent rows" + (error.empty() ? "" : ". " + error);
        for (const auto &warning : warnings)
            why += ". " + warning;
        throw std::runtime_error(why);
    }
    for (const auto &ref : set.refs)
        need(ref.cubemap == -1 || (ref.cubemap >= 0 && std::size_t(ref.cubemap) < l[42].bytes.size() / 16),
             "Probe references an absent cubemap");
    for (auto id : probe_lumps)
        l[id].bytes.clear();
}

// Samples sit this far off their surface, so a surface does not shadow itself.
constexpr double bake_surface_offset = .01;
using Point2 = std::array<double, 2>;
// Coplanar triangles that touch share 1 luxel lattice, so the texels on both sides of an edge between them are the
// same samples and the filtered light runs across the edge without a step. The lattice spans the whole surface:
// its outer edges lie on texel centers and its steps are never longer than the selected luxel size.
struct ChartLattice
{
    Vec3 origin, u, v, n;
    double step_u{}, step_v{};
    Point2 plane(Vec3 p) const
    {
        return {dot(p - origin, u), dot(p - origin, v)};
    }
};
struct WorkChart
{
    BakedLightingChart public_chart;
    Vec3 u, v, n;
    std::array<Vec3, 3> p, vertex_normal;
    std::array<Point2, 3> xy{}; // corners on the lattice plane, in map units
    std::uint32_t lattice{};
    int x0{}, y0{};
    bool flat{true}, degenerate{};
};
struct SurfacePoint
{
    Vec3 origin, normal;
};
double cross2(Point2 a, Point2 b, Point2 c)
{
    return (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
}
// Weights of the point of the triangle nearest to q; returns the squared distance to it.
double nearest_on_triangle(const std::array<Point2, 3> &t, Point2 q, std::array<double, 3> &weights)
{
    const double area = cross2(t[0], t[1], t[2]);
    if (area != 0)
    {
        const double a = cross2(t[1], t[2], q) / area, b = cross2(t[2], t[0], q) / area, c = 1 - a - b;
        if (a >= 0 && b >= 0 && c >= 0)
        {
            weights = {a, b, c};
            return 0;
        }
    }
    double best = std::numeric_limits<double>::infinity();
    for (std::size_t i = 0; i < 3; ++i)
    {
        const auto &a = t[i], &b = t[(i + 1) % 3];
        const double dx = b[0] - a[0], dy = b[1] - a[1], square = dx * dx + dy * dy;
        const double at =
            square > 0 ? std::clamp(((q[0] - a[0]) * dx + (q[1] - a[1]) * dy) / square, 0.0, 1.0) : 0.0;
        const double x = a[0] + dx * at - q[0], y = a[1] + dy * at - q[1], distance = x * x + y * y;
        if (distance < best)
        {
            best = distance;
            weights = {};
            weights[i] = 1 - at;
            weights[(i + 1) % 3] = at;
        }
    }
    return best;
}
// The largest and the smallest of a few values. The standard library compares an initializer list through a call, which
// costs more than the comparison where it is made for every texel.
template <class T> constexpr T most(T a, T b, T c)
{
    return std::max(std::max(a, b), c);
}
template <class T> constexpr T least(T a, T b, T c)
{
    return std::min(std::min(a, b), c);
}
// nearest_on_triangle for the points of a lattice row: the same distances, 2 points at a time. Each point goes through
// the operations of nearest_on_triangle in their order, so the results are the same to the last bit.
struct TriangleRow
{
    struct Edge
    {
        __m128d x, y, dx, dy, square, across; // across: the part of the way along the edge that the row decides
        bool point{};
    };
    std::array<Edge, 3> edges;
    __m128d row_y, area, a_row, a_x, a_step, b_row, b_x, b_step;
    bool flat{};
    TriangleRow(const std::array<Point2, 3> &t, double y)
    {
        row_y = _mm_set1_pd(y);
        const double whole = cross2(t[0], t[1], t[2]);
        flat = whole == 0;
        area = _mm_set1_pd(whole);
        a_row = _mm_set1_pd((t[2][0] - t[1][0]) * (y - t[1][1]));
        a_step = _mm_set1_pd(t[2][1] - t[1][1]);
        a_x = _mm_set1_pd(t[1][0]);
        b_row = _mm_set1_pd((t[0][0] - t[2][0]) * (y - t[2][1]));
        b_step = _mm_set1_pd(t[0][1] - t[2][1]);
        b_x = _mm_set1_pd(t[2][0]);
        for (std::size_t i = 0; i < 3; ++i)
        {
            const auto &a = t[i], &b = t[(i + 1) % 3];
            const double dx = b[0] - a[0], dy = b[1] - a[1], square = dx * dx + dy * dy;
            edges[i] = {_mm_set1_pd(a[0]),   _mm_set1_pd(a[1]),           _mm_set1_pd(dx), _mm_set1_pd(dy),
                        _mm_set1_pd(square), _mm_set1_pd((y - a[1]) * dy), !(square > 0)};
        }
    }
    __m128d distance(__m128d x) const
    {
        const __m128d zero = _mm_setzero_pd(), one = _mm_set1_pd(1);
        __m128d inside = zero;
        if (!flat)
        {
            const auto a = _mm_div_pd(_mm_sub_pd(a_row, _mm_mul_pd(a_step, _mm_sub_pd(x, a_x))), area),
                       b = _mm_div_pd(_mm_sub_pd(b_row, _mm_mul_pd(b_step, _mm_sub_pd(x, b_x))), area),
                       c = _mm_sub_pd(_mm_sub_pd(one, a), b);
            inside = _mm_and_pd(_mm_and_pd(_mm_cmpge_pd(a, zero), _mm_cmpge_pd(b, zero)), _mm_cmpge_pd(c, zero));
            if (_mm_movemask_pd(inside) == 3)
                return zero;
        }
        auto best = _mm_set1_pd(std::numeric_limits<double>::infinity());
        for (const auto &e : edges)
        {
            const auto at =
                e.point ? zero
                        : _mm_min_pd(one, _mm_max_pd(zero, _mm_div_pd(_mm_add_pd(_mm_mul_pd(_mm_sub_pd(x, e.x), e.dx),
                                                                                e.across),
                                                                     e.square)));
            const auto to_x = _mm_sub_pd(_mm_add_pd(e.x, _mm_mul_pd(e.dx, at)), x),
                       to_y = _mm_sub_pd(_mm_add_pd(e.y, _mm_mul_pd(e.dy, at)), row_y);
            best = _mm_min_pd(_mm_add_pd(_mm_mul_pd(to_x, to_x), _mm_mul_pd(to_y, to_y)), best);
        }
        return _mm_andnot_pd(inside, best);
    }
    // Of 4 points: their distances in the precision the owners are compared in.
    __m128 distances(const double *x) const
    {
        return _mm_movelh_ps(_mm_cvtpd_ps(distance(_mm_loadu_pd(x))), _mm_cvtpd_ps(distance(_mm_loadu_pd(x + 2))));
    }
};
// The box of a triangle on its lattice plane. solid: the triangle is no sliver, so no point is nearer to it than to its
// box by more than plane_rounding, however nearest_on_triangle rounds.
constexpr double plane_rounding = 1e-9;
struct PlaneBox
{
    double lo[2]{}, hi[2]{};
    bool solid{};
    PlaneBox(const std::array<Point2, 3> &t)
    {
        constexpr double sliver = 1e-3;
        for (std::size_t axis = 0; axis < 2; ++axis)
        {
            lo[axis] = least(t[0][axis], t[1][axis], t[2][axis]);
            hi[axis] = most(t[0][axis], t[1][axis], t[2][axis]);
        }
        const double wide = hi[0] - lo[0], tall = hi[1] - lo[1];
        solid = std::abs(cross2(t[0], t[1], t[2])) >= sliver * (wide * wide + tall * tall);
    }
};
// Two triangles of one plane that overlap or come within `reach` of each other.
bool triangles_touch(const std::array<Point2, 3> &a, const std::array<Point2, 3> &b, double reach)
{
    std::array<double, 3> weights;
    for (std::size_t i = 0; i < 3; ++i)
        if (nearest_on_triangle(a, b[i], weights) <= reach * reach ||
            nearest_on_triangle(b, a[i], weights) <= reach * reach)
            return true;
    for (std::size_t i = 0; i < 3; ++i)
        for (std::size_t j = 0; j < 3; ++j)
        {
            const auto &p = a[i], &q = a[(i + 1) % 3], &r = b[j], &s = b[(j + 1) % 3];
            if (cross2(p, q, r) * cross2(p, q, s) < 0 && cross2(r, s, p) * cross2(r, s, q) < 0)
                return true;
        }
    return false;
}
// Box tree over the charts, for finding the ones near a region.
struct ChartTree
{
    struct Box
    {
        std::array<double, 3> lo, hi;
        void add(Vec3 p)
        {
            const std::array<double, 3> v{p.x, p.y, p.z};
            for (std::size_t i = 0; i < 3; ++i)
            {
                lo[i] = std::min(lo[i], v[i]);
                hi[i] = std::max(hi[i], v[i]);
            }
        }
        void grow(double by)
        {
            for (std::size_t i = 0; i < 3; ++i)
            {
                lo[i] -= by;
                hi[i] += by;
            }
        }
        bool touches(const Box &o) const
        {
            for (std::size_t i = 0; i < 3; ++i)
                if (lo[i] > o.hi[i] || hi[i] < o.lo[i])
                    return false;
            return true;
        }
        static Box empty()
        {
            constexpr double inf = std::numeric_limits<double>::infinity();
            return {{inf, inf, inf}, {-inf, -inf, -inf}};
        }
    };
    struct Node
    {
        Box box;
        std::uint32_t first{}, count{}; // count 0: children are the next node and node `first`
    };
    const std::vector<WorkChart> &charts;
    std::vector<std::uint32_t> items;
    std::vector<Node> nodes;
    static constexpr std::size_t leaf = 4;
    static constexpr std::size_t bytes_per_chart = sizeof(std::uint32_t) + sizeof(Node);
    // The charts of 1 subtree in `items`, and the place of its root in `nodes`.
    struct Part
    {
        std::size_t first{}, count{}, at{};
    };
    // The tree is the one a depth-first build gives, node for node. A subtree over a given number of charts always has
    // the same number of nodes, so every subtree knows its place in `nodes` before it is built and subtrees are built
    // side by side: the top of the tree level by level, each node of a level on its own worker, until a level holds a
    // worker's share of subtrees for every worker (the bake sizes its bands the same way); each of those subtrees is
    // then built whole by 1 worker.
    explicit ChartTree(const std::vector<WorkChart> &source, ParallelOptions workers = {}) : charts(source)
    {
        items.reserve(charts.size());
        for (std::size_t i = 0; i < charts.size(); ++i)
            if (!charts[i].degenerate)
                items.push_back(std::uint32_t(i));
        if (items.empty())
            return;
        nodes.resize(node_counts(items.size())[0]);
        workers.cancel = nullptr; // a partly built tree is of no use to the bake, which checks for cancellation itself
        const std::size_t threads =
            workers.workers ? std::min(workers.workers, map_available_cpus()) : map_available_cpus();
        std::vector<Part> level(1, Part{0, items.size(), 0}), below;
        while (!level.empty() && level.size() < threads * threads)
        {
            below.assign(level.size() * 2, Part{});
            map_parallel_for(level.size(), workers,
                             [&](std::size_t i) { split(level[i], below[2 * i], below[2 * i + 1]); });
            // A leaf has no halves: its 2 places stay empty.
            std::erase_if(below, [](const Part &part) { return !part.count; });
            level.swap(below);
        }
        map_parallel_for(level.size(), workers, [&](std::size_t i) { build(level[i]); });
    }
    static Box box_of(const WorkChart &chart)
    {
        auto box = Box::empty();
        for (const auto &p : chart.p)
            box.add(p);
        return box;
    }
    // Nodes of a subtree over `count` charts, and of one over 1 chart more.
    static std::array<std::size_t, 2> node_counts(std::size_t count)
    {
        if (count < leaf)
            return {1, 1};
        const auto half = node_counts(count / 2);
        const std::size_t uneven = 1 + half[0] + half[1], low = 1 + 2 * half[0], high = 1 + 2 * half[1];
        return {count <= leaf ? 1 : count % 2 ? uneven : low, count % 2 ? high : uneven};
    }
    // Sets the node of 1 subtree: its box and, unless it is a leaf, its 2 halves.
    bool split(const Part &part, Part &low, Part &high)
    {
        auto &node = nodes[part.at];
        node = {Box::empty(), std::uint32_t(part.first), std::uint32_t(part.count)};
        for (std::size_t i = part.first; i < part.first + part.count; ++i)
            for (const auto &p : charts[items[i]].p)
                node.box.add(p);
        if (part.count <= leaf)
            return false;
        std::size_t axis = 0;
        const auto &box = node.box;
        for (std::size_t i = 1; i < 3; ++i)
            if (box.hi[i] - box.lo[i] > box.hi[axis] - box.lo[axis])
                axis = i;
        auto key = [&](std::uint32_t i) {
            const auto sum = charts[i].p[0] + charts[i].p[1] + charts[i].p[2];
            return axis == 0 ? sum.x : axis == 1 ? sum.y : sum.z;
        };
        const auto half = part.count / 2;
        const auto begin = items.begin() + std::ptrdiff_t(part.first);
        std::nth_element(begin, begin + std::ptrdiff_t(half), begin + std::ptrdiff_t(part.count),
                         [&](std::uint32_t a, std::uint32_t b) {
                             const double x = key(a), y = key(b);
                             return x != y ? x < y : a < b;
                         });
        low = {part.first, half, part.at + 1};
        high = {part.first + half, part.count - half, part.at + 1 + node_counts(half)[0]};
        node.first = std::uint32_t(high.at);
        node.count = 0;
        return true;
    }
    void build(const Part &part)
    {
        Part low, high;
        if (split(part, low, high))
        {
            build(low);
            build(high);
        }
    }
    template <class Visit> void query(const Box &box, std::vector<std::uint32_t> &stack, Visit &&visit) const
    {
        stack.clear();
        if (!nodes.empty())
            stack.push_back(0);
        while (!stack.empty())
        {
            const auto at = stack.back();
            stack.pop_back();
            const auto &node = nodes[at];
            if (!node.box.touches(box))
                continue;
            if (!node.count)
            {
                stack.push_back(node.first);
                stack.push_back(at + 1);
                continue;
            }
            for (std::uint32_t i = node.first; i < node.first + node.count; ++i)
                if (box_of(charts[items[i]]).touches(box))
                    visit(items[i]);
        }
    }
};
// Groups coplanar touching charts, largest first, and gives each group its lattice.
std::vector<ChartLattice> build_lattices(std::vector<WorkChart> &charts, const ChartTree &tree, double luxel,
                                         const std::atomic_bool *cancel, const ParallelOptions &workers)
{
    constexpr auto none = (std::numeric_limits<std::uint32_t>::max)();
    std::vector<ChartLattice> lattices;
    std::vector<std::uint32_t> seeds(charts.size()), members, stack;
    std::iota(seeds.begin(), seeds.end(), 0u);
    for (auto &chart : charts)
        chart.lattice = none;
    // Each area is worked out once, not twice per comparison, and the charts are sorted on all workers. The order is
    // total (area, then index), so it is the same one whichever way it is sorted.
    std::vector<double> areas(charts.size());
    for (std::size_t i = 0; i < charts.size(); ++i)
    {
        const auto &p = charts[i].p;
        areas[i] = length(cross(p[1] - p[0], p[2] - p[0]));
    }
    map_parallel_sort(seeds.begin(), seeds.end(), workers, [&](std::uint32_t a, std::uint32_t b) {
        const double x = areas[a], y = areas[b];
        return x != y ? x > y : a < b;
    });
    areas = {};
    for (const auto seed : seeds)
    {
        if (charts[seed].lattice != none)
            continue;
        need(!(cancel && cancel->load(std::memory_order_relaxed)), "Native lightmap bake cancelled");
        const auto id = std::uint32_t(lattices.size());
        ChartLattice lattice;
        lattice.origin = charts[seed].p[0];
        lattice.n = charts[seed].n;
        lattice.u = charts[seed].u;
        lattice.v = charts[seed].v;
        members.assign(1, seed);
        charts[seed].lattice = id;
        auto place = [&](WorkChart &chart) {
            for (std::size_t k = 0; k < 3; ++k)
                chart.xy[k] = lattice.plane(chart.p[k]);
        };
        place(charts[seed]);
        if (!charts[seed].degenerate)
            for (std::size_t at = 0; at < members.size(); ++at)
            {
                auto box = ChartTree::box_of(charts[members[at]]);
                box.grow(bake_surface_offset);
                const auto from = members[at];
                tree.query(box, stack, [&](std::uint32_t i) {
                    auto &chart = charts[i];
                    if (chart.lattice != none || dot(chart.n, lattice.n) <= 0)
                        return;
                    for (const auto &p : chart.p)
                        if (std::abs(dot(p - lattice.origin, lattice.n)) > bake_surface_offset)
                            return;
                    place(chart);
                    if (!triangles_touch(charts[from].xy, chart.xy, bake_surface_offset))
                        return;
                    chart.lattice = id;
                    members.push_back(i);
                });
            }
        std::sort(members.begin(), members.end());
        // The longest edge sets the direction, so an edge 2 curved segments share gets the same samples on both.
        double longest = 0;
        for (const auto i : members)
            for (std::size_t k = 0; k < 3; ++k)
            {
                const auto edge = charts[i].p[(k + 1) % 3] - charts[i].p[k];
                const auto along = edge - lattice.n * dot(edge, lattice.n);
                if (const double size = length(along); size > longest)
                {
                    longest = size;
                    lattice.u = along * (1 / size);
                }
            }
        lattice.v = cross(lattice.n, lattice.u);
        constexpr double inf = std::numeric_limits<double>::infinity();
        Point2 lo{inf, inf}, hi{-inf, -inf};
        for (const auto i : members)
            for (const auto &p : charts[i].p)
            {
                const auto at = lattice.plane(p);
                for (std::size_t k = 0; k < 2; ++k)
                {
                    lo[k] = std::min(lo[k], at[k]);
                    hi[k] = std::max(hi[k], at[k]);
                }
            }
        lattice.origin = lattice.origin + lattice.u * lo[0] + lattice.v * lo[1];
        auto step = [&](double extent) { return extent > 0 ? extent / std::ceil(extent / luxel) : luxel; };
        lattice.step_u = step(hi[0] - lo[0]);
        lattice.step_v = step(hi[1] - lo[1]);
        for (const auto i : members)
            place(charts[i]);
        lattices.push_back(lattice);
    }
    return lattices;
}
// The point of a chart's triangle nearest to a point of its lattice, lifted onto the smooth surface its vertex
// normals describe, so the flat segments of a curve do not shadow each other where the light grazes them.
// b: the weights of the triangle's corners at that point. A point is a function of its chart and weights alone, so
// texels that reach the same weights of the same chart take 1 sample.
SurfacePoint weighted_point(const WorkChart &chart, const std::array<double, 3> &b)
{
    auto p = chart.p[0] * b[0] + chart.p[1] * b[1] + chart.p[2] * b[2];
    auto normal = chart.n;
    if (!chart.flat)
    {
        const auto smooth = chart.vertex_normal[0] * b[0] + chart.vertex_normal[1] * b[1] +
                            chart.vertex_normal[2] * b[2];
        if (dot(smooth, chart.n) > 0)
            normal = normalized(smooth);
        Vec3 lift{};
        for (std::size_t k = 0; k < 3; ++k)
            lift = lift - chart.vertex_normal[k] * (b[k] * std::min(0.0, dot(p - chart.p[k], chart.vertex_normal[k])));
        p = p + lift;
    }
    return {p + chart.n * bake_surface_offset, normal};
}
SurfacePoint surface_point(const WorkChart &chart, Point2 at)
{
    std::array<double, 3> b{1, 0, 0};
    if (!chart.degenerate)
        nearest_on_triangle(chart.xy, at, b);
    return weighted_point(chart, b);
}
// Solids and open surfaces around a texel, used to tell samples that lie inside or behind them from samples the
// player can see.
struct NearSurfaces
{
    std::vector<std::uint32_t> stack;
    std::vector<const CompileCollision *> solids;
    std::vector<std::size_t> triangles;
    // An open surface as the samples of a run of texels see it: its box, and its plane in the axes of their lattice.
    struct Surface
    {
        std::size_t triangle{};
        ChartTree::Box box;
        std::array<double, 3> normal;
        double distance{}, size{};
        bool solid{};
        // Every point of the box (in the axes of the lattice) is on 1 side of the plane, so no way between 2 of them
        // meets the surface. margin is far above what the test of a ray against a triangle rounds by; it holds for
        // triangles that are not slivers, those are always tested.
        bool aside(const ChartTree::Box &points) const
        {
            constexpr double margin = 1e-3;
            double side = -distance, reach = margin * size;
            for (std::size_t i = 0; i < 3; ++i)
            {
                side += normal[i] * (points.lo[i] + points.hi[i]) * .5;
                reach += std::abs(normal[i]) * (points.hi[i] - points.lo[i]) * .5;
            }
            return solid && std::abs(side) > reach;
        }
    };
    std::vector<Surface> surfaces; // of the last collect, one for each of its triangles
    // The planes of the collected surfaces in the axes of a lattice.
    void measure(const RayScene &rays, const ChartLattice &lattice)
    {
        constexpr double sliver = 1e-6, square = 1e-9;
        const auto &u = lattice.u, &v = lattice.v, &n = lattice.n;
        const bool upright = std::abs(dot3(u, u) - 1) < square && std::abs(dot3(v, v) - 1) < square &&
                             std::abs(dot3(n, n) - 1) < square && std::abs(dot3(u, v)) < square &&
                             std::abs(dot3(u, n)) < square && std::abs(dot3(v, n)) < square;
        for (auto &surface : surfaces)
        {
            const auto &t = rays.triangles[surface.triangle];
            const auto normal = cross3(t.e1, t.e2);
            surface.normal = {dot3(normal, u), dot3(normal, v), dot3(normal, n)};
            surface.distance = dot3(normal, minus(t.a, lattice.origin));
            surface.size = std::sqrt(dot3(normal, normal));
            surface.solid = upright && surface.size > sliver * (dot3(t.e1, t.e1) + dot3(t.e2, t.e2));
        }
    }
    void collect(const RayScene &rays, const ChartTree::Box &box)
    {
        solids.clear();
        triangles.clear();
        surfaces.clear();
        visit(rays.scene, box, [&](const CompileCollision &primitive) {
            if (primitive.kind == CompileCollision::Kind::ConvexBrush && primitive.triangle_count &&
                !primitive.planes.empty())
                solids.push_back(&primitive);
        });
        visit(rays.tree, box, [&](const MapRayTree::Leaf &leaf) {
            for (std::size_t j = leaf.first_triangle; j < leaf.first_triangle + leaf.triangle_count; ++j)
            {
                if (!rays.loose[j] || rays.see_through(j)) // what is behind a fence is still seen
                    continue;
                auto bounds = ChartTree::Box::empty();
                for (const auto &vertex : rays.scene.world_triangles[j].vertices)
                    bounds.add(vertex.position);
                if (bounds.touches(box))
                {
                    triangles.push_back(j);
                    surfaces.push_back({j, bounds});
                }
            }
        });
    }
    // Calls leaf(primitive) for every leaf of a collision or ray tree whose box touches box.
    template <class Tree, class Leaf> void visit(const Tree &scene, const ChartTree::Box &box, Leaf &&leaf)
    {
        stack.clear();
        if (scene.collision_bvh.empty())
            return;
        stack.push_back(0);
        std::size_t visited = 0;
        while (!stack.empty())
        {
            need(++visited <= scene.collision_bvh.size(), "Cyclic or multiply referenced bake BVH");
            const auto index = stack.back();
            stack.pop_back();
            need(index < scene.collision_bvh.size(), "Invalid bake BVH node");
            const auto &node = scene.collision_bvh[index];
            const int types[4]{node.childType0, node.childType1, node.childType2, node.childType3};
            const std::uint32_t children[4]{node.index0, node.index1, node.index2, node.index3};
            for (std::size_t slot = 0; slot < 4; ++slot)
            {
                if (types[slot] == 1)
                    continue;
                bool near = true;
                for (std::size_t axis = 0; axis < 3 && near; ++axis)
                    near = node.bounds[axis * 8 + slot] * scene.collision_quantum <= box.hi[axis] &&
                           node.bounds[axis * 8 + 4 + slot] * scene.collision_quantum >= box.lo[axis];
                if (!near)
                    continue;
                if (types[slot] == 0)
                {
                    stack.push_back(children[slot]);
                    continue;
                }
                need(children[slot] < scene.collision_primitives.size(), "Invalid bake collision primitive");
                leaf(scene.collision_primitives[children[slot]]);
            }
        }
    }
    bool inside_solid(Vec3 p) const
    {
        for (const auto *solid : solids)
            if (std::all_of(solid->planes.begin(), solid->planes.end(), [&](const CollisionPlane &plane) {
                    return dot(plane.normal, p) - plane.distance < -ray_contact_distance;
                }))
                return true;
        return false;
    }
    // The first open surface between p and q is crossed from its back: p is behind it.
    bool behind_surface(const RayScene &rays, Vec3 p, Vec3 q, std::size_t ignored) const
    {
        return behind_surface(rays, p, q, ignored, triangles);
    }
    static bool behind_surface(const RayScene &rays, Vec3 p, Vec3 q, std::size_t ignored,
                               std::span<const std::size_t> triangles)
    {
        const auto delta = q - p;
        const double size = length(delta);
        if (triangles.empty() || size <= ray_contact_distance)
            return false;
        const auto dir = delta * (1 / size);
        double first = size;
        bool behind = false;
        for (const auto j : triangles)
        {
            double distance = 0;
            if (j == ignored || !triangle_distance(rays.triangles[j], p, dir, distance) ||
                distance < -ray_contact_distance || distance >= size)
                continue;
            const bool back = dot(cross(rays.triangles[j].e1, rays.triangles[j].e2), dir) > 0;
            if (distance < first || (distance == first && !back))
            {
                first = distance;
                behind = back;
            }
        }
        return behind;
    }
};
struct Page
{
    unsigned width{}, height{};
    Bytes first, second;
};
// Sky components decode to -1..1, so 255 is outside the encoding.
bool sky_texel_valid(const Bytes &b, std::size_t p)
{
    return b.at(p) < 255 && b.at(p + 1) < 255 && b.at(p + 2) < 255;
}
bool same_lump(const bsp::Lump &a, const bsp::Lump &b)
{
    return a.version == b.version && a.four_cc == b.four_cc && a.bytes == b.bytes;
}
void validate_baked_atlas(const bsp::Container &image)
{
    // S3 internal type1 pages: skyRGBA pair (lump 0x62) plus the realtime-light companion (lump 0x69):
    // R32_UINT light IDs and BC5_UNORM visibilities at twice page height, 6 bytes per texel, pages
    // contiguous (retail canyonlands).
    const auto &headers = image.lumps[0x53].bytes;
    const auto &sky = image.lumps[0x62].bytes;
    need(!headers.empty() && headers.size() % 8 == 0 && headers.size() / 8 <= lightmap_format().max_pages,
         "Baked lightmap page count/stride invalid");
    need(image.lumps[0x5a].bytes.empty(), "Unexpected legacy realtime lightmap companion");
    for (unsigned id : {0x53u, 0x62u, 0x69u})
        need(image.lumps[id].version == 0 && !image.lumps[id].four_cc,
             "Compressed/versioned baked atlas is not admitted");
    std::size_t sky_bytes = 0, rt_bytes = 0;
    for (std::size_t hp = 0; hp < headers.size(); hp += 8)
    {
        auto width = w(headers, hp + 4), height = w(headers, hp + 6);
        need(d(headers, hp) == 1 && width && height, "Baked pages require zero-reserved type1 and nonzero dimensions");
        std::size_t texels = std::size_t(width) * height, bytes = realtime_lightmap_companion_bytes(width, height);
        const auto component = lightmap_format().max_component_bytes;
        need(sky_bytes <= component && rt_bytes <= component && texels * 8 <= component - sky_bytes &&
                 bytes <= component - rt_bytes,
             "Baked sky/realtime atlas exceeds the format bytes per component");
        sky_bytes += texels * 8;
        rt_bytes += bytes;
    }
    need(sky.size() == sky_bytes, "Baked atlas byte extents differ from native page contract");
    need(image.lumps[0x69].bytes == empty_realtime_lightmap_companions(headers),
         "Baked realtime companion differs from the native per-page contract");
}
void emit_empty_realtime_atlas(bsp::Container &image)
{
    need(image.lumps[0x5a].bytes.empty(), "Unexpected legacy realtime lightmap companion");
    // Rebuilt for every page (pages added earlier, e.g. water, already carry the identical empty companion).
    image.lumps[0x69].bytes = empty_realtime_lightmap_companions(image.lumps[0x53].bytes);
    validate_baked_atlas(image);
}
}
std::array<std::uint8_t, 4> encode_native_lightmap_color(std::array<double, 3> color)
{
    double maximum = 0;
    for (auto &x : color)
    {
        need(std::isfinite(x) && x >= 0, "Nonfinite or negative baked irradiance");
        maximum = std::max(maximum, x);
    }
    unsigned alpha = maximum <= 1 ? 63 : static_cast<unsigned>(std::min(255.0, std::ceil(maximum * 64) - 1));
    double gain = (alpha + 1) / 64.0;
    std::array<std::uint8_t, 4> result{};
    result[3] = std::uint8_t(alpha);
    for (std::size_t c = 0; c < 3; ++c)
        result[c] = std::uint8_t(std::lround(srgb(std::clamp(color[c] / gain, 0.0, 1.0)) * 255));
    return result;
}
std::array<double, 3> decode_native_lightmap_color(std::array<std::uint8_t, 4> pixel)
{
    std::array<double, 3> result{};
    for (std::size_t c = 0; c < 3; ++c)
        result[c] = linear(pixel[c] / 255.0) * (pixel[3] + 1) / 64.0;
    return result;
}
std::array<std::uint8_t, 4> encode_native_lightmap_sky(Vec3 sky, double sun_visibility)
{
    // Inverse of the shader's c * 2.007874 - 1 (2.007874 = 255 / 127).
    auto axis = [](double v) { return std::uint8_t(std::lround((std::clamp(v, -1., 1.) + 1) * 127)); };
    return {axis(sky.x), axis(sky.y), axis(sky.z),
            std::uint8_t(std::lround(std::clamp(sun_visibility, 0., 1.) * 255))};
}
std::array<double, 3> native_lightmap_sky_irradiance(std::array<std::uint8_t, 4> pixel, Vec3 normal,
                                                     Vec3 sun_direction, std::array<double, 3> sun,
                                                     std::array<double, 3> sky)
{
    const Vec3 s{pixel[0] / 127. - 1, pixel[1] / 127. - 1, pixel[2] / 127. - 1};
    const double l = length(s), n = dot(normal, s),
                 sky_term = std::clamp((std::max(l * l, n) + n) * l * .5, 0., 1.),
                 sun_term = std::max(0., dot(normal, sun_direction)) * pixel[3] / 255.;
    std::array<double, 3> result{};
    for (std::size_t c = 0; c < 3; ++c)
        result[c] = sky_term * sky[c] + sun_term * sun[c];
    return result;
}
namespace
{
// Cubemap row of one mesh, from the center of its bounds row.
std::uint8_t mesh_cubemap(const bsp::Container &image, std::size_t mesh)
{
    const auto &bounds = image.lumps[0x51].bytes;
    const float center[3]{f(bounds, mesh * 32), f(bounds, mesh * 32 + 4), f(bounds, mesh * 32 + 8)};
    return bsp::mesh_cubemap_row(image, center);
}
void assign_mesh_cubemaps(bsp::Container &image)
{
    auto &meshes = image.lumps[0x50].bytes;
    for (std::size_t mesh = 0; mesh < meshes.size() / 28; ++mesh)
        meshes[mesh * 28 + 11] = mesh_cubemap(image, mesh);
}
// The geometry receipt of a baked image: the one of the image the bake was given, marked as baked, with what the
// bake said. A new bake and a kept bake that is taken back (map_baked_cache.hpp) both make theirs here.
bsp::GeometryInfo baked_geometry(const bsp::GeometryInfo &geometry, const std::vector<std::string> &warnings)
{
    auto g = geometry;
    g.profile = "s3-native32-baked-direct-light-experimental";
    g.engine_ready = false;
    g.warnings.insert(g.warnings.end(), warnings.begin(), warnings.end());
    return g;
}
// validate_baked_lighting for a base that passed validate_authored_candidate already.
bool validate_bake(const bsp::Container &base, const bsp::Container &baked, const BakedLightingInfo &info,
                   std::string &error);
}
bool bake_native_lighting(const CompileResult &scene, const bsp::Container &base, const bsp::GeometryInfo &geometry,
                          bsp::Container &output, bsp::GeometryInfo &output_geometry, BakedLightingInfo &info,
                          std::string &error, BakedLightingOptions options)
{
    error.clear();
    try
    {
        std::vector<PhaseTiming> phases;
        PhaseClock clock{phases};
        std::string why;
        need(bsp::validate_authored_candidate(base, why), why);
        clock.mark("check of the map without light");
        need(scene.success && !scene.world_triangles.empty(), "Bake needs admitted compiled solid geometry");
        options.memory_budget = map_memory_budget(options.memory_budget);
        need(options.memory_budget >= map_parallel_min_memory, "Bake scratch budget must be at least 1 MiB");
        need(std::isfinite(options.luxel_size) && options.luxel_size >= 1 && options.luxel_size <= 4096 &&
                 std::isfinite(options.ambient) && options.ambient >= 0 && options.ambient <= 4,
             "Invalid bake luxel size or ambient irradiance");
        need(options.page_limit >= 2 * lightmap_format().alignment &&
                 options.page_limit <= lightmap_format().max_page_dimension &&
                 !(options.page_limit % lightmap_format().alignment),
             "Bake page limit must fit the format page size and alignment");
        need(scene.lights.size() < lightmap_format().light_handles && !scene.collision_bvh.empty(),
             "Bake lights must fit the encoded world light handle range and need a solid visibility BVH");
        // Admit chart/receipt/native32/count staging before any large reserve. The
        // fixed per-triangle allowance includes packing rectangles and vector slack;
        // atlas bytes and worker scratch are admitted separately once charts exist.
        constexpr std::size_t per_triangle =
            sizeof(WorkChart) + sizeof(BakedLightingChart) + sizeof(ChartLattice) + ChartTree::bytes_per_chart +
            3 * sizeof(std::uint32_t) + 3 * 32 + 3 * sizeof(std::size_t) + 64;
        need(scene.world_triangles.size() <= options.memory_budget / per_triangle,
             "Bake chart/native vertex staging exceeds selected scratch budget");
        for (const auto &light : scene.lights)
        {
            // Energy is linear in color and intensity, so HDR colors above 1 and any intensity
            // are baked as authored; texels above the native gain are reported as saturated.
            // The only bound is the float32 WORLD_LIGHTS rgb field.
            need(std::isfinite(light.position.x) && std::isfinite(light.position.y) &&
                     std::isfinite(light.position.z) && std::isfinite(light.intensity) && light.intensity >= 0,
                 "Invalid baked point light");
            for (float c : light.color)
                need(std::isfinite(c) && c >= 0 &&
                         double(c) * light.intensity * worldlights::color_scale(light.authored) /
                                 bsp::s3_lumps::profile().color_scale <= double((std::numeric_limits<float>::max)()),
                     "Baked light color must be finite, non-negative RGB within float32 range");
        }
        BakedLightingInfo result;
        result.original_normal_count = base.lumps[0x1e].bytes.size() / 12;
        result.solid_vertices = base.lumps[0x47].bytes.size() / 20;
        result.original_atlas_pages = base.lumps[0x53].bytes.size() / 8;
        result.original_atlas_bytes = base.lumps[0x62].bytes.size();
        // Tool-surface faces (not the unassigned placeholder) have no render mesh and no lightmap chart; they
        // still occlude light rays below. Render meshes cover the drawn triangles in this order.
        const auto order = bsp::render_triangle_order(scene);
        const auto drawn_triangles = order.size();
        need(result.solid_vertices == drawn_triangles * 3 &&
                 geometry.meshes.size() == base.lumps[0x50].bytes.size() / 28,
             "Bake scene/geometry does not match canonical vertex/mesh counts");
        std::vector<WorkChart> charts;
        charts.reserve(scene.world_triangles.size());
        std::vector<Page> pages;
        std::size_t solid_meshes = 0, triangle_cursor = 0, atlas_bytes = 0;
        std::size_t degenerate_charts = 0, grown_pages = 0, fallback_tangents = 0;
        // Largest 4-aligned page edge the format profile admits (u16 width/height headers).
        const int format_page = int(lightmap_format().max_page_dimension & ~(lightmap_format().alignment - 1));
        auto any_perpendicular = [](Vec3 n) {
            return normalized(cross(std::abs(n.z) < .9 ? Vec3{0, 0, 1} : Vec3{1, 0, 0}, n));
        };
        std::vector<ApexLightingPatch::ChartRect> rectangles; // one per chart
        rectangles.reserve(drawn_triangles);
        struct MeshCharts
        {
            std::size_t first, count, page;
        };
        std::vector<MeshCharts> mesh_charts;
        std::map<std::uint16_t, std::vector<std::size_t>> material_meshes;
        for (std::size_t mesh = 0; mesh < geometry.meshes.size(); ++mesh)
        {
            auto mp = mesh * 28;
            if ((d(base.lumps[0x50].bytes, mp + 24) & 0x600u) != 0x400u)
                break;
            ++solid_meshes;
            auto count = w(base.lumps[0x50].bytes, mp + 4);
            need(count && count <= order.size() - triangle_cursor, "Bake solid triangle span mismatch");
            mesh_charts.push_back({triangle_cursor, count, 0});
            const auto material =
                w(base.lumps[0x52].bytes, std::size_t(w(base.lumps[0x50].bytes, mp + 22)) * 12);
            material_meshes[material].push_back(mesh);
            triangle_cursor += count;
        }
        // Every mesh knows the place of its charts now, so the meshes make their charts side by side. The chart tree
        // and the order of the lattices below are built on all workers the bake may use as well: the scratch budget is
        // the bake's own, so the 64 MiB of the default options do not bound the workers of a larger machine.
        ParallelOptions preparing;
        preparing.workers = options.workers;
        preparing.memory_budget_bytes = std::min(options.memory_budget, map_parallel_max_memory);
        charts.resize(triangle_cursor);
        std::atomic_size_t without_area{};
        map_parallel_for(solid_meshes, preparing, [&](std::size_t mesh) {
            const auto first = mesh_charts[mesh].first, count = mesh_charts[mesh].count;
            const auto material =
                w(base.lumps[0x52].bytes, std::size_t(w(base.lumps[0x50].bytes, mesh * 28 + 22)) * 12);
            std::size_t degenerate = 0;
            for (std::size_t j = 0; j < count; ++j)
            {
                const auto &triangle = scene.world_triangles[order[first + j]];
                need(triangle.material == material, "Bake mesh material differs from its scene triangles");
                WorkChart chart;
                chart.public_chart.triangle = order[first + j];
                chart.public_chart.mesh = mesh;
                for (std::size_t k = 0; k < 3; ++k)
                    chart.p[k] = triangle.vertices[k].position;
                auto ab = chart.p[1] - chart.p[0], ac = chart.p[2] - chart.p[0];
                chart.n = normalized(cross(ab, ac));
                chart.u = normalized(ab);
                chart.v = cross(chart.n, chart.u);
                const double base_length = length(ab), height = dot(ac, chart.v);
                if (!(std::isfinite(base_length) && base_length > 1e-8 && std::isfinite(height) && height > 1e-8 &&
                      std::isfinite(length(chart.n))))
                {
                    // Zero-area triangle: it covers no visible surface, so it gets a minimal
                    // chart lit at its first vertex, oriented by its authored vertex normals.
                    ++degenerate;
                    auto n = normalized(triangle.vertices[0].normal + triangle.vertices[1].normal +
                                        triangle.vertices[2].normal);
                    chart.n = std::isfinite(length(n)) && length(n) > .5 ? n : Vec3{0, 0, 1};
                    chart.u = any_perpendicular(chart.n);
                    chart.v = cross(chart.n, chart.u);
                    chart.degenerate = true;
                    chart.p[1] = chart.p[2] = chart.p[0];
                }
                else
                    for (std::size_t k = 0; k < 3; ++k)
                    {
                        chart.vertex_normal[k] = normalized(triangle.vertices[k].normal);
                        // Vertex normals are stored as float32: a smaller difference is not in the map.
                        chart.flat = chart.flat && length(chart.vertex_normal[k] - chart.n) <=
                                                       double((std::numeric_limits<float>::epsilon)());
                    }
                charts[first + j] = chart;
            }
            without_area.fetch_add(degenerate, std::memory_order_relaxed);
        });
        degenerate_charts = without_area.load();
        clock.mark("mesh charts");
        const ChartTree tree(charts, preparing);
        const auto lattices = build_lattices(charts, tree, options.luxel_size, options.cancel, preparing);
        clock.mark("chart lattices");
        auto measured = [&](WorkChart &chart) {
            const auto &lattice = lattices[chart.lattice];
            // Chart edges on a texel line stay on it: rounding below the ray contact distance is not surface.
            auto span = [&](std::size_t axis, double step, int &first) {
                double lo = chart.xy[0][axis], hi = lo;
                for (const auto &p : chart.xy)
                {
                    lo = std::min(lo, p[axis]);
                    hi = std::max(hi, p[axis]);
                }
                const double from = std::floor((lo + ray_contact_distance) / step),
                             size = std::ceil((hi - ray_contact_distance) / step) - from + 1;
                // Charts are only bounded by the format page edge; the selected page_limit is
                // the preferred page size and grows below when the mesh needs a larger page.
                // The message is put together only for a chart that fails: this runs twice per chart.
                if (!(size <= format_page - 4))
                    need(false, "Triangle chart at this luxel size exceeds the format lightmap page edge (" +
                                    std::to_string(format_page) +
                                    " texels); subdivide the face or increase luxel size");
                need(std::abs(from) <= double((std::numeric_limits<int>::max)() / 2),
                     "Surface is too large for this luxel size; increase luxel size");
                first = int(from);
                return int(std::max(2.0, size));
            };
            ApexLightingPatch::ChartRect r{};
            r.width = span(0, lattice.step_u, chart.x0);
            r.height = span(1, lattice.step_v, chart.y0);
            return r;
        };
        rectangles.resize(charts.size());
        try
        {
            map_parallel_for(solid_meshes, preparing, [&](std::size_t mesh) {
                for (std::size_t i = mesh_charts[mesh].first, end = i + mesh_charts[mesh].count; i < end; ++i)
                    rectangles[i] = measured(charts[i]);
            });
        }
        catch (...)
        {
            // Some chart does not fit. The charts are measured again in their order, so the error is the one of the
            // first chart that fails, whichever a worker came across first.
            for (auto &chart : charts)
                measured(chart);
            throw;
        }
        // Meshes of one material are packed next to each other so they share lightmap pages: the page is part of
        // the material sort, so a page per mesh would keep merge_render_batches from folding the sorts of a baked
        // map. Pages are shared across materials as well: the engine holds lightmap_format().max_pages pages in
        // fixed tables, and a page per material overruns them on any map with more materials than that.
        struct Sheet
        {
            std::vector<std::size_t> meshes;
            std::vector<ApexLightingPatch::ChartRect> rectangles;
            int width{}, height{};
        };
        std::vector<std::size_t> meshes;
        meshes.reserve(solid_meshes);
        for (const auto &[material, of_material] : material_meshes)
            meshes.insert(meshes.end(), of_material.begin(), of_material.end());
        need(result.original_atlas_pages < lightmap_format().max_pages || meshes.empty(),
             "The map's overlay lightmap pages already fill the " + std::to_string(lightmap_format().max_pages) +
                 " lightmap pages the engine holds; no page is left for baked lighting");
        const std::size_t page_budget = lightmap_format().max_pages - result.original_atlas_pages;
        // Page edge: the preferred page size, grown until page_budget pages can hold the gutter-padded chart area,
        // then doubled while the packed sheets still outnumber the budget.
        std::uint64_t chart_texels = 0;
        for (const auto &r : rectangles)
            chart_texels += std::uint64_t(r.width + 4) * std::uint64_t(r.height + 4);
        int page_edge = int(options.page_limit);
        while (page_edge < format_page && std::uint64_t(page_edge) * page_edge * page_budget < chart_texels)
            page_edge = int(std::min<std::int64_t>(format_page, std::int64_t(page_edge) * 2));
        std::vector<Sheet> sheets;
        for (;;)
        {
            sheets.clear();
            grown_pages = 0;
            for (std::size_t first = 0; first < meshes.size();)
            {
                need(!(options.cancel && options.cancel->load()), "Native lightmap bake cancelled");
                Sheet sheet;
                auto pack = [&](std::size_t n, int edge) {
                    Sheet trial;
                    trial.meshes.assign(meshes.begin() + std::ptrdiff_t(first),
                                        meshes.begin() + std::ptrdiff_t(first + n));
                    for (const auto mesh : trial.meshes)
                    {
                        const auto from = rectangles.begin() + std::ptrdiff_t(mesh_charts[mesh].first);
                        trial.rectangles.insert(trial.rectangles.end(), from,
                                                from + std::ptrdiff_t(mesh_charts[mesh].count));
                    }
                    if (!ApexLightingPatch::packCharts(trial.rectangles, edge, 2, trial.width, trial.height))
                        return false;
                    trial.width = (trial.width + 3) & ~3;
                    trial.height = (trial.height + 3) & ~3;
                    if (trial.width > edge || trial.height > edge)
                        return false;
                    sheet = std::move(trial);
                    return true;
                };
                // Double the mesh count until a page is full, then bisect to the last count that fits.
                const auto left = meshes.size() - first;
                std::size_t fits = 0, fails = left + 1;
                while (fits < left)
                {
                    const auto n = std::min(left, std::max<std::size_t>(1, fits * 2));
                    if (!pack(n, page_edge))
                    {
                        fails = n;
                        break;
                    }
                    fits = n;
                }
                while (fits && fails - fits > 1)
                {
                    const auto n = fits + (fails - fits) / 2;
                    (pack(n, page_edge) ? fits : fails) = n;
                }
                if (!fits)
                {
                    need(pack(1, format_page), "Solid mesh " + std::to_string(meshes[first]) +
                                                   " lightmap charts exceed the format lightmap page edge (" +
                                                   std::to_string(format_page) +
                                                   " texels); split the mesh or increase luxel size");
                    ++grown_pages;
                    fits = 1;
                }
                first += fits;
                sheets.push_back(std::move(sheet));
            }
            if (sheets.size() <= page_budget)
                break;
            need(page_edge < format_page,
                 "Baked lighting needs " + std::to_string(sheets.size()) + " lightmap pages at the format page edge (" +
                     std::to_string(format_page) + " texels) but the engine holds " +
                     std::to_string(lightmap_format().max_pages) + " and " +
                     std::to_string(result.original_atlas_pages) +
                     " are taken by overlays; increase luxel size or split the largest meshes");
            page_edge = int(std::min<std::int64_t>(format_page, std::int64_t(page_edge) * 2));
        }
        // Pages are numbered by first use in mesh order; validate_baked_candidate relies on it.
        std::sort(sheets.begin(), sheets.end(),
                  [](const Sheet &a, const Sheet &b) { return a.meshes.front() < b.meshes.front(); });
        for (const auto &sheet : sheets)
        {
            const int width = sheet.width, height = sheet.height;
            need(result.original_atlas_pages + pages.size() < lightmap_format().max_pages,
                 "Baked lightmap page count exceeds the format page range");
            std::size_t count_pixels = std::size_t(width) * height;
            need(!options.max_samples || count_pixels <= options.max_samples - result.samples,
                 "Bake exceeds the requested sample budget");
            result.samples += count_pixels;
            need(result.original_atlas_bytes + atlas_bytes <= lightmap_format().max_component_bytes &&
                     count_pixels * 8 <=
                         lightmap_format().max_component_bytes - result.original_atlas_bytes - atlas_bytes,
                 "Baked atlas exceeds the format bytes per component");
            atlas_bytes += count_pixels * 8;
            Page page;
            page.width = unsigned(width);
            page.height = unsigned(height);
            page.first.resize(count_pixels * 4);
            // Texels no chart covers keep the neutral {127,127,127,0}: no sky, no sun.
            page.second.assign(count_pixels * 4, 127);
            for (std::size_t at = 3; at < page.second.size(); at += 4)
                page.second[at] = 0;
            pages.push_back(std::move(page));
            auto rectangle = sheet.rectangles.begin();
            for (const auto mesh : sheet.meshes)
            {
                mesh_charts[mesh].page = pages.size() - 1;
                for (std::size_t j = 0; j < mesh_charts[mesh].count; ++j)
                {
                    auto &chart = charts[mesh_charts[mesh].first + j];
                    const auto &r = *rectangle++;
                    auto &c = chart.public_chart;
                    c.page = std::uint16_t(result.original_atlas_pages + pages.size() - 1);
                    c.x = std::uint16_t(r.x);
                    c.y = std::uint16_t(r.y);
                    c.width = std::uint16_t(r.width);
                    c.height = std::uint16_t(r.height);
                    const auto &lattice = lattices[chart.lattice];
                    for (std::size_t k = 0; k < 3; ++k)
                        c.uv[k] = {float((r.x + .5 + std::max(0.0, chart.xy[k][0] / lattice.step_u - chart.x0)) / width),
                                   float((r.y + .5 + std::max(0.0, chart.xy[k][1] / lattice.step_v - chart.y0)) /
                                         height)};
                }
            }
        }
        need(triangle_cursor == order.size() && solid_meshes == mesh_charts.size(),
             "Bake solid mesh ordering mismatch");
        const auto source_rays = visibility_sources(scene, options);
        const auto ray_sources = source_rays.size();
        need(!ray_sources || !options.max_light_tests || result.samples <= options.max_light_tests / ray_sources,
             "Bake light visibility exceeds the requested ray budget");
        std::size_t scratch =
            charts.size() * per_triangle + scene.world_triangles.size() * sizeof(RayTriangle) + atlas_bytes +
            realtime_lightmap_bytes(base.lumps[0x53].bytes).full +
            atlas_bytes / 8 * 13 / 2; // baked pages are 4-aligned: 4T + 2T + T/2
        need(scratch < options.memory_budget && options.memory_budget - scratch >= map_parallel_min_memory,
             "Bake staging exceeds selected scratch budget");
        struct Counts
        {
            std::size_t rays{}, shadowed{}, saturated{};
        };
        ParallelOptions workers;
        workers.workers = !options.workers && result.samples < 4096 ? 1 : options.workers;
        workers.cancel = options.cancel;
        workers.memory_budget_bytes = options.memory_budget - scratch;
        // Texels sampled around a chart: 2 of gutter, which the bake fills, and 1 more that decides the outer ones.
        constexpr int gutter = 2, margin = gutter + 1;
        // A texel the filter reads is under 2 steps from its chart, so no farther triangle can be nearer.
        constexpr int owner_reach = 2;
        std::size_t largest_chart = 0;
        for (const auto &chart : charts)
            largest_chart = std::max(largest_chart, std::size_t(chart.public_chart.width + 2 * margin) *
                                                        std::size_t(chart.public_chart.height + 2 * margin));
        workers.bytes_per_worker =
            std::max({map_parallel_min_memory, scene.collision_bvh.size() * sizeof(std::uint32_t),
                      largest_chart * (sizeof(std::uint32_t) + 2 * sizeof(float) + 1 + sizeof(SurfacePoint) + 8)});

        // Which triangle of the surface each texel of a chart samples: the one it lies on, else the nearest one. The
        // choice depends on the lattice point only, so charts of 1 surface agree on every texel they share.
        struct Owners
        {
            std::vector<std::uint32_t> nearby, owner, stack;
            std::vector<float> distance, own; // squared; own: to the chart's own triangle
            std::vector<double> x, across;    // of each column: its place on the lattice plane, and how far off a box
            int top{};
        };
        // Rows top to bottom - 1 of the chart, counted from its first margin row.
        auto find_owners = [&](std::size_t index, int top, int bottom, Owners &out) {
            const auto &chart = charts[index];
            const auto &c = chart.public_chart;
            const auto &lattice = lattices[chart.lattice];
            const int columns = int(c.width) + 2 * margin;
            out.top = top;
            out.owner.assign(std::size_t(columns) * (bottom - top), std::uint32_t(index));
            out.nearby.clear();
            if (chart.degenerate)
                return;
            auto box = ChartTree::Box::empty();
            for (const int x : {-margin - owner_reach, int(c.width) - 1 + margin + owner_reach})
                for (const int y : {-margin - owner_reach, int(c.height) - 1 + margin + owner_reach})
                    box.add(lattice.origin + lattice.u * ((chart.x0 + x) * lattice.step_u) +
                            lattice.v * ((chart.y0 + y) * lattice.step_v));
            box.grow(2 * bake_surface_offset);
            tree.query(box, out.stack, [&](std::uint32_t i) {
                if (charts[i].lattice == chart.lattice)
                    out.nearby.push_back(i);
            });
            std::sort(out.nearby.begin(), out.nearby.end());
            if (out.nearby.size() < 2)
                return;
            out.distance.assign(out.owner.size(), std::numeric_limits<float>::infinity());
            std::array<double, 3> weights;
            // The owner is the triangle with the smallest distance, the first of them in `nearby` when several share
            // it. A triangle that is farther than any other one is therefore never the owner, and no point of a
            // triangle is nearer than its bounding box: where that box is already farther than the chart's own
            // triangle or the best one so far, the triangle is skipped without measuring it. The owners stay the same.
            out.own.assign(out.owner.size(), std::numeric_limits<float>::infinity());
            out.x.resize(columns);
            out.across.resize(columns);
            double farthest = 0; // of the columns from the lattice's origin
            for (int x = 0; x < columns; ++x)
            {
                out.x[x] = (chart.x0 - margin + x) * lattice.step_u;
                farthest = std::max(farthest, std::abs(out.x[x]));
            }
            if (std::binary_search(out.nearby.begin(), out.nearby.end(), std::uint32_t(index)))
                for (int y = top; y < bottom; ++y)
                {
                    const double place = (chart.y0 - margin + y) * lattice.step_v;
                    const TriangleRow row(chart.xy, place);
                    auto *own = out.own.data() + std::size_t(y - top) * columns;
                    int x = 0;
                    for (; x + 4 <= columns; x += 4)
                        _mm_storeu_ps(own + x, row.distances(out.x.data() + x));
                    for (; x < columns; ++x)
                        own[x] = float(nearest_on_triangle(chart.xy, {out.x[x], place}, weights));
                }
            // rounding: far above what nearest_on_triangle rounds a point of a triangle by, far below a distance that
            // decides an owner. It holds for triangles that are not slivers; those are always measured.
            constexpr double rounding = plane_rounding;
            for (const auto i : out.nearby)
            {
                const auto &near = charts[i];
                int first[2]{0, top}, last[2]{columns - 1, bottom - 1};
                const PlaneBox around(near.xy);
                const auto &low = around.lo, &high = around.hi;
                for (std::size_t axis = 0; axis < 2; ++axis)
                {
                    const double step = axis ? lattice.step_v : lattice.step_u;
                    const int zero = (axis ? chart.y0 : chart.x0) - margin;
                    const double lo = low[axis], hi = high[axis];
                    if (i != index)
                    {
                        first[axis] =
                            int(std::max(double(first[axis]), std::floor(lo / step) - owner_reach - zero));
                        last[axis] =
                            int(std::min(double(last[axis]), std::ceil(hi / step) + owner_reach - zero));
                    }
                }
                const double coordinates = std::max(std::max(std::abs(low[0]), std::abs(high[0])),
                                                    std::max(std::abs(low[1]), std::abs(high[1])));
                const bool boxed = i != index && around.solid;
                const auto take = [&](std::size_t at, float distance) {
                    if (distance < out.distance[at])
                    {
                        out.distance[at] = distance;
                        out.owner[at] = i;
                    }
                };
                // How far each column is off the box, less what any row of these can add to the rounding.
                const double lowest = std::max(std::abs((chart.y0 - margin + first[1]) * lattice.step_v),
                                               std::abs((chart.y0 - margin + last[1]) * lattice.step_v));
                if (boxed)
                    for (int x = first[0]; x <= last[0]; ++x)
                    {
                        const double slack = rounding * (1 + coordinates + std::abs(out.x[x]) + lowest),
                                     off = most(0., low[0] - out.x[x] - slack, out.x[x] - high[0] - slack);
                        out.across[x] = off * off;
                    }
                for (int y = first[1]; y <= last[1]; ++y)
                {
                    const auto from = std::size_t(y - top) * columns;
                    if (i == index)
                    {
                        for (int x = first[0]; x <= last[0]; ++x)
                            take(from + x, out.own[from + x]);
                        continue;
                    }
                    const double place = (chart.y0 - margin + y) * lattice.step_v,
                                 slack = rounding * (1 + coordinates + farthest + std::abs(place)),
                                 off = most(0., low[1] - place - slack, place - high[1] - slack), down = off * off;
                    const TriangleRow row(near.xy, place);
                    const auto below = _mm_set1_pd(down);
                    int x = first[0];
                    for (; x + 3 <= last[0]; x += 4)
                    {
                        const auto known = _mm_loadu_ps(out.distance.data() + from + x);
                        if (boxed)
                        {
                            const auto off_box = _mm_movelh_ps(
                                _mm_cvtpd_ps(_mm_add_pd(_mm_loadu_pd(out.across.data() + x), below)),
                                _mm_cvtpd_ps(_mm_add_pd(_mm_loadu_pd(out.across.data() + x + 2), below)));
                            if (_mm_movemask_ps(_mm_cmpgt_ps(
                                    off_box, _mm_min_ps(known, _mm_loadu_ps(out.own.data() + from + x)))) == 15)
                                continue;
                        }
                        alignas(16) float distance[4];
                        const auto measured_here = row.distances(out.x.data() + x);
                        _mm_store_ps(distance, measured_here);
                        for (unsigned nearer = unsigned(_mm_movemask_ps(_mm_cmplt_ps(measured_here, known))); nearer;
                             nearer &= nearer - 1)
                        {
                            const auto k = std::countr_zero(nearer);
                            take(from + x + k, distance[k]);
                        }
                    }
                    for (; x <= last[0]; ++x)
                        if (!boxed ||
                            !(float(out.across[x] + down) > std::min(out.distance[from + x], out.own[from + x])))
                            take(from + x, float(nearest_on_triangle(near.xy, {out.x[x], place}, weights)));
                }
            }
        };
        auto owner_at = [&](const Owners &owners, const BakedLightingChart &c, int x, int y) {
            return owners.owner[std::size_t(y + margin - owners.top) * (int(c.width) + 2 * margin) + std::size_t(x + margin)];
        };
        // Texel origins in one place so GPU samples and CPU texels are the same doubles.
        auto texel_point = [&](const WorkChart &chart, std::uint32_t owner, double x, double y) {
            const auto &lattice = lattices[chart.lattice];
            return surface_point(charts[owner],
                                 {(chart.x0 + x) * lattice.step_u, (chart.y0 + y) * lattice.step_v});
        };
        // Samples by number. A sample is the point of 1 triangle that a texel takes its light at, so texels at the same
        // lattice point of the same triangle are 1 sample, in whichever chart of the surface they lie, and so are all
        // texels that fall on the same corner of a triangle. What the rays find at a sample is found once and serves
        // every texel that takes it. Each triangle has a slot per lattice point that find_owners can give it and 1
        // per corner.
        struct SampleGrid
        {
            int x0{}, y0{}, columns{}, rows{};
            std::size_t first{};
        };
        constexpr std::size_t no_slot = (std::numeric_limits<std::size_t>::max)();
        std::vector<SampleGrid> sample_grids(charts.size());
        std::size_t slots = 0;
        for (std::size_t index = 0; index < charts.size(); ++index)
        {
            const auto &chart = charts[index];
            const auto &c = chart.public_chart;
            const auto &lattice = lattices[chart.lattice];
            auto &grid = sample_grids[index];
            if (!chart.degenerate)
                for (std::size_t axis = 0; axis < 2; ++axis)
                {
                    const double step = axis ? lattice.step_v : lattice.step_u;
                    const int zero = axis ? chart.y0 : chart.x0, size = axis ? int(c.height) : int(c.width);
                    const auto [lo, hi] = std::minmax({chart.xy[0][axis], chart.xy[1][axis], chart.xy[2][axis]});
                    // Its own texels with their gutter, and the texels of the charts around it that it owns.
                    const double from = std::min(double(zero - gutter), std::floor(lo / step) - owner_reach),
                                 to = std::max(double(zero + size - 1 + gutter), std::ceil(hi / step) + owner_reach);
                    (axis ? grid.y0 : grid.x0) = int(from);
                    (axis ? grid.rows : grid.columns) = int(to - from) + 1;
                }
            grid.first = slots;
            slots += std::size_t(grid.columns) * std::size_t(grid.rows) + 3;
        }
        struct TexelSample
        {
            SurfacePoint point;
            std::size_t slot{};
            bool corner{};
        };
        // The same point as texel_point, with the slot of its sample: no_slot when no other texel can take it.
        auto texel_sample = [&](const WorkChart &chart, std::uint32_t owner, int x, int y) {
            const auto &lattice = lattices[chart.lattice];
            const auto &from = charts[owner];
            const auto &grid = sample_grids[owner];
            std::array<double, 3> weights{1, 0, 0};
            if (!from.degenerate)
                nearest_on_triangle(from.xy, {(chart.x0 + x) * lattice.step_u, (chart.y0 + y) * lattice.step_v},
                                    weights);
            TexelSample sample{weighted_point(from, weights), no_slot, false};
            const std::size_t lattice_slots = std::size_t(grid.columns) * std::size_t(grid.rows);
            // On a corner: its weight is 1 and the others are +0, so every such texel computes the same point.
            for (std::size_t k = 0; k < 3 && !sample.corner; ++k)
            {
                const double a = weights[(k + 1) % 3], b = weights[(k + 2) % 3];
                if (weights[k] == 1 && a == 0 && b == 0 && !std::signbit(a) && !std::signbit(b))
                {
                    sample.slot = grid.first + lattice_slots + k;
                    sample.corner = true;
                }
            }
            const int column = chart.x0 + x - grid.x0, row = chart.y0 + y - grid.y0;
            if (!sample.corner && column >= 0 && column < grid.columns && row >= 0 && row < grid.rows)
                sample.slot = grid.first + std::size_t(row) * std::size_t(grid.columns) + std::size_t(column);
            return sample;
        };
        // A job is a band of rows of 1 chart, so a chart of any size spreads over all workers and fits a GPU batch.
        // Texels depend on the lattice only, so where a chart is cut does not change them.
        struct Band
        {
            std::size_t chart{};
            int top{}, bottom{}; // rows, the gutter included
        };
        // Sized from the texels and the workers of this bake: at most 1 worker's share of 1 worker's share, so the last
        // band to run is a small part of what each worker did.
        const std::size_t threads = workers.workers ? std::min(workers.workers, map_available_cpus()) : map_available_cpus();
        std::size_t all_texels = 0;
        for (const auto &chart : charts)
            all_texels += std::size_t(chart.public_chart.width + 2 * gutter) * (chart.public_chart.height + 2 * gutter);
        const std::size_t band_texels = all_texels / (threads * threads);
        std::vector<Band> bands;
        for (std::size_t index = 0; index < charts.size(); ++index)
        {
            const auto &c = charts[index].public_chart;
            const int rows = int(c.height) + 2 * gutter,
                      step = int(std::max<std::size_t>(1, band_texels / (std::size_t(c.width) + 2 * gutter)));
            for (int top = 0; top < rows; top += step)
                bands.push_back({index, top, std::min(rows, top + step)});
        }
        // A GPU job traces each sample of its band once. Within a band only corners are taken by more than 1 texel, as
        // a lattice point is 1 texel of a chart: the texels of a band are numbered row by row, and a texel on a corner
        // that an earlier texel is on shares that one's sample.
        struct BandRays
        {
            std::unordered_map<std::size_t, std::uint32_t> corners;     // slot, place of its sample in the job
            std::vector<std::pair<std::size_t, std::uint32_t>> repeats; // texel, place of its sample; by texel
        };
        // Calls first(texel, sample, owner) for every texel whose sample the job lists, in the order of the list, and
        // repeat(texel, place) for the others. owners: of rows that include the band's.
        auto list_band = [&](const Band &band, const Owners &owners, BandRays &out, auto &&first, auto &&repeat) {
            const auto &chart = charts[band.chart];
            const auto &c = chart.public_chart;
            out.corners.clear();
            std::uint32_t listed = 0;
            std::size_t texel = 0;
            for (int y = band.top - gutter; y < band.bottom - gutter; ++y)
                for (int x = -gutter; x < int(c.width) + gutter; ++x, ++texel)
                {
                    const auto owner = owner_at(owners, c, x, y);
                    const auto sample = texel_sample(chart, owner, x, y);
                    if (sample.corner)
                    {
                        const auto found = out.corners.try_emplace(sample.slot, listed);
                        if (!found.second)
                        {
                            repeat(texel, found.first->second);
                            continue;
                        }
                    }
                    first(texel, sample, owner);
                    ++listed;
                }
        };
        // A worker also holds the texels of its band that share a sample.
        std::size_t largest_band = 0;
        for (const auto &band : bands)
            largest_band = std::max(largest_band, (std::size_t(charts[band.chart].public_chart.width) + 2 * gutter) *
                                                      std::size_t(band.bottom - band.top));
        workers.bytes_per_worker +=
            largest_band * (sizeof(std::pair<std::size_t, std::uint32_t>) + sizeof(std::size_t));
        auto band_samples = [&](std::size_t job, std::vector<MapVisibilitySample> &list) {
            thread_local Owners owners;
            thread_local BandRays shared;
            const auto &band = bands[job];
            constexpr int lead = margin - gutter;
            find_owners(band.chart, band.top + lead, band.bottom + lead, owners);
            list_band(
                band, owners, shared,
                [&](std::size_t, const TexelSample &sample, std::uint32_t owner) {
                    list.push_back({sample.point.origin, sample.point.normal,
                                    std::uint32_t(charts[owner].public_chart.triangle)});
                },
                [](std::size_t, std::uint32_t) {});
        };
        // From this distance on a light gives exactly nothing: its radius when it has a range, as worldlights::falloff
        // is 0 from there on, and never when it has none.
        std::vector<double> light_reach(scene.lights.size(), std::numeric_limits<double>::infinity());
        for (std::size_t source = 0; source < scene.lights.size(); ++source)
        {
            const auto &light = scene.lights[source];
            if (light.authored.radius > 0 && point_energy(light, light.authored.radius, Vec3{0, 0, 1}) == 0)
                light_reach[source] = light.authored.radius;
        }
        // What was found at the samples that more than 1 texel can take: first the sky of each (not traced yet, being
        // traced by 1 texel, or stored), then the gathers of the bounce pass. Both are part of the scratch budget and
        // take no more of it than they leave for the workers and the GPU jobs. A bake without them traces the shared
        // samples again and gives the same texels.
        enum : std::uint8_t
        {
            sky_unknown,
            sky_claimed,
            sky_stored
        };
        const std::size_t slot_bytes = 3 * sizeof(double) + sizeof(std::atomic<std::uint8_t>),
                          grid_bytes =
                              sample_grids.size() * sizeof(SampleGrid) + light_reach.size() * sizeof(double),
                          worker_bytes = std::size_t(map_worker_hard_limit) * workers.bytes_per_worker;
        need(grid_bytes <= workers.memory_budget_bytes &&
                 workers.memory_budget_bytes - grid_bytes >= map_parallel_min_memory,
             "Bake staging exceeds selected scratch budget");
        workers.memory_budget_bytes -= grid_bytes;
        const std::size_t spare =
            workers.memory_budget_bytes > worker_bytes ? workers.memory_budget_bytes - worker_bytes : 0;
        const std::size_t shared_bytes = slots <= spare / 2 / slot_bytes ? slots * slot_bytes : 0;
        const bool sky_kept =
            shared_bytes != 0 && ray_sources > scene.lights.size() + std::size_t(scene.sun.enabled);
        std::vector<std::atomic<std::uint8_t>> sky_state(sky_kept ? slots : 0);
        auto sky_value = std::make_unique_for_overwrite<double[]>(sky_kept ? slots * 3 : 0);
        workers.memory_budget_bytes -= shared_bytes;
        struct Light
        {
            std::array<double, 3> color{};
            Vec3 sky{};
            double sun{};
        };
        auto store = [&](const BakedLightingChart &c, int column, int row, const Light &light) {
            auto &page = pages[c.page - result.original_atlas_pages];
            const auto first = encode_native_lightmap_color(light.color);
            const auto second = encode_native_lightmap_sky(light.sky, light.sun);
            const auto at =
                (std::size_t(int(c.y) - gutter + row) * page.width + std::size_t(int(c.x) - gutter + column)) * 4;
            std::copy(first.begin(), first.end(), page.first.begin() + at);
            std::copy(second.begin(), second.end(), page.second.begin() + at);
        };
        // What the fill of buried texels needs from a band.
        constexpr std::uint8_t waiting = 1, taken = 2;
        struct Baked
        {
            Counts counts;
            std::vector<std::uint8_t> buried; // empty when the band has none
            std::vector<std::pair<std::pair<int, int>, Light>> beside; // row, column
        };
        std::vector<Baked> baked(bands.size());
        const std::size_t sources = ray_sources, first_sky = scene.lights.size() + std::size_t(scene.sun.enabled);
        clock.mark("chart packing");
        const RayScene rays(scene, sources, workers);
        auto bake_band = [&](std::size_t job, const std::uint8_t *states) {
            const auto &band = bands[job];
            const auto index = band.chart;
            const auto &chart = charts[index];
            const auto &c = chart.public_chart;
            const auto &lattice = lattices[chart.lattice];
            const int left = -gutter, columns = int(c.width) + 2 * gutter, rows = int(c.height) + 2 * gutter;
            struct Scratch
            {
                Owners owners;
                NearSurfaces near;
                std::vector<std::uint8_t> buried;
                std::vector<std::size_t> between, beside_texel, inside_texel;
                BandRays shared;
                std::vector<std::size_t> lights;
                struct Point
                {
                    SurfacePoint point;
                    bool known{};
                };
                std::vector<Point> points;
            };
            thread_local Scratch scratch_space;
            auto &owners = scratch_space.owners;
            auto &near = scratch_space.near;
            auto &buried = scratch_space.buried;
            auto &shared = scratch_space.shared;
            auto &lights = scratch_space.lights;
            // The texels beside a band decide its shadow edges, and the ones beside those decide which are buried.
            const int above = std::max(0, band.top - 1), below = std::min(rows, band.bottom + 1);
            find_owners(index, above + margin - gutter - 1, below + margin - gutter + 1, owners);
            // Where the rays of a texel of the band are in the states of a GPU job, which lists a shared sample once.
            shared.repeats.clear();
            if (states)
                list_band(
                    band, owners, shared, [](std::size_t, const TexelSample &, std::uint32_t) {},
                    [&](std::size_t texel, std::uint32_t place) { shared.repeats.push_back({texel, place}); });
            auto place_of = [&](std::size_t texel) {
                const auto found =
                    std::lower_bound(shared.repeats.begin(), shared.repeats.end(), texel,
                                     [](const std::pair<std::size_t, std::uint32_t> &repeat, std::size_t before) {
                                         return repeat.first < before;
                                     });
                return found != shared.repeats.end() && found->first == texel
                           ? std::size_t(found->second)
                           : texel - std::size_t(found - shared.repeats.begin());
            };
            auto owner_of = [&](int column, int row) { return owner_at(owners, c, left + column, left + row); };
            // The point of a texel is asked for by every texel beside it: worked out once.
            auto &points = scratch_space.points;
            const int points_top = above - 1, points_wide = columns + 2;
            points.assign(std::size_t(points_wide) * (below + 1 - points_top), {});
            auto point_of = [&](int column, int row) -> const SurfacePoint & {
                auto &kept = points[std::size_t(row - points_top) * points_wide + std::size_t(column + 1)];
                if (!kept.known)
                {
                    kept.point = texel_point(chart, owner_of(column, row), left + column, left + row);
                    kept.known = true;
                }
                return kept.point;
            };
            // What lies around the samples of a run of texels is collected once. Each texel takes from it what touches
            // the box around its own sample, 1 texel to each side.
            constexpr int run_length = 16;
            int run_of = -1, run_row = -1;
            auto around = [&](Vec3 origin, ChartTree::Box &box) {
                const auto across = lattice.u * lattice.step_u, down = lattice.v * lattice.step_v;
                box.add(origin + across + down);
                box.add(origin + across - down);
                box.add(origin - across + down);
                box.add(origin - across - down);
            };
            auto surfaces_near = [&](int column, int row) {
                if (run_of == column / run_length && run_row == row)
                    return;
                run_of = column / run_length;
                run_row = row;
                auto box = ChartTree::Box::empty();
                for (int x = run_of * run_length; x < std::min(columns, (run_of + 1) * run_length); ++x)
                    around(point_of(x, row).origin, box);
                near.collect(rays, box);
                near.measure(rays, lattice);
            };
            auto on_lattice = [&](Vec3 p) {
                const auto from = minus(p, lattice.origin);
                return Vec3{dot3(from, lattice.u), dot3(from, lattice.v), dot3(from, lattice.n)};
            };
            auto &between = scratch_space.between;
            // Texels whose sample lies inside another solid or behind another surface see no light although the
            // surface beside them does. They are never visible themselves, but the filter would mix their black into
            // the texels along every contact, so they take their light from the visible texels around them instead.
            buried.assign(std::size_t(columns) * (below - above), 0);
            bool any_buried = false;
            auto band_box = ChartTree::Box::empty(); // around the samples of the band's own texels
            for (int row = above; row < below; ++row)
                for (int column = 0; column < columns; ++column)
                {
                    if (options.cancel && options.cancel->load(std::memory_order_relaxed))
                        return;
                    const auto origin = point_of(column, row).origin;
                    if (row >= band.top && row < band.bottom)
                        band_box.add(origin);
                    surfaces_near(column, row);
                    bool hidden = near.inside_solid(origin);
                    between.clear();
                    if (!hidden && !near.surfaces.empty())
                    {
                        // Only the surfaces that can lie between this sample and the ones beside it.
                        auto box = ChartTree::Box::empty(), ways = ChartTree::Box::empty();
                        around(origin, box);
                        for (int y = -1; y <= 1; ++y)
                            for (int x = -1; x <= 1; ++x)
                                ways.add(on_lattice(point_of(column + x, row + y).origin));
                        for (const auto &surface : near.surfaces)
                            if (!surface.aside(ways) && surface.box.touches(box))
                                between.push_back(surface.triangle);
                    }
                    if (!between.empty())
                        for (int y = -1; y <= 1 && !hidden; ++y)
                            for (int x = -1; x <= 1 && !hidden; ++x)
                                hidden = (x || y) &&
                                         near.behind_surface(rays, origin, point_of(column + x, row + y).origin,
                                                             charts[owner_of(column, row)].public_chart.triangle,
                                                             between);
                    buried[std::size_t(row - above) * columns + column] = hidden ? waiting : 0;
                    any_buried |= hidden;
                }
            auto is_buried = [&](int column, int row) {
                return buried[std::size_t(row - above) * columns + column] != 0;
            };
            // The lights that reach the band. A light that is farther from every texel of it than the distance it
            // gives nothing from gives none of them light, so the texels do not ask it; the others keep their order.
            // The distance is measured as aim() measures it and is never above the one of a texel in the box.
            lights.clear();
            for (std::size_t source = 0; source < scene.lights.size(); ++source)
            {
                const auto &from = source_rays[source].position;
                const Vec3 gap{most(0., band_box.lo[0] - from.x, from.x - band_box.hi[0]),
                               most(0., band_box.lo[1] - from.y, from.y - band_box.hi[1]),
                               most(0., band_box.lo[2] - from.z, from.z - band_box.hi[2])};
                if (!(length(gap) >= light_reach[source]))
                    lights.push_back(source);
            }
            // Per-band tallies stay in registers; adjacent bands run on other
            // workers, so shared counters would bounce one cache line per ray.
            Counts local;
            struct Ray
            {
                Vec3 direction;
                double distance{}, cosine{};
            };
            auto aim = [&](std::size_t source, const SurfacePoint &point) {
                Ray r;
                if (source == scene.lights.size())
                {
                    r.direction = source_rays[source].position;
                    r.distance = std::numeric_limits<double>::infinity();
                }
                else
                {
                    const auto delta = source_rays[source].position - point.origin;
                    r.distance = length(delta);
                    if (r.distance < 1e-6)
                        return r;
                    r.direction = delta * (1 / r.distance);
                }
                r.cosine = std::max(0.0, dot(point.normal, r.direction));
                return r;
            };
            const double luxel = std::max(lattice.step_u, lattice.step_v);
            // width: edge of the area the ray stands for. A lamp's rays come together in it, the sun's stay parallel.
            auto light_at = [&](const Ray &r, const std::uint8_t *known, std::size_t at, std::size_t source,
                                Vec3 origin, std::size_t triangle, double width) {
                ++local.rays;
                const auto light = ray_light(rays, known, at, source, origin, r.direction, r.distance, triangle,
                                             {width, -width / r.distance});
                local.shadowed += light.share <= 0;
                return light;
            };
            // Light and sun visibility at the texel centers of the row being shaded and the rows beside it. Traced when
            // first asked for: only lights that reach a texel are asked for there.
            enum : std::uint8_t
            {
                untraced,
                away,
                shadowed,
                through, // see-through surfaces let a part in, held in center_share
                lit
            };
            const std::size_t direct = first_sky;
            std::array<std::vector<std::uint8_t>, 3> centers;
            std::array<std::vector<float>, 3> center_share; // only filled when the map has see-through surfaces
            auto clear_row = [&](int row) {
                if (!rays.masked.empty())
                    center_share[std::size_t(row) % centers.size()].resize(std::size_t(columns) * direct);
                centers[std::size_t(row) % centers.size()].assign(std::size_t(columns) * direct, untraced);
            };
            auto center_at = [&](int column, int row, std::size_t source) {
                auto &state = centers[std::size_t(row) % centers.size()][column * direct + source];
                if (state != untraced)
                    return state;
                const auto point = point_of(column, row);
                const auto r = aim(source, point);
                if (r.cosine <= 0)
                    return state = away;
                const bool own = row >= band.top && row < band.bottom;
                const std::size_t at = own ? place_of(std::size_t(row - band.top) * columns + column) : 0;
                const auto light = light_at(r, own ? states : nullptr, at * sources + source, source, point.origin,
                                            charts[owner_of(column, row)].public_chart.triangle, luxel);
                if (light.share <= 0)
                    return state = shadowed;
                if (!light.crossed)
                    return state = lit;
                center_share[std::size_t(row) % centers.size()][column * direct + source] = float(light.share);
                return state = through;
            };
            // Share of a texel's area that sees a source. A shadow edge crosses a texel whose center disagrees with a
            // neighbor's; only those are traced over their area, so an edge falls between texels as in retail
            // pages instead of following the texel grid. The full grid has 1 ray per step of the stored 8 bits;
            // its first pass takes every 4th ray of each axis and settles texels the edge does not reach. The part of
            // a texel covered by another solid is no visible surface: it counts as neither lit nor shadowed.
            // A ray through a fence is as wide as the area it stands for and has the mean of the holes in it already, so
            // only the edges of the fence are traced over their area.
            constexpr int grid = 16, coarse = 4;
            struct Part
            {
                SurfacePoint point;
                std::size_t triangle{};
                enum : std::uint8_t
                {
                    unknown,
                    open,
                    covered
                } state{};
            };
            std::array<Part, std::size_t(grid) * grid> parts;
            struct Beside
            {
                std::uint32_t chart;
                PlaneBox box;
            };
            std::vector<Beside> beside;
            // The open surfaces beside the texel, and of them the ones that a way inside `texel_box` can meet.
            auto &beside_texel = scratch_space.beside_texel;
            auto &inside_texel = scratch_space.inside_texel;
            auto texel_box = ChartTree::Box::empty();
            int parts_column = -1, parts_row = -1;
            auto part_at = [&](int column, int row, int i, int j) -> const Part & {
                if (parts_column != column || parts_row != row)
                {
                    parts_column = column;
                    parts_row = row;
                    for (auto &part : parts)
                        part.state = Part::unknown;
                    surfaces_near(column, row);
                    beside_texel.clear();
                    inside_texel.clear();
                    const auto origin = point_of(column, row).origin;
                    auto box = ChartTree::Box::empty();
                    around(origin, box);
                    const auto middle = on_lattice(origin);
                    texel_box = {{middle.x - lattice.step_u, middle.y - lattice.step_v, middle.z - bake_surface_offset / 2},
                                 {middle.x + lattice.step_u, middle.y + lattice.step_v, middle.z + bake_surface_offset / 2}};
                    for (const auto &surface : near.surfaces)
                        if (surface.box.touches(box))
                        {
                            beside_texel.push_back(surface.triangle);
                            if (!surface.aside(texel_box))
                                inside_texel.push_back(surface.triangle);
                        }
                    beside.clear();
                    const double x = (chart.x0 + left + column) * lattice.step_u,
                                 y = (chart.y0 + left + row) * lattice.step_v;
                    for (const auto other : owners.nearby)
                    {
                        const PlaneBox at(charts[other].xy);
                        if (at.lo[0] <= x + lattice.step_u && at.hi[0] >= x - lattice.step_u &&
                            at.lo[1] <= y + lattice.step_v && at.hi[1] >= y - lattice.step_v)
                            beside.push_back({other, at});
                    }
                }
                auto &part = parts[std::size_t(j) * grid + i];
                if (part.state != Part::unknown)
                    return part;
                const double x = left + column + (i + .5) / grid - .5, y = left + row + (j + .5) / grid - .5;
                auto owner = owner_of(column, row);
                double best = std::numeric_limits<double>::infinity();
                std::array<double, 3> weights;
                const Point2 at{(chart.x0 + x) * lattice.step_u, (chart.y0 + y) * lattice.step_v};
                for (const auto &[other, box] : beside)
                {
                    if (best == 0)
                        break; // nothing is nearer
                    const double gap_x = most(0., box.lo[0] - at[0], at[0] - box.hi[0]) - plane_rounding,
                                 gap_y = most(0., box.lo[1] - at[1], at[1] - box.hi[1]) - plane_rounding;
                    if (box.solid && (gap_x > 0 || gap_y > 0) &&
                        (gap_x > 0 ? gap_x * gap_x : 0) + (gap_y > 0 ? gap_y * gap_y : 0) > best)
                        continue;
                    const double distance = nearest_on_triangle(charts[other].xy, at, weights);
                    if (distance < best)
                    {
                        best = distance;
                        owner = other;
                    }
                }
                part.point = texel_point(chart, owner, x, y);
                part.triangle = charts[owner].public_chart.triangle;
                const auto place = on_lattice(part.point.origin);
                const bool inside = place.x >= texel_box.lo[0] && place.x <= texel_box.hi[0] &&
                                    place.y >= texel_box.lo[1] && place.y <= texel_box.hi[1] &&
                                    place.z >= texel_box.lo[2] && place.z <= texel_box.hi[2];
                part.state = near.inside_solid(part.point.origin) ||
                                     near.behind_surface(rays, part.point.origin, point_of(column, row).origin,
                                                         part.triangle, inside ? inside_texel : beside_texel)
                                 ? Part::covered
                                 : Part::open;
                return part;
            };
            auto visibility = [&](int column, int row, std::size_t source) {
                const auto center = center_at(column, row, source);
                if (center == away)
                    return 0.;
                const auto whole = [&] {
                    return center == lit       ? 1.
                           : center == through ? double(center_share[std::size_t(row) % centers.size()]
                                                                    [column * direct + source])
                                               : 0.;
                };
                bool edge = false;
                for (int y = std::max(0, row - 1); y <= std::min(rows - 1, row + 1) && !edge; ++y)
                    for (int x = std::max(0, column - 1); x <= std::min(columns - 1, column + 1) && !edge; ++x)
                    {
                        if (is_buried(x, y))
                            continue;
                        const auto other = center_at(x, y, source);
                        edge = other != away && other != center;
                    }
                if (!edge)
                    return whole();
                double seen = 0;
                std::size_t traced = 0, dark = 0, open = 0;
                for (const int step : {coarse, 1})
                {
                    seen = 0;
                    traced = dark = open = 0;
                    for (int j = step / 2; j < grid; j += step)
                        for (int i = step / 2; i < grid; i += step)
                        {
                            const auto &part = part_at(column, row, i, j);
                            if (part.state == Part::covered)
                                continue;
                            const auto r = aim(source, part.point);
                            ++traced;
                            const auto light = r.cosine > 0 ? light_at(r, nullptr, 0, source, part.point.origin,
                                                                       part.triangle, luxel * step / grid)
                                                            : RayLight{0, false};
                            seen += light.share;
                            dark += light.share <= 0;
                            open += light.share > 0 && !light.crossed;
                        }
                    if (traced && (dark == traced || open == traced || (!dark && !open)))
                        break;
                }
                if (!traced)
                    return whole();
                return seen / double(traced);
            };
            auto &out = baked[job];
            auto beside_buried = [&](int column, int row) {
                for (int y = std::max(0, row - 1); y <= std::min(rows - 1, row + 1); ++y)
                    for (int x = std::max(0, column - 1); x <= std::min(columns - 1, column + 1); ++x)
                        if (is_buried(x, y))
                            return true;
                return false;
            };
            for (int row = above; row <= band.top; ++row)
                clear_row(row);
            for (int row = band.top; row < band.bottom; ++row)
            {
                if (row + 1 < rows)
                    clear_row(row + 1);
                for (int column = 0; column < columns; ++column)
                {
                    if (options.cancel && options.cancel->load(std::memory_order_relaxed))
                        return;
                    if (is_buried(column, row))
                    {
                        // Stays unlit when no visible texel is near.
                        store(c, column, row, {{options.ambient, options.ambient, options.ambient}, {}, 0});
                        continue;
                    }
                    const std::size_t ray = place_of(std::size_t(row - band.top) * columns + column) * sources;
                    const auto sample = texel_sample(chart, owner_of(column, row), left + column, left + row);
                    const auto &point = sample.point;
                    const auto triangle = charts[owner_of(column, row)].public_chart.triangle;
                    std::array<double, 3> color{options.ambient, options.ambient, options.ambient};
                    for (const std::size_t source : lights)
                    {
                        // Rays only for a light that gives this texel any: past its range, outside its cone or
                        // behind the surface the product is 0 whatever they hit.
                        const auto &light = scene.lights[source];
                        const auto r = aim(source, point);
                        if (r.cosine <= 0)
                            continue;
                        const double unshadowed = point_energy(light, r.distance, r.direction) * r.cosine;
                        if (unshadowed <= 0)
                            continue;
                        const double share = visibility(column, row, source);
                        if (share <= 0)
                            continue;
                        const double energy = unshadowed * share;
                        for (std::size_t channel = 0; channel < 3; ++channel)
                            color[channel] += energy * light.color[channel];
                    }
                    // The engine adds the sun and sky itself, with its cascade shadows and speculars, scaled by
                    // the second plane. A sun baked into the first plane would lose both and a zero visibility
                    // turns the realtime sun off.
                    const double sun = scene.sun.enabled ? visibility(column, row, scene.lights.size()) : 0;
                    if (*std::max_element(color.begin(), color.end()) > 4)
                        ++local.saturated;
                    // The sky of a sample that other texels take as well is traced by the first texel that comes to
                    // it and read by the ones after. A texel that comes while it is being traced traces it too; only
                    // the first one tallies the rays, so the tallies do not depend on which worker came first.
                    const bool kept = sample.slot != no_slot && !sky_state.empty();
                    bool claimed = false, stored = false;
                    if (kept)
                    {
                        auto &state = sky_state[sample.slot];
                        std::uint8_t seen = state.load(std::memory_order_acquire);
                        claimed = seen == sky_unknown &&
                                  state.compare_exchange_strong(seen, sky_claimed, std::memory_order_acq_rel);
                        stored = seen == sky_stored;
                    }
                    const bool tallied = claimed || !kept;
                    const LightRayWidth sky_width{options.luxel_size, sky_spread(sources - first_sky)};
                    auto sky_share = [&](std::size_t k) {
                        const auto direction = source_rays[k].position;
                        if (dot(point.normal, direction) <= 0)
                            return 0.;
                        local.rays += tallied;
                        const double share = ray_light(rays, states, ray + k, k, point.origin, direction,
                                                       std::numeric_limits<double>::infinity(), triangle, sky_width)
                                                 .share;
                        local.shadowed += tallied && share <= 0;
                        return share;
                    };
                    Vec3 sky;
                    if (stored)
                        sky = {sky_value[3 * sample.slot], sky_value[3 * sample.slot + 1],
                               sky_value[3 * sample.slot + 2]};
                    else
                    {
                        sky = sky_vector(source_rays, first_sky, sky_share);
                        if (claimed)
                        {
                            sky_value[3 * sample.slot] = sky.x;
                            sky_value[3 * sample.slot + 1] = sky.y;
                            sky_value[3 * sample.slot + 2] = sky.z;
                            sky_state[sample.slot].store(sky_stored, std::memory_order_release);
                        }
                    }
                    const Light light{color, sky, sun};
                    store(c, column, row, light);
                    if (any_buried && beside_buried(column, row))
                        out.beside.push_back({{row, column}, light});
                }
            }
            const auto own = buried.begin() + std::ptrdiff_t(band.top - above) * columns,
                       own_end = own + std::ptrdiff_t(band.bottom - band.top) * columns;
            if (std::find(own, own_end, waiting) != own_end)
                out.buried.assign(own, own_end);
            out.counts = local;
        };
        clock.mark("ray scene");
        result.parallel = run_visibility_jobs(rays, source_rays, bands.size(), workers, band_samples, bake_band);
        need(!result.parallel.cancelled && !(options.cancel && options.cancel->load()),
             "Native lightmap bake cancelled");
        // The sky of the shared samples is done with: its bytes serve the gathers that texels share below.
        std::vector<std::atomic<std::uint8_t>>().swap(sky_state);
        sky_value.reset();
        clock.mark("direct light");
        ParallelOptions gathering = workers;
        gathering.bytes_per_worker = map_parallel_min_memory;
        const auto step = [&](std::size_t jobs, const std::function<void(std::size_t)> &job) {
            const auto stats = map_parallel_for(jobs, gathering, job);
            need(!stats.cancelled && !(options.cancel && options.cancel->load()), "Native lightmap bake cancelled");
            result.parallel.milliseconds += stats.milliseconds;
        };
        const auto pixel_at = [&](const Bytes &plane, const BakedLightingChart &c, int column, int row) {
            const auto &page = pages[c.page - result.original_atlas_pages];
            std::array<std::uint8_t, 4> pixel;
            std::copy_n(plane.begin() + std::ptrdiff_t((std::size_t(int(c.y) - gutter + row) * page.width +
                                                        std::size_t(int(c.x) - gutter + column)) *
                                                       4),
                        4, pixel.begin());
            return pixel;
        };
        std::vector<std::size_t> first_band(charts.size() + 1, bands.size());
        for (std::size_t k = bands.size(); k-- > 0;)
            first_band[bands[k].chart] = k;
        // Luxels per axis of a piece of surface that sends its light on as 1, and between the points light is gathered
        // at. Bounced light has no edges of its own, and where a surface is near the texels gather it themselves.
        constexpr int spacing = 4;
        // The GPU traces the closest-hit rays of the surface light it can prove (MapGpuSurfaceRays::Kind::rays).
        // solve() and the gathers below send their rays through surface_tracer when it is set, and the CPU traces
        // what comes back unknown. The light is the same with and without it.
        SurfaceLight::Tracer surface_tracer;
        std::shared_ptr<MapGpuSurfaceRays> surface_rays;
        bool surface_asked = false;
        std::string surface_note;        // why the GPU traces no rays (any more)
        std::atomic_bool surface_lost{}; // a trace failed
        std::size_t gathers_through = 0, gathers_alone = 0; // gathers finished with what it found, and without it
        const auto ask_surface_tracer = [&](const SurfaceLight &surface) {
            if (surface_asked)
                return;
            surface_asked = true;
            // The rows the adapter reads the rays of 1 call from take no more than an eighth of the memory budget.
            surface_tracer.rays = gathering.memory_budget_bytes / 8 / MapGpuSurfaceRays::listed_bytes();
            surface_tracer.trace = [&, light = &surface](std::span<const SurfaceLight::SurfaceRay> listed,
                                                         std::span<SurfaceLight::Met> found) {
                std::string failure;
                try
                {
                    // The first call readies the adapter, while the workers trace: a bake too small to ask for a call
                    // does not wait for it.
                    if (!surface_lost && !surface_rays)
                    {
                        MapGpuComputeOptions gpu_options;
                        gpu_options.cancel = options.cancel;
                        if (auto shape = MapGpuSurfaceScene::shared(*light, gpu_options, failure))
                            surface_rays = MapGpuSurfaceRays::create(std::move(shape), MapGpuSurfaceRays::Kind::rays,
                                                                     {}, gpu_options, failure);
                        if (!surface_rays)
                        {
                            surface_lost = true;
                            surface_note = "no GPU: " + failure;
                            return false;
                        }
                    }
                    bool answered = !surface_lost;
                    // As many rays at a time as the adapter holds.
                    for (std::size_t first = 0, count = 0; answered && first < listed.size(); first += count)
                    {
                        count = std::min(surface_rays->max_batch_samples(), listed.size() - first);
                        answered = surface_rays->closest(listed.subspan(first, count), found.subspan(first, count),
                                                         failure, gathering);
                    }
                    if (answered)
                        return true;
                }
                catch (const std::exception &e)
                {
                    failure = e.what();
                }
                if (!surface_lost.exchange(true))
                    surface_note = "GPU dropped: " + failure;
                return false;
            };
        };
        // After a failed trace the tracer is not asked again.
        const auto drop_lost_tracer = [&] {
            if (surface_lost)
                surface_tracer = {};
        };
        // Direct light of every piece of surface, from the finished texels, and what it does to the rest of the map.
        const auto solve_surface_light = [&](SurfaceLight &surface) {
            std::vector<SurfaceLight::Grid> grids(scene.world_triangles.size());
            std::size_t cell_count = 0;
            for (const auto &chart : charts)
            {
                const auto &c = chart.public_chart;
                if (chart.degenerate)
                    continue;
                const auto &lattice = lattices[chart.lattice];
                auto &grid = grids[c.triangle];
                const double u = 1 / (lattice.step_u * spacing), v = 1 / (lattice.step_v * spacing);
                grid.u = lattice.u * u;
                grid.v = lattice.v * v;
                grid.u0 = (.5 - chart.x0) / spacing - dot(lattice.origin, lattice.u) * u;
                grid.v0 = (.5 - chart.y0) / spacing - dot(lattice.origin, lattice.v) * v;
                grid.columns = (c.width + spacing - 1u) / spacing;
                grid.rows = (c.height + spacing - 1u) / spacing;
                need(cell_count + std::size_t(grid.columns) * grid.rows < SurfaceLight::none,
                     "The map has more surface than the bounced light can number; increase the luxel size");
                grid.first = std::uint32_t(cell_count);
                cell_count += std::size_t(grid.columns) * grid.rows;
            }
            std::vector<SurfaceLight::Cell> cells(cell_count);
            const auto infinite = std::numeric_limits<double>::infinity();
            step(charts.size(), [&](std::size_t index) {
                const auto &chart = charts[index];
                const auto &c = chart.public_chart;
                const auto &grid = grids[c.triangle];
                if (grid.first == SurfaceLight::none)
                    return;
                const auto &lattice = lattices[chart.lattice];
                const auto &triangle = scene.world_triangles[c.triangle];
                const auto &material = scene.materials[triangle.material];
                const int columns = int(c.width) + 2 * gutter;
                auto band = first_band[index];
                const auto hidden = [&](int column, int row) {
                    while (row >= bands[band].bottom)
                        ++band;
                    while (row < bands[band].top)
                        --band;
                    const auto &buried = baked[band].buried;
                    return !buried.empty() && buried[std::size_t(row - bands[band].top) * columns + column] != 0;
                };
                for (std::uint32_t j = 0; j < grid.rows; ++j)
                    for (std::uint32_t i = 0; i < grid.columns; ++i)
                    {
                        auto &cell = cells[grid.first + std::size_t(j) * grid.columns + i];
                        std::array<double, 3> sum{};
                        double total = 0, best = infinite;
                        const int left = int(i) * spacing, top = int(j) * spacing;
                        for (int y = top; y < std::min(top + spacing, int(c.height)); ++y)
                            for (int x = left; x < std::min(left + spacing, int(c.width)); ++x)
                            {
                                if (hidden(x + gutter, y + gutter))
                                    continue;
                                const Point2 at{(chart.x0 + x) * lattice.step_u, (chart.y0 + y) * lattice.step_v};
                                std::array<double, 3> weights;
                                const double off = nearest_on_triangle(chart.xy, at, weights);
                                const auto point = surface_point(chart, at);
                                // Texels beyond the triangle show a neighbour: they count only when no other does.
                                const double weight = off > 0 ? 1e-6 : 1;
                                auto light = decode_native_lightmap_color(
                                    pixel_at(pages[c.page - result.original_atlas_pages].first, c, x + gutter, y + gutter));
                                const auto sun_seen =
                                    pixel_at(pages[c.page - result.original_atlas_pages].second, c, x + gutter,
                                             y + gutter)[3] /
                                    255.;
                                const double facing = std::max(0., dot(point.normal, scene.sun.direction));
                                double sun = scene.sun.enabled ? sun_seen * facing : 0;
                                if (sun > 0)
                                    sun *= surface.open(point.origin, scene.sun.direction, infinite, SurfaceLight::none, false,
                                                        {std::max(lattice.step_u, lattice.step_v), 0});
                                for (std::size_t k = 0; k < 3; ++k)
                                    sum[k] += weight * (std::max(0., light[k] - options.ambient) + sun * scene.sun.rgb[k]);
                                total += weight;
                                const double dx = x - left - (spacing - 1) * .5, dy = y - top - (spacing - 1) * .5,
                                             from_middle = dx * dx + dy * dy + (off > 0 ? 1e6 : 0);
                                if (from_middle < best)
                                {
                                    best = from_middle;
                                    cell.point = point.origin;
                                    cell.normal = point.normal;
                                    if (material.color)
                                    {
                                        cell.albedo = material.color->albedo;
                                        if (material.top_color && triangle.layer_blend)
                                        {
                                            double painted = 0;
                                            for (std::size_t k = 0; k < 3; ++k)
                                                painted += weights[k] * triangle.vertices[k].material_weights[1];
                                            const auto share = float(std::clamp(painted, 0., 1.));
                                            for (std::size_t k = 0; k < 3; ++k)
                                                cell.albedo[k] += (material.top_color->albedo[k] - cell.albedo[k]) * share;
                                        }
                                    }
                                }
                            }
                        if (total > 0)
                            for (std::size_t k = 0; k < 3; ++k)
                                cell.direct[k] = float(sum[k] / total);
                        else
                        {
                            const auto point = surface_point(chart, {(chart.x0 + left) * lattice.step_u,
                                                                     (chart.y0 + top) * lattice.step_v});
                            cell.point = point.origin;
                            cell.normal = point.normal;
                        }
                    }
            });
            const auto direct = [&](Vec3 point, Vec3 normal, bool two_sided) {
                SurfaceLight::Color light{};
                // Both faces of a leaf send light on; each gets half of what the 2 receive.
                const auto shine = [&](std::size_t source, Vec3 way, double distance, double energy, const auto &color) {
                    double facing = dot(normal, way);
                    auto from = point;
                    if (two_sided)
                    {
                        if (facing < 0)
                            from = from - normal * (2 * bake_surface_offset);
                        facing = std::abs(facing) * .5;
                    }
                    if (facing <= 0 || energy <= 0)
                        return;
                    const LightRayWidth width{options.luxel_size, -options.luxel_size / distance};
                    energy *= ray_light(rays, nullptr, source, source, from, way, distance,
                                        scene.world_triangles.size(), width)
                                  .share;
                    if (energy <= 0)
                        return;
                    if (source == scene.lights.size())
                        energy *= surface.open(from, way, distance, SurfaceLight::none, false, width);
                    for (std::size_t k = 0; k < 3; ++k)
                        light[k] += facing * energy * double(color[k]);
                };
                for (std::size_t source = 0; source < scene.lights.size(); ++source)
                {
                    const auto delta = scene.lights[source].position - point;
                    const double distance = length(delta);
                    if (distance < 1e-6)
                        continue;
                    const auto way = delta * (1 / distance);
                    shine(source, way, distance, point_energy(scene.lights[source], distance, way),
                          scene.lights[source].color);
                }
                if (scene.sun.enabled)
                    shine(scene.lights.size(), scene.sun.direction, infinite, 1, scene.sun.rgb);
                return light;
            };
            const SurfaceLight::Color sky{scene.sun.ambient[0], scene.sun.ambient[1], scene.sun.ambient[2]};
            // Half of the smallest step the first plane stores.
            clock.mark("surface light cells");
            surface.solve(std::move(grids), std::move(cells), direct, sky, options.luxel_size, .5 * linear(1. / 255) / 64,
                          gathering, surface_tracer);
            drop_lost_tracer();
            clock.mark("light between surfaces");
            result.bounces = surface.bounces();
            result.bounce_cells = surface.cells() + surface.model_cells();
        };
        const auto add_surface_light = [&](const SurfaceLight &surface) {
            struct Gather
            {
                Vec3 at, shade;
                std::array<double, 3> light{};
                double nearness{};
                bool shows{};
            };
            std::vector<Vec3> sky_ways;
            for (std::size_t k = first_sky; k < source_rays.size(); ++k)
                sky_ways.push_back(source_rays[k].position);
            const auto shaded = [&](const SurfacePoint &point, const SurfaceLight::Gathered &found) {
                return Gather{point.origin, surface.sky_shade(point.origin, point.normal, sky_ways, SurfaceLight::none,
                                                       options.luxel_size), found.light,
                              found.nearness, !found.inside};
            };
            const auto gather_at = [&](const SurfacePoint &point) {
                return shaded(point, surface.gather(point.origin, point.normal));
            };
            // A gather is a function of its sample alone, so the texels that take 1 sample, in whichever chart, share
            // the one a texel has to make itself: the first gathers and the others read it. Two that come at once
            // both gather the same light. Past the bytes admitted for shared samples texels gather as before.
            struct SharedGathers
            {
                std::mutex mutex;
                std::unordered_map<std::size_t, Gather> found;
            };
            std::vector<SharedGathers> shared_gathers(threads);
            std::atomic_size_t gathers_held{};
            // A gather held: its entry, the links and the allocation of its node and its share of the buckets.
            constexpr std::size_t held_bytes = sizeof(std::pair<const std::size_t, Gather>) + 8 * sizeof(void *);
            const auto own_gather = [&](const TexelSample &sample) {
                if (sample.slot == no_slot)
                    return gather_at(sample.point);
                auto &shard = shared_gathers[sample.slot % shared_gathers.size()];
                {
                    std::lock_guard lock(shard.mutex);
                    if (const auto found = shard.found.find(sample.slot); found != shard.found.end())
                        return found->second;
                }
                const auto gathered = gather_at(sample.point);
                if (gathers_held.fetch_add(1) < shared_bytes / held_bytes)
                {
                    std::lock_guard lock(shard.mutex);
                    shard.found.try_emplace(sample.slot, gathered);
                }
                return gathered;
            };
            // Finely split curved surfaces and terrain take the light of their corners, which all triangles at a
            // corner share; the others take it from points of their lattice.
            std::vector<std::uint8_t> by_corner(lattices.size(), 1);
            for (const auto &chart : charts)
            {
                bool fine = !chart.flat && !chart.degenerate;
                for (std::size_t k = 0; k < 3; ++k)
                    fine = fine && length(chart.p[(k + 1) % 3] - chart.p[k]) <= spacing * options.luxel_size;
                if (!fine)
                    by_corner[chart.lattice] = 0;
            }
            struct Key
            {
                std::array<double, 6> place{}; // corner and normal, or lattice and step
                std::uint32_t chart{};
                std::uint8_t corner{};
                bool operator<(const Key &b) const
                {
                    return std::tie(place, chart, corner) < std::tie(b.place, b.chart, b.corner);
                }
            };
            const auto steps = [&](const WorkChart &chart) {
                const auto &c = chart.public_chart;
                const auto down = [](int x) { return int(std::floor(double(x) / spacing)); };
                return std::array<int, 4>{down(chart.x0 - gutter), down(chart.y0 - gutter),
                                          down(chart.x0 + int(c.width) + gutter - 1) + 1,
                                          down(chart.y0 + int(c.height) + gutter - 1) + 1};
            };
            const auto lattice_key = [](std::uint32_t lattice, int i, int j) {
                return std::array<double, 6>{double(lattice), double(i), double(j), 0, 0, 0};
            };
            std::vector<Key> corner_keys, lattice_keys;
            for (std::uint32_t index = 0; index < charts.size(); ++index)
            {
                const auto &chart = charts[index];
                if (by_corner[chart.lattice])
                {
                    for (std::uint8_t k = 0; k < 3; ++k)
                    {
                        const auto &p = chart.p[k], &n = chart.vertex_normal[k];
                        corner_keys.push_back({{p.x, p.y, p.z, n.x, n.y, n.z}, index, k});
                    }
                    continue;
                }
                const auto [i0, j0, i1, j1] = steps(chart);
                for (int j = j0; j <= j1; ++j)
                    for (int i = i0; i <= i1; ++i)
                        lattice_keys.push_back({lattice_key(chart.lattice, i, j), index, 0});
            }
            // No 2 keys are equal (a chart lists each corner and each lattice point once), so the sorted order is the
            // same one on any number of workers.
            const auto unite = [&](std::vector<Key> &keys) {
                map_parallel_sort(keys.begin(), keys.end(), gathering,
                                  [](const Key &a, const Key &b) { return a < b; });
                std::vector<std::uint32_t> place(keys.size());
                std::vector<Key> unique;
                for (std::size_t i = 0; i < keys.size(); ++i)
                {
                    if (unique.empty() || unique.back().place != keys[i].place)
                        unique.push_back(keys[i]);
                    place[i] = std::uint32_t(unique.size() - 1);
                }
                return std::pair{std::move(unique), std::move(place)};
            };
            auto [corners, corner_places] = unite(corner_keys);
            std::vector<std::array<std::uint32_t, 3>> corners_of(corner_keys.empty() ? 0 : charts.size());
            for (std::size_t i = 0; i < corner_keys.size(); ++i)
                corners_of[corner_keys[i].chart][corner_keys[i].corner] = corner_places[i];
            corner_keys = {};
            corner_places = {};
            auto points = unite(lattice_keys).first;
            lattice_keys = {};
            std::vector<Gather> at_corner(corners.size()), at_point(points.size());
            constexpr std::size_t batch = 32;
            // Things that each gather light: with a tracer their rays go through it a share at a time, and what it
            // does not take is gathered as without one (alone). point: where thing i gathers. add: takes its light.
            const auto gather_all = [&](std::size_t things, const auto &point, const auto &add) {
                const auto began = std::chrono::steady_clock::now();
                const auto traced = SurfaceLight::trace_shares(
                    things, surface_tracer, gathering,
                    [&](std::size_t i, std::span<SurfaceLight::SurfaceRay> listed) {
                        const SurfacePoint &at = point(i);
                        surface.gather_rays(at.origin, at.normal, listed);
                    },
                    [&](std::size_t i, std::span<const SurfaceLight::SurfaceRay>,
                        std::span<const SurfaceLight::Met> met) {
                        const SurfacePoint &at = point(i);
                        add(i, shaded(at, surface.gather(at.origin, at.normal, met)));
                    },
                    [&](std::size_t i) { add(i, gather_at(point(i))); });
                need(!(options.cancel && options.cancel->load()), "Native lightmap bake cancelled");
                result.parallel.milliseconds +=
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
                gathers_through += traced.through;
                gathers_alone += traced.alone;
                drop_lost_tracer();
            };
            clock.mark("gather points");
            std::vector<SurfacePoint> where(corners.size());
            step((corners.size() + batch - 1) / batch, [&](std::size_t job) {
                for (auto i = job * batch; i < std::min(corners.size(), (job + 1) * batch); ++i)
                {
                    const auto &chart = charts[corners[i].chart];
                    where[i] = surface_point(chart, chart.xy[corners[i].corner]);
                }
            });
            gather_all(
                where.size(), [&](std::size_t i) -> const SurfacePoint & { return where[i]; },
                [&](std::size_t i, const Gather &light) { at_corner[i] = light; });
            where.assign(points.size(), {});
            step((points.size() + batch - 1) / batch, [&](std::size_t job) {
                thread_local std::vector<std::uint32_t> stack;
                for (auto i = job * batch; i < std::min(points.size(), (job + 1) * batch); ++i)
                {
                    const auto &key = points[i];
                    const auto &lattice = lattices[charts[key.chart].lattice];
                    const Point2 at{key.place[1] * spacing * lattice.step_u, key.place[2] * spacing * lattice.step_v};
                    // The nearest triangle of the surface, whichever chart asked for the point.
                    std::uint32_t owner = key.chart;
                    std::array<double, 3> weights;
                    double best = charts[owner].degenerate
                                      ? std::numeric_limits<double>::infinity()
                                      : nearest_on_triangle(charts[owner].xy, at, weights);
                    if (best > 0 && std::isfinite(best))
                    {
                        auto box = ChartTree::Box::empty();
                        const auto middle = lattice.origin + lattice.u * at[0] + lattice.v * at[1];
                        const double reach = std::sqrt(best);
                        for (const double x : {-reach, reach})
                            for (const double y : {-reach, reach})
                                box.add(middle + lattice.u * x + lattice.v * y);
                        box.grow(2 * bake_surface_offset);
                        tree.query(box, stack, [&](std::uint32_t other) {
                            if (charts[other].lattice != charts[key.chart].lattice || charts[other].degenerate)
                                return;
                            const double distance = nearest_on_triangle(charts[other].xy, at, weights);
                            if (distance < best || (distance == best && other < owner))
                            {
                                best = distance;
                                owner = other;
                            }
                        });
                    }
                    where[i] = surface_point(charts[owner], at);
                }
            });
            gather_all(
                where.size(), [&](std::size_t i) -> const SurfacePoint & { return where[i]; },
                [&](std::size_t i, const Gather &light) { at_point[i] = light; });
            where = {};
            result.bounce_points = corners.size() + points.size();
            std::vector<std::size_t> own_gathers(bands.size());
            // Adds gathered light to what a texel of a band holds. beside: the texel's place in the band's list of
            // texels as they were before rounding, when it is in it. True when the sum no longer fits the page.
            const auto add_light = [&](Baked &out, const BakedLightingChart &c, int column, int row,
                                       const Gather &light, auto beside) {
                const auto &page = pages[c.page - result.original_atlas_pages];
                const auto second = pixel_at(page.second, c, column, row);
                Light sum{decode_native_lightmap_color(pixel_at(page.first, c, column, row)),
                          {second[0] / 127. - 1, second[1] / 127. - 1, second[2] / 127. - 1},
                          second[3] / 255.};
                const bool listed = beside != out.beside.end() && beside->first == std::pair{row, column};
                if (listed)
                    sum = beside->second; // the same light before it was rounded
                const bool clipped = *std::max_element(sum.color.begin(), sum.color.end()) > 4;
                for (std::size_t channel = 0; channel < 3; ++channel)
                    sum.color[channel] += light.light[channel];
                // The shade is part of the sky the texel sees; rounding must not turn it around.
                const auto open = sum.sky - light.shade;
                sum.sky = dot(open, sum.sky) > 0 ? open : Vec3{};
                store(c, column, row, sum);
                if (listed)
                    beside->second = sum;
                return !clipped && *std::max_element(sum.color.begin(), sum.color.end()) > 4;
            };
            clock.mark("gathers shared by texels");
            // Texels that gather their own light wait for the tracer when there is one: all of them go through it
            // together after the bands. As many wait as a quarter of the memory budget holds; the others, and all of
            // them without a tracer, gather where they are found.
            struct Own
            {
                int row{}, column{};
                TexelSample sample;
            };
            std::vector<std::vector<Own>> waiting_texels(surface_tracer ? bands.size() : 0);
            const std::size_t most_waiting =
                gathering.memory_budget_bytes / 4 / (sizeof(Own) + sizeof(std::size_t) + sizeof(TexelSample) + sizeof(Gather));
            std::atomic_size_t asked_to_wait{};
            step(bands.size(), [&](std::size_t job) {
                thread_local Owners owners;
                const auto &band = bands[job];
                const auto &chart = charts[band.chart];
                const auto &c = chart.public_chart;
                const auto &lattice = lattices[chart.lattice];
                auto &out = baked[job];
                const int columns = int(c.width) + 2 * gutter;
                constexpr int lead = margin - gutter;
                find_owners(band.chart, band.top + lead, band.bottom + lead, owners);
                const auto [i0, j0, i1, j1] = steps(chart);
                std::vector<const Gather *> near;
                if (!by_corner[chart.lattice])
                    for (int j = j0; j <= j1; ++j)
                    {
                        // Keys of 1 lattice row lie one after another.
                        auto at = std::lower_bound(points.begin(), points.end(), lattice_key(chart.lattice, i0, j),
                                                   [](const Key &a, const auto &b) { return a.place < b; });
                        for (int i = i0; i <= i1; ++i)
                        {
                            const auto key = lattice_key(chart.lattice, i, j);
                            at = std::lower_bound(at, points.end(), key,
                                                  [](const Key &a, const auto &b) { return a.place < b; });
                            near.push_back(&at_point[std::size_t(at - points.begin())]);
                        }
                    }
                auto beside = out.beside.begin();
                for (int row = band.top; row < band.bottom; ++row)
                    for (int column = 0; column < columns; ++column)
                    {
                        if (options.cancel && options.cancel->load(std::memory_order_relaxed))
                            return;
                        if (!out.buried.empty() && out.buried[std::size_t(row - band.top) * columns + column])
                            continue;
                        while (beside != out.beside.end() && beside->first < std::pair{row, column})
                            ++beside;
                        const int x = column - gutter, y = row - gutter;
                        const auto owner = owner_at(owners, c, x, y);
                        const auto sample = texel_sample(chart, owner, x, y);
                        const auto &point = sample.point;
                        std::array<std::pair<const Gather *, double>, 4> from{};
                        std::size_t used = 0;
                        if (by_corner[chart.lattice])
                        {
                            std::array<double, 3> weights;
                            nearest_on_triangle(charts[owner].xy,
                                                {(chart.x0 + x) * lattice.step_u, (chart.y0 + y) * lattice.step_v},
                                                weights);
                            for (std::size_t k = 0; k < 3; ++k)
                                from[used++] = {&at_corner[corners_of[owner][k]], weights[k]};
                        }
                        else
                        {
                            const double fx = double(chart.x0 + x) / spacing, fy = double(chart.y0 + y) / spacing;
                            const int i = int(std::floor(fx)), j = int(std::floor(fy));
                            for (int dy = 0; dy < 2; ++dy)
                                for (int dx = 0; dx < 2; ++dx)
                                    from[used++] = {
                                        near[std::size_t(j + dy - j0) * std::size_t(i1 - i0 + 1) + std::size_t(i + dx - i0)],
                                        (dx ? fx - i : 1 - fx + i) * (dy ? fy - j : 1 - fy + j)};
                        }
                        Gather light;
                        double total = 0, error = 0, enclosed = 0;
                        for (std::size_t k = 0; k < used; ++k)
                        {
                            const auto [gathered, weight] = from[k];
                            if (weight <= 0 ||
                                (!by_corner[chart.lattice] && !surface.clear(gathered->at, point.origin)))
                                continue;
                            if (!gathered->shows)
                            {
                                enclosed += weight;
                                continue;
                            }
                            total += weight;
                            error += weight * length(gathered->at - point.origin) * gathered->nearness;
                            light.shade = light.shade + gathered->shade * weight;
                            for (std::size_t channel = 0; channel < 3; ++channel)
                                light.light[channel] += gathered->light[channel] * weight;
                        }
                        // All of them inside a solid: so is the texel, and nothing reaches it.
                        if (!total && enclosed >= .5)
                            continue;
                        // Light changes over the distance to what sends it (irradiance caching, Ward 1988). Within
                        // half of that the points around stand for the texel, nearer to a surface it gathers its own.
                        if (total >= .5 && error <= .5 * total)
                        {
                            light.shade = light.shade * (1 / total);
                            for (auto &channel : light.light)
                                channel /= total;
                        }
                        else
                        {
                            ++own_gathers[job];
                            if (!waiting_texels.empty() && asked_to_wait.fetch_add(1) < most_waiting)
                            {
                                waiting_texels[job].push_back({row, column, sample});
                                continue;
                            }
                            light = own_gather(sample);
                        }
                        out.counts.saturated += add_light(out, c, column, row, light, beside);
                    }
            });
            clock.mark("light of every texel");
            if (!waiting_texels.empty())
            {
                // Waiting texels that take 1 sample share its gather: each sample is asked for once.
                std::unordered_map<std::size_t, std::size_t> place_of;
                std::vector<TexelSample> asked;
                std::vector<std::vector<std::size_t>> asked_as(bands.size());
                for (std::size_t job = 0; job < bands.size(); ++job)
                    for (const auto &own : waiting_texels[job])
                    {
                        auto place = asked.size();
                        if (own.sample.slot != no_slot)
                            place = place_of.try_emplace(own.sample.slot, place).first->second;
                        if (place == asked.size())
                            asked.push_back(own.sample);
                        asked_as[job].push_back(place);
                    }
                std::vector<Gather> lights(asked.size());
                gather_all(
                    asked.size(), [&](std::size_t i) -> const SurfacePoint & { return asked[i].point; },
                    [&](std::size_t i, const Gather &light) { lights[i] = light; });
                step(bands.size(), [&](std::size_t job) {
                    auto &out = baked[job];
                    const auto &c = charts[bands[job].chart].public_chart;
                    auto beside = out.beside.begin(); // both lists go by row and column
                    for (std::size_t k = 0; k < waiting_texels[job].size(); ++k)
                    {
                        const auto &own = waiting_texels[job][k];
                        while (beside != out.beside.end() && beside->first < std::pair{own.row, own.column})
                            ++beside;
                        out.counts.saturated += add_light(out, c, own.column, own.row, lights[asked_as[job][k]], beside);
                    }
                });
            }
            clock.mark("gathers of single texels");
            result.bounce_texels = std::accumulate(own_gathers.begin(), own_gathers.end(), std::size_t{});
        };
        // Light from other surfaces, and the sky the placed models hide, on every texel that shows. Before the fill
        // below, so buried texels take theirs from the texels beside them too.
        {
            auto surface = scene.surface_light;
            if (!surface)
            {
                auto own = std::make_shared<SurfaceLight>(scene, gathering);
                if (own->has_color())
                {
                    ask_surface_tracer(*own);
                    solve_surface_light(*own);
                }
                surface = own;
            }
            clock.mark("surface light shape");
            result.surface_light = surface;
            if (surface->solved() || surface->has_models())
            {
                ask_surface_tracer(*surface);
                add_surface_light(*surface);
            }
            if (surface_asked)
                rsr::load_trace("bake surface light: GPU " + std::to_string(surface_rays ? surface_rays->rays() : 0) +
                                " rays, " + std::to_string(surface_rays ? surface_rays->known() : 0) + " known; " +
                                std::to_string(gathers_through) + " gathers finished with them, " +
                                std::to_string(gathers_alone) + " gathered on the CPU alone" +
                                (surface_note.empty() ? std::string() : "; " + surface_note));
            // Only the scene stays on the adapter, with the surface light, for the probes and brush models it lights.
            surface_tracer = {};
            surface_rays.reset();
        }
        std::vector<std::pair<std::size_t, std::size_t>> partly_buried; // band range of each chart to fill
        for (std::size_t first = 0, last = 0; first < bands.size(); first = last)
        {
            bool any = false;
            for (last = first; last < bands.size() && bands[last].chart == bands[first].chart; ++last)
                any |= !baked[last].buried.empty();
            if (any)
                partly_buried.push_back({first, last});
        }
        const auto fill = map_parallel_for(partly_buried.size(), workers, [&](std::size_t job) {
            const auto [first_band, last_band] = partly_buried[job];
            const auto &c = charts[bands[first_band].chart].public_chart;
            const int columns = int(c.width) + 2 * gutter, rows = int(c.height) + 2 * gutter;
            std::vector<std::uint8_t> buried(std::size_t(columns) * rows);
            // Light of the texels a buried one can take from: only those beside one are kept.
            std::map<std::pair<int, int>, Light> filled;
            for (auto k = first_band; k < last_band; ++k)
            {
                std::copy(baked[k].buried.begin(), baked[k].buried.end(),
                          buried.begin() + std::ptrdiff_t(bands[k].top) * columns);
                filled.insert(baked[k].beside.begin(), baked[k].beside.end());
            }
            // Inward from the visible texels, 1 ring of buried texels at a time; a ring reads only the one before it.
            std::vector<std::pair<int, int>> ring;
            auto next_ring = [&](const auto &from) {
                std::vector<std::pair<int, int>> out;
                for (const auto &[row, column] : from)
                    for (int y = std::max(0, row - 1); y <= std::min(rows - 1, row + 1); ++y)
                        for (int x = std::max(0, column - 1); x <= std::min(columns - 1, column + 1); ++x)
                            if (buried[std::size_t(y) * columns + x] == waiting)
                                out.push_back({y, x});
                std::sort(out.begin(), out.end());
                out.erase(std::unique(out.begin(), out.end()), out.end());
                return out;
            };
            for (const auto &entry : filled)
                ring.push_back(entry.first);
            for (ring = next_ring(ring); !ring.empty(); ring = next_ring(ring))
            {
                if (options.cancel && options.cancel->load(std::memory_order_relaxed))
                    return;
                std::vector<Light> lights;
                lights.reserve(ring.size());
                for (const auto &[row, column] : ring)
                {
                    Light sum;
                    std::size_t count = 0;
                    for (int y = row - 1; y <= row + 1; ++y)
                        for (int x = column - 1; x <= column + 1; ++x)
                            if (const auto found = filled.find({y, x}); found != filled.end())
                            {
                                for (std::size_t channel = 0; channel < 3; ++channel)
                                    sum.color[channel] += found->second.color[channel];
                                sum.sky = sum.sky + found->second.sky;
                                sum.sun += found->second.sun;
                                ++count;
                            }
                    const double share = 1 / double(count);
                    for (auto &channel : sum.color)
                        channel *= share;
                    sum.sky = sum.sky * share;
                    sum.sun *= share;
                    lights.push_back(sum);
                }
                filled.clear();
                for (std::size_t i = 0; i < ring.size(); ++i)
                {
                    store(c, ring[i].second, ring[i].first, lights[i]);
                    buried[std::size_t(ring[i].first) * columns + ring[i].second] = taken;
                    filled.emplace(ring[i], lights[i]);
                }
            }
        });
        clock.mark("fill of buried texels");
        result.parallel.milliseconds += fill.milliseconds;
        need(!fill.cancelled && !(options.cancel && options.cancel->load()), "Native lightmap bake cancelled");
        for (const auto &band : baked)
        {
            const auto &c = band.counts;
            result.shadow_rays += c.rays;
            result.shadowed_rays += c.shadowed;
            result.saturated_texels += c.saturated;
        }
        bsp::Container next = base;
        Bytes solids;
        solids.reserve(result.solid_vertices * 32 + next.lumps[0x49].bytes.size());
        next.lumps[0x1e].bytes.reserve(next.lumps[0x1e].bytes.size() + result.solid_vertices * 12);
        result.charts.reserve(charts.size());
        for (std::size_t index = 0; index < charts.size(); ++index)
        {
            const auto &chart = charts[index];
            const auto &c = chart.public_chart;
            std::array<WaterVertex32, 3> records;
            const auto &triangle = scene.world_triangles[c.triangle];
            auto e1 = triangle.vertices[1].position - triangle.vertices[0].position,
                 e2 = triangle.vertices[2].position - triangle.vertices[0].position;
            double du1 = triangle.vertices[1].uv[0] - triangle.vertices[0].uv[0],
                   dv1 = triangle.vertices[1].uv[1] - triangle.vertices[0].uv[1],
                   du2 = triangle.vertices[2].uv[0] - triangle.vertices[0].uv[0],
                   dv2 = triangle.vertices[2].uv[1] - triangle.vertices[0].uv[1], det = du1 * dv2 - du2 * dv1;
            // Collapsed material UVs (or a zero-area face) define no texture direction; the
            // tangent then follows the face's own chart axis, as tangent generators do.
            const bool uv_basis = std::abs(det) > 1e-12 && std::isfinite(det);
            auto rawt = uv_basis ? (e1 * dv2 - e2 * dv1) * (1 / det) : chart.u;
            const auto rawb = uv_basis ? (e2 * du1 - e1 * du2) * (1 / det) : chart.v;
            // Counted only for a vertex that takes its tangent from the UVs: a carried tangent needs none.
            bool fell_back = false;
            for (std::size_t j = 0; j < 3; ++j)
            {
                // Charts and lump 0x47 rows both follow render_triangle_order; c.triangle is the scene index.
                const auto old = (index * 3 + j) * 20;
                need(point(base.lumps[3].bytes, std::size_t(d(base.lumps[0x47].bytes, old)) * 12).x ==
                             double(float(triangle.vertices[j].position.x)) &&
                         point(base.lumps[3].bytes, std::size_t(d(base.lumps[0x47].bytes, old)) * 12).y ==
                             double(float(triangle.vertices[j].position.y)) &&
                         point(base.lumps[3].bytes, std::size_t(d(base.lumps[0x47].bytes, old)) * 12).z ==
                             double(float(triangle.vertices[j].position.z)),
                     "Bake scene position differs from admitted BSP");
                auto normal = point(base.lumps[0x1e].bytes, std::size_t(d(base.lumps[0x47].bytes, old + 4)) * 12);
                // A tangent the source vertex carries (an imported map) is kept, with its binormal sign, in place
                // of the UV direction. The UVs cannot give it back: shipped tangents are not the UV derivative.
                const auto carried = carried_tangent(triangle.vertices[j].tangent, normal);
                auto tangent = carried ? carried->direction : normalized(rawt - normal * dot(rawt, normal));
                fell_back |= !carried && !uv_basis;
                if (!(length(tangent) > .99))
                {
                    // Texture direction parallel to the vertex normal: use the face axis, else
                    // any direction in the normal's plane.
                    fell_back = true;
                    tangent = normalized(chart.u - normal * dot(chart.u, normal));
                    if (!(length(tangent) > .99))
                        tangent = any_perpendicular(normal);
                }
                need(length(tangent) > .99, "Invalid baked tangent: the vertex normal is not a direction");
                auto ni = next.lumps[0x1e].bytes.size() / 12;
                point(next.lumps[0x1e].bytes, tangent);
                WaterVertex32 r;
                r.position_index = d(base.lumps[0x47].bytes, old);
                r.normal_index = d(base.lumps[0x47].bytes, old + 4);
                std::copy_n(base.lumps[0x47].bytes.begin() + old + 16, 4, r.color.begin());
                r.uv_at8 =
                    std::array<double, 2>{f(base.lumps[0x47].bytes, old + 8), f(base.lumps[0x47].bytes, old + 12)};
                r.uv_at20 = std::array<double, 2>{c.uv[j][0], c.uv[j][1]};
                const bool negative = carried ? carried->negative : dot(cross(normal, tangent), rawb) < 0;
                r.second_normal_with_sign = std::uint32_t(ni) | (negative ? 0x80000000u : 0);
                records[j] = r;
            }
            fallback_tangents += fell_back;
            Bytes encoded;
            need(encode_water_vertices32(records, next.lumps[3].bytes.size() / 12, next.lumps[0x1e].bytes.size() / 12,
                                         encoded, why),
                 why);
            solids.insert(solids.end(), encoded.begin(), encoded.end());
            result.charts.push_back(c);
        }
        solids.insert(solids.end(), next.lumps[0x49].bytes.begin(), next.lumps[0x49].bytes.end());
        next.lumps[0x49].bytes = std::move(solids);
        next.lumps[0x47].bytes.clear();
        for (std::size_t mesh = 0; mesh < geometry.meshes.size(); ++mesh)
        {
            auto mp = mesh * 28;
            auto sort = w(next.lumps[0x50].bytes, mp + 22);
            auto sp = std::size_t(sort) * 12;
            if (mesh < solid_meshes)
            {
                put(next.lumps[0x50].bytes, mp + 24, (d(next.lumps[0x50].bytes, mp + 24) & ~0x600u) | 0x100200u);
                next.lumps[0x50].bytes[mp + 10] = 2;
                put(next.lumps[0x52].bytes, sp + 2, std::uint32_t(result.original_atlas_pages + mesh_charts[mesh].page), 2);
                put(next.lumps[2].bytes, std::size_t(w(next.lumps[0x52].bytes, sp)) * 16 + 12,
                    (d(next.lumps[2].bytes, std::size_t(w(next.lumps[0x52].bytes, sp)) * 16 + 12) & ~0x600u) | 0x200u);
            }
            else
                put(next.lumps[0x52].bytes, sp + 8,
                    d(next.lumps[0x52].bytes, sp + 8) + std::uint32_t(result.solid_vertices));
        }
        {
            std::size_t added = 0;
            for (const auto &page : pages)
                added += page.first.size() * 2;
            next.lumps[0x62].bytes.reserve(next.lumps[0x62].bytes.size() + added);
            next.lumps[0x53].bytes.reserve(next.lumps[0x53].bytes.size() + pages.size() * 8);
        }
        for (const auto &page : pages)
        {
            auto &h = next.lumps[0x53].bytes;
            h.insert(h.end(), {1, 0, 0, 0, std::uint8_t(page.width), std::uint8_t(page.width >> 8),
                               std::uint8_t(page.height), std::uint8_t(page.height >> 8)});
            auto &bytes = next.lumps[0x62].bytes;
            bytes.insert(bytes.end(), page.first.begin(), page.first.end());
            bytes.insert(bytes.end(), page.second.begin(), page.second.end());
        }
        clock.mark("lightmap pages");
        emit_empty_realtime_atlas(next);
        emit_world_lighting(scene, next, options);
        assign_mesh_cubemaps(next);
        result.added_pages = std::uint16_t(pages.size());
        result.baked = true;
        result.structural_ready = true;
        result.warnings = {
            "Experimental native32 direct-light bake; engine/provider acceptance requires user-run validation",
            "Point-light intensity uses 255 as unit irradiance; no reflection-probe "
            "bake is claimed",
            "Existing water/decal overlays retain their native fullbright fallback page"};
        if (degenerate_charts)
            result.warnings.push_back(std::to_string(degenerate_charts) +
                                      " zero-area solid triangles have no lightmap area; each got a minimal chart lit "
                                      "at its first vertex.");
        if (fallback_tangents)
        {
            result.warnings.push_back(
                std::to_string(fallback_tangents) +
                " solid triangles have collapsed texture coordinates; their tangent follows the face edge, so normal "
                "maps on them may look rotated. Fix: re-apply the texture on those faces.");
            result.alerts.push_back(result.warnings.back());
        }
        if (page_edge > int(options.page_limit))
            result.warnings.push_back("Lightmap pages were packed at " + std::to_string(page_edge) +
                                      " texels instead of the preferred " + std::to_string(options.page_limit) +
                                      " so the map fits the " + std::to_string(lightmap_format().max_pages) +
                                      " lightmap pages the engine holds.");
        if (grown_pages)
            result.warnings.push_back(std::to_string(grown_pages) + " solid meshes needed a lightmap page larger than " +
                                      std::to_string(page_edge) + " texels and were baked on pages up to " +
                                      std::to_string(format_page) + " texels at the selected luxel size.");
        if (result.saturated_texels)
        {
            result.warnings.push_back(
                std::to_string(result.saturated_texels) +
                " baked texels exceeded the native four-unit gain and were clipped; reduce light intensity or use a "
                "wider verified lighting profile");
            result.alerts.push_back(result.warnings.back());
        }
        if (scene.sun.enabled)
            result.warnings.push_back(
                "Baked sun and sky visibility use the solid bake BVH; per-volume sun overrides are unresolved.");
        if (!options.cube_samples.empty())
            result.warnings.push_back(
                "Cube samples index the frames of the map's cubemaps.hdr.vtf, which must hold them in the same order.");
        if (scene.lights.empty() && !scene.sun.enabled)
        {
            result.warnings.push_back(
                "No point lights were authored; native atlas pages contain the selected ambient irradiance, the sky and the light surfaces send on");
            result.alerts.push_back(result.warnings.back());
        }
        clock.mark("world lighting");
        // The base was checked when the bake began and is the same since.
        need(validate_bake(base, next, result, why), why);
        clock.mark("check of the lit map");
        result.phases = std::move(phases);
        auto g = baked_geometry(geometry, result.warnings);
        output = std::move(next);
        output_geometry = std::move(g);
        info = std::move(result);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
namespace
{
bool validate_bake(const bsp::Container &base, const bsp::Container &baked, const BakedLightingInfo &info,
                   std::string &error)
{
    error.clear();
    try
    {
        std::string why;
        need(validate_baked_candidate(baked, why), why);
        // A world of editor-role faces only has no drawn mesh, so no chart and no page (probes are still baked).
        need(info.baked && info.structural_ready && !info.engine_ready && (info.added_pages || info.charts.empty()) &&
                 info.charts.size() * 3 == info.solid_vertices,
             "Invalid baked-lighting receipt");
        need(baked.version == base.version && baked.map_revision == base.map_revision &&
                 baked.max_lump == base.max_lump,
             "Baked container identity changed");
        for (std::size_t id = 0; id < 128; ++id)
        {
            bool changed = id == 42 || id == 0x36 || id == worldlights::tweak_lump || id == 2 || id == 0x1e || id == 0x47 || id == 0x49 || id == 0x50 ||
                           id == 0x52 || id == 0x53 || id == 0x62 || id == 0x69;
            if (!changed)
                need(same_lump(base.lumps[id], baked.lumps[id]),
                     "Bake changed an unowned geometry/collision/entity/spatial lump");
            else
                // Lump versions are unchanged; retail S3 world lights are version 0 too.
                need(baked.lumps[id].version == base.lumps[id].version &&
                         base.lumps[id].four_cc == baked.lumps[id].four_cc,
                     "Bake changed lump descriptor metadata");
        }
        need(info.original_normal_count == base.lumps[0x1e].bytes.size() / 12 &&
                 info.solid_vertices == base.lumps[0x47].bytes.size() / 20 &&
                 info.original_atlas_pages == base.lumps[0x53].bytes.size() / 8 &&
                 info.original_atlas_bytes == base.lumps[0x62].bytes.size(),
             "Bake receipt source counts differ");
        need(baked.lumps[0x47].bytes.empty() &&
                 baked.lumps[0x49].bytes.size() == info.solid_vertices * 32 + base.lumps[0x49].bytes.size() &&
                 baked.lumps[0x1e].bytes.size() == base.lumps[0x1e].bytes.size() + info.solid_vertices * 12,
             "Baked native32 vertex/tangent count mismatch");
        need(std::equal(base.lumps[0x49].bytes.begin(), base.lumps[0x49].bytes.end(),
                        baked.lumps[0x49].bytes.begin() + info.solid_vertices * 32) &&
                 std::equal(base.lumps[0x1e].bytes.begin(), base.lumps[0x1e].bytes.end(),
                            baked.lumps[0x1e].bytes.begin()),
             "Bake modified existing native32 overlay or normal records");
        need(baked.lumps[0x53].bytes.size() == base.lumps[0x53].bytes.size() + std::size_t(info.added_pages) * 8 &&
                 std::equal(base.lumps[0x53].bytes.begin(), base.lumps[0x53].bytes.end(),
                            baked.lumps[0x53].bytes.begin()) &&
                 std::equal(base.lumps[0x62].bytes.begin(), base.lumps[0x62].bytes.end(),
                            baked.lumps[0x62].bytes.begin()),
             "Bake modified original overlay atlas");
        auto expected_meshes = base.lumps[0x50].bytes, expected_sorts = base.lumps[0x52].bytes,
             expected_textures = base.lumps[2].bytes;
        // Meshes of one material share pages; the receipt's charts name the page of each mesh.
        std::vector<std::size_t> mesh_pages;
        for (const auto &chart : info.charts)
        {
            need(chart.mesh <= mesh_pages.size() && chart.page >= info.original_atlas_pages &&
                     std::size_t(chart.page) < info.original_atlas_pages + info.added_pages,
                 "Baked chart mesh or page is out of range");
            if (chart.mesh == mesh_pages.size())
                mesh_pages.push_back(chart.page);
            need(mesh_pages[chart.mesh] == chart.page, "Baked charts of one mesh are on different pages");
        }
        for (std::size_t mesh = 0; mesh < expected_meshes.size() / 28; ++mesh)
        {
            auto mp = mesh * 28, sp = std::size_t(w(expected_meshes, mp + 22)) * 12;
            bool solid = (d(expected_meshes, mp + 24) & 0x600u) == 0x400u;
            if (solid)
            {
                need(mesh < mesh_pages.size(), "Bake page/mesh ordering differs");
                put(expected_meshes, mp + 24, (d(expected_meshes, mp + 24) & ~0x600u) | 0x100200u);
                expected_meshes[mp + 10] = 2;
                put(expected_sorts, sp + 2, std::uint32_t(mesh_pages[mesh]), 2);
                put(expected_textures, std::size_t(w(expected_sorts, sp)) * 16 + 12,
                    (d(expected_textures, std::size_t(w(expected_sorts, sp)) * 16 + 12) & ~0x600u) | 0x200u);
            }
            else
                put(expected_sorts, sp + 8, d(expected_sorts, sp + 8) + std::uint32_t(info.solid_vertices));
            expected_meshes[mp + 11] = mesh_cubemap(baked, mesh);
        }
        need(expected_meshes == baked.lumps[0x50].bytes && expected_sorts == baked.lumps[0x52].bytes &&
                 expected_textures == baked.lumps[2].bytes,
             "Bake changed unexpected native mesh/material metadata");
        for (std::size_t i = 0; i < info.charts.size(); ++i)
        {
            const auto &chart = info.charts[i];
            // Charts follow the meshes, and the scene triangles inside each mesh.
            need(!i || chart.mesh > info.charts[i - 1].mesh ||
                     (chart.mesh == info.charts[i - 1].mesh && chart.triangle == info.charts[i - 1].triangle + 1),
                 "Baked chart identity/order mismatch");
            auto hp = std::size_t(chart.page) * 8;
            auto width = w(baked.lumps[0x53].bytes, hp + 4), height = w(baked.lumps[0x53].bytes, hp + 6);
            need(chart.x >= 2 && chart.y >= 2 && chart.width >= 2 && chart.height >= 2 &&
                     std::size_t(chart.x) + chart.width + 2 <= width &&
                     std::size_t(chart.y) + chart.height + 2 <= height,
                 "Baked chart/gutter outside atlas");
            for (std::size_t j = 0; j < 3; ++j)
            {
                auto p = (i * 3 + j) * 32, old = (i * 3 + j) * 20;
                const auto &vertices = baked.lumps[0x49].bytes;
                need(std::equal(base.lumps[0x47].bytes.begin() + old, base.lumps[0x47].bytes.begin() + old + 16,
                                vertices.begin() + p) &&
                         d(vertices, p + 16) == d(base.lumps[0x47].bytes, old + 16),
                     "Baked geometry/primary UV/color changed");
                for (std::size_t axis = 0; axis < 2; ++axis)
                {
                    float uv = f(vertices, p + 20 + axis * 4);
                    need(std::isfinite(uv) && uv == chart.uv[j][axis] && uv >= 0 && uv <= 1,
                         "Baked secondary UV does not match chart");
                }
                auto tangent = d(vertices, p + 28) & 0x7fffffffu;
                need(tangent == info.original_normal_count + i * 3 + j, "Baked tangent reference differs");
                auto t = point(baked.lumps[0x1e].bytes, std::size_t(tangent) * 12),
                     n = point(baked.lumps[0x1e].bytes, std::size_t(d(vertices, p + 4)) * 12);
                need(std::isfinite(length(t)) && std::abs(length(t) - 1) < 1e-4 && std::abs(dot(t, n)) < 1e-4,
                     "Baked tangent basis invalid");
            }
        }
        std::size_t offset = info.original_atlas_bytes;
        for (std::size_t page = info.original_atlas_pages; page < info.original_atlas_pages + info.added_pages; ++page)
        {
            auto count =
                std::size_t(w(baked.lumps[0x53].bytes, page * 8 + 4)) * w(baked.lumps[0x53].bytes, page * 8 + 6);
            for (std::size_t p = 0; p < count; ++p)
                need(sky_texel_valid(baked.lumps[0x62].bytes, offset + count * 4 + p * 4),
                     "Baked sky plane holds a value the engine decode does not produce");
            offset += count * 8;
        }
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
bool validate_baked_lighting(const bsp::Container &base, const bsp::Container &baked, const BakedLightingInfo &info,
                             std::string &error)
{
    try
    {
        return bsp::validate_authored_candidate(base, error) && validate_bake(base, baked, info, error);
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool validate_baked_candidate(const bsp::Container &source, std::string &error)
{
    error.clear();
    try
    {
        bsp::Container canonical;
        const bsp::Container &baked = bsp::canonical_render_tables(source, canonical);
        std::string why;
        validate_baked_atlas(baked);
        need(baked.version == 47 && baked.max_lump == 127 &&
                 baked.lumps[0x47].bytes.empty(),
             "Unsupported baked BSP profile");
        const auto &meshes = baked.lumps[0x50].bytes;
        const auto &sorts = baked.lumps[0x52].bytes;
        const auto &vertices = baked.lumps[0x49].bytes;
        const auto &normals = baked.lumps[0x1e].bytes;
        need(meshes.size() % 28 == 0 && sorts.size() % 12 == 0 && vertices.size() % 32 == 0 &&
                 normals.size() % 12 == 0,
             "Invalid baked mesh/sort/native32 strides");
        // A world of editor-role faces only has no render mesh: nothing is lit and every page is original.
        const bool any_mesh = !meshes.empty();
        const auto first_sort = any_mesh ? std::size_t(w(meshes, 22)) * 12 : 0;
        need(!any_mesh || first_sort + 12 <= sorts.size(), "Baked first sort outside table");
        const std::size_t original_pages = any_mesh ? w(sorts, first_sort + 2) : baked.lumps[0x53].bytes.size() / 8;
        std::size_t count = 0, nv = 0, added_pages = 0;
        for (; count < meshes.size() / 28 && (d(meshes, count * 28 + 24) & 0x600u) == 0x200u &&
               std::size_t(w(meshes, count * 28 + 22)) * 12 + 12 <= sorts.size() &&
               w(sorts, std::size_t(w(meshes, count * 28 + 22)) * 12 + 2) >= original_pages;
             ++count)
        {
            auto mp = count * 28, sp = std::size_t(w(meshes, mp + 22)) * 12;
            need(sp + 12 <= sorts.size(), "Baked sort reference out of bounds");
            const std::size_t page = w(sorts, sp + 2) - original_pages;
            need(page <= added_pages, "Baked lightmap pages are not numbered by first use");
            added_pages = std::max(added_pages, page + 1);
            auto triangles = w(meshes, mp + 4);
            need(triangles && w(meshes, mp + 6) == 0 && w(meshes, mp + 8) == triangles * 3 - 1 &&
                     d(sorts, sp + 8) == nv,
                 "Baked solid mesh span is not canonical");
            nv += std::size_t(triangles) * 3;
        }
        need((count || !any_mesh) && added_pages <= lightmap_format().max_pages && nv <= vertices.size() / 32 &&
                 normals.size() / 12 >= nv,
             "Baked solid prefix out of bounds");
        const auto &headers = baked.lumps[0x53].bytes;
        need(headers.size() / 8 == original_pages + added_pages, "Baked atlas page count differs from the pages in use");
        std::size_t original_bytes = 0;
        for (std::size_t page = 0; page < original_pages; ++page)
            original_bytes += std::size_t(w(headers, page * 8 + 4)) * w(headers, page * 8 + 6) * 8;
        const auto original_normals = normals.size() / 12 - nv;
        need(original_normals || !any_mesh, "Baked original normal count invalid");
        bsp::Container projection = baked;
        project_probes(projection);
        project_world_lighting(projection);
        // The projection drops baked lighting, but the S3 world companion group is validated as a whole.
        if (bsp::s3_lumps::has_records(baked))
            projection.lumps[42] = baked.lumps[42];
        auto &projected_vertices = projection.lumps[0x47].bytes;
        projected_vertices.reserve(nv * 20);
        for (std::size_t i = 0; i < nv; ++i)
        {
            auto p = i * 32;
            need(d(vertices, p + 4) < original_normals, "Baked base normal reference invalid");
            for (std::size_t axis = 0; axis < 2; ++axis)
            {
                float value = f(vertices, p + 8 + axis * 4);
                need(std::isfinite(value), "Nonfinite baked primary UV");
            }
            auto tangent = d(vertices, p + 28) & 0x7fffffffu;
            need(tangent == original_normals + i, "Baked tangent tail is not canonical");
            auto n = point(normals, std::size_t(d(vertices, p + 4)) * 12),
                 t = point(normals, std::size_t(tangent) * 12);
            need(std::isfinite(length(t)) && std::abs(length(t) - 1) < 1e-4 && std::abs(dot(n, t)) < 1e-4,
                 "Invalid baked tangent basis");
            projected_vertices.insert(projected_vertices.end(), vertices.begin() + p, vertices.begin() + p + 20);
        }
        std::size_t start = 0, offset = original_bytes;
        for (std::size_t mesh = 0; mesh < count; ++mesh)
        {
            auto mp = mesh * 28, sp = std::size_t(w(meshes, mp + 22)) * 12;
            const std::size_t page = w(sorts, sp + 2);
            auto width = w(headers, page * 8 + 4), height = w(headers, page * 8 + 6);
            auto n = std::size_t(w(meshes, mp + 4)) * 3;
            for (std::size_t j = 0; j < n; ++j)
            {
                auto p = (start + j) * 32;
                double u = f(vertices, p + 20), v = f(vertices, p + 24);
                need(std::isfinite(u) && std::isfinite(v) && u >= .5 / width && v >= .5 / height && u < 1 && v < 1,
                     "Baked secondary UV outside valid page texel centers");
            }
            start += n;
            put(projection.lumps[0x50].bytes, mp + 24, 0x400);
            projection.lumps[0x50].bytes[mp + 10] = 0;
            projection.lumps[0x50].bytes[mp + 11] = 0;
            put(projection.lumps[0x52].bytes, sp + 2, 0xffff, 2);
            put(projection.lumps[2].bytes, std::size_t(w(sorts, sp)) * 16 + 12, 0x400);
        }
        for (std::size_t page = original_pages; page < original_pages + added_pages; ++page)
        {
            const auto texels = std::size_t(w(headers, page * 8 + 4)) * w(headers, page * 8 + 6);
            for (std::size_t texel = 0; texel < texels; ++texel)
                need(sky_texel_valid(baked.lumps[0x62].bytes, offset + texels * 4 + texel * 4),
                     "Baked sky plane holds a value the engine decode does not produce");
            offset += texels * 8;
        }
        // The projection may drop the cubemap samples, so every mesh row is checked against the baked map.
        for (std::size_t mesh = 0; mesh < meshes.size() / 28; ++mesh)
            need(bsp::mesh_cubemap_valid(baked.lumps[42].bytes, meshes[mesh * 28 + 11]),
                 "Baked mesh cubemap row is outside the sample table");
        for (std::size_t mesh = count; mesh < meshes.size() / 28; ++mesh)
        {
            auto mp = mesh * 28;
            projection.lumps[0x50].bytes[mp + 11] = 0;
            need((d(meshes, mp + 24) & 0x600u) == 0x200u, "Unexpected mesh after baked solid prefix");
            auto sp = std::size_t(w(meshes, mp + 22)) * 12;
            need(sp + 12 <= sorts.size() && d(sorts, sp + 8) >= nv && w(sorts, sp + 2) < original_pages,
                 "Baked overlay native32/page base invalid");
            put(projection.lumps[0x52].bytes, sp + 8, d(sorts, sp + 8) - std::uint32_t(nv));
        }
        projection.lumps[0x49].bytes.erase(projection.lumps[0x49].bytes.begin(),
                                           projection.lumps[0x49].bytes.begin() + nv * 32);
        projection.lumps[0x1e].bytes.resize(original_normals * 12);
        projection.lumps[0x53].bytes.resize(std::size_t(original_pages) * 8);
        projection.lumps[0x62].bytes.resize(original_bytes);
        projection.lumps[0x69].bytes = empty_realtime_lightmap_companions(projection.lumps[0x53].bytes);
        need(bsp::validate_authored_candidate(projection, why), why);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
namespace
{
// Puts the kept bake of the same inputs into the image in place of a new bake: its lumps, its surface light and its
// receipt. False, with the image and the geometry as they were, when no kept bake can be used; `note` then says why,
// unless nothing was kept yet. The image passes the checks a bake makes of what it is given
// (validate_authored_candidate) and of what it leaves (validate_baked_candidate) before anything is taken.
bool take_kept_bake(const baked_cache::Ticket &ticket, const CompileResult &scene, bsp::Container &image,
                    bsp::GeometryInfo &geometry, BakedLightingInfo &info, const BakedLightingOptions &options,
                    std::string &note)
{
    try
    {
        baked_cache::Kept kept;
        auto parallel = ticket.parallel;
        if (!baked_cache::load(ticket, options, kept, parallel, note))
            return false;
        std::string why;
        if (!bsp::validate_authored_candidate(image, why))
            return false; // the bake says what is wrong with the image it is given
        auto light = scene.surface_light;
        if (!light)
        {
            // The shape is built as the bake builds it; what the solve left comes from the kept bake.
            ParallelOptions workers;
            workers.workers = options.workers;
            workers.cancel = options.cancel;
            workers.memory_budget_bytes = std::min(map_memory_budget(options.memory_budget), map_parallel_max_memory);
            workers.bytes_per_worker = map_parallel_min_memory;
            auto own = std::make_shared<SurfaceLight>(scene, workers);
            if (!own->restore(kept.surface_light))
            {
                note = "Lighting was baked again because the kept surface light does not fit the scene.";
                return false;
            }
            light = std::move(own);
        }
        // The kept lumps change places with the ones of the image, so the image is as it was if the result does not
        // pass.
        struct Exchange
        {
            bsp::Container &image;
            std::vector<std::pair<std::size_t, bsp::Lump>> &lumps;
            bool keep{};
            void turn()
            {
                for (auto &lump : lumps)
                    std::swap(image.lumps[lump.first], lump.second);
            }
            ~Exchange()
            {
                if (!keep)
                    turn();
            }
        } exchange{image, kept.lumps};
        exchange.turn();
        if (!validate_baked_candidate(image, why))
        {
            note = "Lighting was baked again because the kept bake did not pass the checks of a new bake: " + why;
            return false;
        }
        auto baked = baked_geometry(geometry, kept.warnings);
        std::string taken = "Lighting was taken from the kept bake of the same inputs.";
        // From here on nothing can fail: the image keeps the lumps and the rest of the bake follows them.
        exchange.keep = true;
        geometry = std::move(baked);
        info.parallel = parallel;
        info.samples = kept.samples;
        info.shadow_rays = kept.shadow_rays;
        info.shadowed_rays = kept.shadowed_rays;
        info.added_pages = static_cast<std::uint16_t>(kept.pages);
        info.surface_light = std::move(light);
        info.warnings = std::move(kept.warnings);
        info.alerts = std::move(kept.alerts);
        note = std::move(taken);
        return true;
    }
    catch (const std::exception &e)
    {
        note = std::string("Lighting was baked again because the kept bake could not be used: ") + e.what();
        return false;
    }
}
}
bsp::CandidateBakedLightingCallback make_candidate_baked_lighting_callback(BakedLightingOptions options)
{
    // The bakes of 1 callback keep theirs together: the brush entities are baked with the light of the world's bake.
    const auto session = options.cache.empty() ? nullptr : baked_cache::open(options.cache);
    return [options, session](const CompileResult &scene, bsp::Container &image, bsp::GeometryInfo &geometry,
                              bsp::CandidateBakedLightingOutput &output, std::string &error,
                              const std::atomic_bool *cancel) {
        auto job_options = options;
        job_options.cancel = cancel;
        bsp::Container staged;
        bsp::GeometryInfo staged_geometry;
        BakedLightingInfo info;
        // With a folder to keep bakes in, the bake of the same inputs is taken back and nothing is baked.
        baked_cache::Ticket ticket;
        std::string note;
        bool reused = false;
        if (session)
        {
            ticket = baked_cache::admit(*session, scene, image, geometry, job_options);
            if (ticket.file.empty())
                note = "Kept lighting bakes were not used: " + ticket.unusable + ".";
            else
                reused = take_kept_bake(ticket, scene, image, geometry, info, job_options, note);
        }
        if (reused)
            error.clear();
        else if (!bake_native_lighting(scene, image, geometry, staged, staged_geometry, info, error, job_options))
            return false;
        if (session && !reused && !ticket.file.empty())
        {
            std::string why;
            if (!baked_cache::store(ticket, job_options, image, staged, info, why))
                note += (note.empty() ? "" : " ") + ("The bake could not be kept for the next build: " + why + ".");
        }
        if (session)
            baked_cache::remember(*session, ticket, info.surface_light);
        bsp::CandidateBakedLightingOutput result;
        result.parallel = info.parallel;
        result.samples = info.samples;
        result.shadow_rays = info.shadow_rays;
        result.shadowed_rays = info.shadowed_rays;
        result.surface_light = info.surface_light;
        result.pages = info.added_pages;
        result.warnings = std::move(info.warnings);
        result.alerts = std::move(info.alerts);
        result.reused = reused;
        if (!note.empty())
            result.warnings.push_back(std::move(note));
        result.phases = std::move(info.phases);
        result.probe_phases = std::make_shared<std::vector<PhaseTiming>>();
        result.probe_notes = std::make_shared<std::vector<std::string>>();
        result.bake_probes = [options, session, samples = info.samples, notes = result.probe_notes,
                              timings = result.probe_phases](
                                 const CompileResult &source, const bsp::StaticPropDictionary &props,
                                 bsp::Container &target, std::size_t &count, std::string &why,
                                 const std::atomic_bool *stop) {
            try
            {
                auto settings = options;
                settings.cancel = stop;
                if (!session)
                {
                    emit_probes(source, props, target, settings, samples, count, notes.get(), timings.get());
                    return true;
                }
                // The same probes from the same inputs are taken back, as the bake itself is.
                PhaseClock clock{*timings};
                for (const auto id : probe_lumps)
                    need(target.lumps[id].bytes.empty(), "Cannot replace an existing probe binding");
                const auto ticket = baked_cache::admit_probes(*session, source, props, target, settings, samples);
                std::string changed;
                const bool kept = baked_cache::load_probes(ticket, probe_lumps, target, count, *notes, changed);
                clock.mark("kept probes");
                if (kept)
                    return true;
                std::vector<PhaseTiming> baking;
                emit_probes(source, props, target, settings, samples, count, notes.get(), &baking);
                clock.mark("baking").parts = std::move(baking);
                std::string unkept;
                if (!baked_cache::store_probes(ticket, probe_lumps, target, count, *notes, unkept) && !unkept.empty())
                    changed += (changed.empty() ? "" : " ") +
                               ("The light probes could not be kept for the next build: " + unkept + ".");
                clock.mark("keeping the probes");
                if (!changed.empty())
                    notes->push_back(std::move(changed));
                return true;
            }
            catch (const std::exception &e)
            {
                why = e.what();
                return false;
            }
        };
        if (!reused) // a kept bake is in the image already
        {
            image = std::move(staged);
            geometry = std::move(staged_geometry);
        }
        output = std::move(result);
        return true;
    };
}
}
