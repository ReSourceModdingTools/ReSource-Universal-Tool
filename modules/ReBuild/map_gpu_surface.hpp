#pragma once
// The rays of SurfaceLight on the GPU (D3D11 compute): the nearest surface around a point, the side its nearest
// world surface is met from, and what placed models hold back of the sky.
// A ray is answered only when error bounds prove what SurfaceLight finds with its own arithmetic. The others come back
// unknown and SurfaceLight traces them, so results do not depend on whether, or how much, the GPU traced.
#include "modules/ReBuild/map_baked_bounce.hpp"
#include "modules/ReBuild/map_gpu_compute.hpp"
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace rsr::map
{
// The shape of 1 SurfaceLight in GPU memory: its trees, triangles and coverage. Every tracer of that shape shares it,
// in any stage, for as long as one of them holds it. It does not change when the surface light is solved.
class MapGpuSurfaceScene
{
  public:
    struct Impl;
    explicit MapGpuSurfaceScene(std::unique_ptr<Impl> state);
    ~MapGpuSurfaceScene();
    // Nothing, with the reason in error, without a capable adapter or when the shape does not fit it. options count
    // for this call only.
    static std::shared_ptr<MapGpuSurfaceScene> create(const SurfaceLight &surface, const MapGpuComputeOptions &options,
                                                      std::string &error);
    // The scene that every stage using this surface light shares: made by the first that asks, kept with the light.
    static std::shared_ptr<MapGpuSurfaceScene> shared(const SurfaceLight &surface, const MapGpuComputeOptions &options,
                                                      std::string &error);
    bool has_models() const;
    std::size_t resident_bytes() const;

  private:
    friend class MapGpuSurfaceRays;
    std::unique_ptr<Impl> impl;
};
// 1 ray whose first surface is asked for: the closest hit of SurfaceLight, as all_around(), gather() and solve() trace
// it. The rays SurfaceLight lists are traced as they are, without a copy.
using MapSurfaceRay = SurfaceLight::SurfaceRay;
// 1 kind of ray against a scene. The tracers of 1 scene share its device: calls made at the same time wait for each
// other. 1 thread at a time uses 1 tracer.
class MapGpuSurfaceRays
{
  public:
    enum class Kind
    {
        around, // SurfaceLight::all_around: what each direction of SurfaceShape::sphere meets first
        inside, // SurfaceLight::inside: the side each of those directions meets the world from
        shade,  // SurfaceLight::sky_shade without a normal: what the models hold back of each sky direction
        rays    // closest(): what rays listed 1 by 1 meet first
    };
    ~MapGpuSurfaceRays();
    // sky: the directions of Kind::shade, as sky_shade() gets them. options: what ends a trace early; its cancel flag
    // has to outlive the tracer.
    static std::unique_ptr<MapGpuSurfaceRays> create(std::shared_ptr<MapGpuSurfaceScene> scene, Kind kind,
                                                     std::span<const Vec3> sky, const MapGpuComputeOptions &options,
                                                     std::string &error);
    std::size_t max_batch_samples() const; // of Kind::rays: the rays 1 closest() takes
    std::size_t directions() const;        // rays of 1 sample; of Kind::rays 1
    std::size_t ray_bytes() const;         // of 1 ray in what trace() and closest() write
    static std::size_t listed_bytes();     // of 1 ray of closest() in the memory it is handed to the adapter through
    // Every direction from every sample; of a sample, origin and own count.
    // The directions() * ray_bytes() bytes of sample i go to out + i * stride. around: 1 SurfaceLight::Met per ray,
    // inside: 1 side_ value, shade: 1 shade_ value. On false nothing was written and error says why. No samples, or
    // no rays in closest(), is true at once.
    bool trace(std::span<const MapVisibilitySample> samples, std::uint8_t *out, std::size_t stride,
               std::string &error);
    // Kind::rays: what each ray meets first, out[i] for rays[i], unknown where the CPU has to trace. On false nothing
    // was written and error says why. workers: write the rows of the adapter and check what comes back.
    bool closest(std::span<const MapSurfaceRay> rays, std::span<SurfaceLight::Met> out, std::string &error,
                 const ParallelOptions &workers = {});
    // Rays traced so far, and how many of them came back known.
    std::uint64_t rays() const;
    std::uint64_t known() const;

  private:
    struct Impl;
    explicit MapGpuSurfaceRays(std::unique_ptr<Impl> state);
    std::unique_ptr<Impl> impl;
};
void test_map_gpu_surface();
}
