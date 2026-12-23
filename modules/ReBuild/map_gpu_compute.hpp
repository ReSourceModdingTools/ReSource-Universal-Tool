#pragma once
#include "formats/map_compile.hpp"
#include <string>
#include <atomic>
#include <memory>
#include <vector>

namespace rsr::map
{
struct MapGpuComputeOptions
{
    unsigned timeout_ms{};            // 0 = no wall-clock deadline (cancel and device removal end the job)
    const std::atomic_bool *cancel{}; // Must outlive this synchronous call.
};
struct MapGpuLightingSample
{
    std::array<float, 3> color{}; // sum of every visible light
    // Nearest visible light that adds light.
    std::size_t nearest_light{std::numeric_limits<std::size_t>::max()};
};
struct MapGpuLightingResult
{
    std::vector<MapGpuLightingSample> samples;
    std::string adapter_name;
    std::uint32_t vendor_id{}, device_id{};
    std::size_t triangle_count{}, light_count{}, dispatches{};
    double total_ms{};
    std::size_t completion_waits{}, max_in_flight_dispatches{};
};
// Original vendor-neutral D3D11 compute preview. Owns an independent device and
// context, never the UI context. Immutable source; output changes only on full
// success. Failure is explicit so callers can retain/use their CPU backend.
bool compute_map_preview_lighting_gpu(const CompileResult &scene, const MapGpuComputeOptions &options,
                                      MapGpuLightingResult &output, std::string &error);
// Shadow-ray visibility for bakes. The GPU traces in float with first-order error bounds against the
// CPU double test (map_baked_lighting blocked()) and only reports rays it can prove: state per
// (sample, source) is 0 not traced, 1 clear, 2 blocked, 3 uncertain. Callers decide 0/3 on the CPU,
// so baked output is identical to the CPU path.
struct MapVisibilitySample
{
    Vec3 origin, normal;   // zero normal: trace every source (no facing cull)
    std::uint32_t ignored; // receiver triangle skipped by the test; >= triangle count skips none
    // The placed model the sample belongs to, which rays to surfaces skip (SurfaceLight::none: skip none).
    std::uint32_t own{0xffffffffu};
    bool light_known{}; // the caller has the light from surfaces at this point: no ray looks for it
};
struct MapVisibilitySource
{
    Vec3 position; // point light position, or unit direction when directional
    bool directional{};
};
enum MapVisibilityState : std::uint8_t
{
    map_visibility_untraced,
    map_visibility_clear,
    map_visibility_blocked,
    map_visibility_uncertain
};
// The triangles that cast shadows (those of the collision primitives), 1 to a leaf, in the collision tree's node format.
// The collision tree itself follows the game's solids, whose leaves hold as many triangles as the game's format takes, and
// a ray would test each of them.
struct MapRayTree
{
    struct Leaf
    {
        std::size_t first_triangle{}, triangle_count{};
    };
    std::vector<CompileBvhNode> collision_bvh;
    std::vector<Leaf> collision_primitives;
    double collision_quantum{1};
};
// Leaves and their boxes do not depend on how the tree is built; only the grouping above them does, and that is chosen
// for the least expected work per ray. Of workers, the worker count alone is read: the build keeps a few kilobytes per
// worker and always runs to its end.
MapRayTree make_ray_tree(const CompileResult &scene, const ParallelOptions &workers = {});
class MapGpuVisibility
{
  public:
    // Uploads the scene and its ray tree once. Null with error when no hardware device or
    // the scene exceeds this adapter's resource limits.
    static std::unique_ptr<MapGpuVisibility> create(const CompileResult &scene, const MapRayTree &tree,
                                                    std::vector<MapVisibilitySource> sources,
                                                    const MapGpuComputeOptions &options, std::string &error);
    ~MapGpuVisibility();
    // The samples whose rays fill 1 dispatch (D3D11 thread group limit): the unit callers batch by. trace() takes
    // any number: it uploads what the adapter's resource and memory limits hold at a time and cuts the rays into as
    // many dispatches as they need.
    std::size_t max_batch_samples() const;
    std::size_t source_count() const;
    // states[i * source_count() + s]. Output changes only on success.
    // next: the samples of the trace the caller makes after this one, when it has them already. Their rays are queued
    // behind these, so the GPU works on while the caller uses these states. Any other trace may follow just the same.
    bool trace(const std::vector<MapVisibilitySample> &samples, std::vector<std::uint8_t> &states,
               std::string &error, const std::vector<MapVisibilitySample> *next = nullptr);
    // What the traces so far did. proven: rays answered clear or blocked, which the CPU does not trace again.
    struct Counters
    {
        std::size_t traces{}, dispatches{}, rays{}, proven{};
        double seconds{};
    };
    Counters counters() const;

  private:
    struct Impl;
    explicit MapGpuVisibility(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl;
};
void test_map_gpu_compute();
}
