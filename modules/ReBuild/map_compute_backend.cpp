// Original frontend adapter: GPU resources stay outside the headless compiler.
#include "modules/ReBuild/map_compute_backend.hpp"
#include "modules/ReBuild/map_gpu_compute.hpp"
#include "formats/map_compile_panel.hpp"
#include <cmath>

namespace rsr
{
bool run_map_lighting_preview(map::CompileResult &scene, const std::atomic_bool *cancel, std::string &backend,
                              std::string &error)
{
    error.clear();
    backend.clear();
    if (cancel && cancel->load(std::memory_order_relaxed))
    {
        error = "Lighting preview cancelled";
        return false;
    }
    if (scene.world_triangles.empty() || scene.lights.empty())
    {
        for (auto &triangle : scene.world_triangles)
        {
            triangle.preview_light = {};
            triangle.nearest_light = std::numeric_limits<std::size_t>::max();
        }
        backend = "No lighting work (no triangles or point lights)";
        return true;
    }
    map::MapGpuComputeOptions options;
    options.cancel = cancel;
    map::MapGpuLightingResult gpu;
    std::string gpu_error;
    if (map::compute_map_preview_lighting_gpu(scene, options, gpu, gpu_error))
    {
        if (gpu.samples.size() != scene.world_triangles.size())
        {
            error = "GPU preview result count mismatch";
            return false;
        }
        for (const auto &sample : gpu.samples)
        {
            if (sample.nearest_light != std::numeric_limits<std::size_t>::max() &&
                sample.nearest_light >= scene.lights.size())
            {
                error = "GPU preview returned invalid light identity";
                return false;
            }
            for (float value : sample.color)
                if (!std::isfinite(value) || value < 0)
                {
                    error = "GPU preview returned invalid color";
                    return false;
                }
        }
        if (cancel && cancel->load(std::memory_order_relaxed))
        {
            error = "Lighting preview cancelled";
            return false;
        }
        for (std::size_t i = 0; i < gpu.samples.size(); ++i)
        {
            scene.world_triangles[i].preview_light = gpu.samples[i].color;
            scene.world_triangles[i].nearest_light = gpu.samples[i].nearest_light;
        }
        backend = "Direct3D 11 compute: " + gpu.adapter_name;
        scene.diagnostics.push_back({map::CompileDiagnostic::Severity::Warning, 0,
                                     "GPU lighting is an offline preview; no engine lightmap was baked."});
        return true;
    }
    if (cancel && cancel->load(std::memory_order_relaxed))
    {
        error = "Lighting preview cancelled";
        return false;
    }
    map::CompileOptions cpu;
    cpu.cancel = cancel;
    cpu.workers = scene.parallel.requested_workers;
    if (!map::compute_map_preview_lighting_cpu(scene, cpu, error))
        return false;
    backend = "CPU fallback";
    scene.diagnostics.push_back({map::CompileDiagnostic::Severity::Warning, 0,
                                 "The graphics card could not make the preview, the processor did: " + gpu_error});
    return true;
}
void configure_map_compute_backend()
{
    set_map_compile_lighting_preview(run_map_lighting_preview, "Direct3D 11 hardware compute (CPU fallback)");
}
}
