#include "modules/ReBuild/map_navmesh_gpu.hpp"
#include "modules/ReBuild/map_navmesh/nav_prelude.hpp"
#include "Recast/Include/Recast.h"
#include <algorithm>
#include <stdexcept>
namespace rsr::map
{
void test_map_navmesh_gpu_prepass()
{
    auto need = [](bool value, const std::string &why) {
        if (!value)
            throw std::runtime_error(why);
    };
    std::vector<CompileTriangle> triangles(4096);
    for (std::size_t i = 0; i < triangles.size(); ++i)
    {
        auto &t = triangles[i];
        std::array<Vec3, 3> points;
        Vec3 normal{0, 0, 1};
        switch (i % 7)
        {
        case 0:
            points = {Vec3{0, 0, 0}, Vec3{128, 0, 0}, Vec3{0, 128, 0}};
            break;
        case 1:
            points = {Vec3{0, 0, 0}, Vec3{0, 128, 0}, Vec3{128, 0, 0}};
            break; // repaired winding
        case 2:
            points = {Vec3{0, 0, 0}, Vec3{0, 128, 0}, Vec3{0, 128, 128}};
            normal = {1, 0, 0};
            break;
        case 3:
            points = {Vec3{0, 0, 0}, Vec3{128, 0, 0}, Vec3{0, 128, 0}};
            normal = {0, 0, -1};
            break;
        case 4:
            points = {Vec3{0, 0, 0}, Vec3{128, 0, 0}, Vec3{0, 128, 128}};
            normal = normalized(cross(points[1], points[2]));
            break; // threshold
        case 5:
            points = {Vec3{0, 0, 0}, Vec3{128, 0, 0}, Vec3{0, 128, 73.900834}};
            normal = normalized(cross(points[1], points[2]));
            break;
        default:
            points = {Vec3{9999998, 0, 0}, Vec3{9999998.01, 0, 0}, Vec3{9999998, 1, 0}};
            break; // collapses only at float32
        }
        for (unsigned j = 0; j < 3; ++j)
            t.vertices[j] = {points[j], normal, {0, 0}};
    }
    std::vector<std::uint8_t> output{99};
    std::string backend, error;
    need(!run_map_navmesh_gpu_prepass({}, 45, output, backend, error) && !error.empty() &&
             output == std::vector<std::uint8_t>{99},
         "Empty navigation input was not refused atomically");
    auto degenerate = triangles;
    for (auto &vertex : degenerate[1].vertices)
        vertex.position = {0, 0, 0};
    need(!run_map_navmesh_gpu_prepass(degenerate, 45, output, backend, error) && !error.empty() &&
             output == std::vector<std::uint8_t>{99},
         "Degenerate navigation input published partial GPU data");
    // No minimum input size: a single triangle is classified on the GPU like any other input.
    std::vector<std::uint8_t> single;
    std::string single_backend;
    need(run_map_navmesh_gpu_prepass({triangles.data(), 1}, 45, single, single_backend, error), error);
    need(single == std::vector<std::uint8_t>{1} && single_backend.starts_with("D3D11 GPU walkability:"),
         "Single-triangle navigation input was not classified on the GPU");
    std::atomic_bool cancelled{true};
    need(!run_map_navmesh_gpu_prepass(triangles, 45, output, backend, error, &cancelled) &&
             output == std::vector<std::uint8_t>{99},
         "Cancelled navigation GPU prepass published data");
    need(run_map_navmesh_gpu_prepass(triangles, 45, output, backend, error), error);
    need(output.size() == triangles.size() && backend.starts_with("D3D11 GPU walkability:"),
         "Actual navigation GPU backend did not report hardware classification");
    std::size_t accelerated = 0, uncertain = 0, walkable = 0, blocked = 0;
    for (std::size_t i = 0; i < triangles.size(); ++i)
    {
        auto t = triangles[i];
        auto normal = t.vertices[0].normal + t.vertices[1].normal + t.vertices[2].normal;
        auto winding =
            cross(t.vertices[1].position - t.vertices[0].position, t.vertices[2].position - t.vertices[0].position);
        if (dot(winding, normal) < 0)
            std::swap(t.vertices[1], t.vertices[2]);
        rdVec3D points[3];
        for (unsigned j = 0; j < 3; ++j)
        {
            auto p = t.vertices[j].position;
            points[j] = rdVec3D(float(p.x), float(p.y), float(p.z));
        }
        int indices[]{0, 1, 2};
        unsigned char area = 0;
        rcMarkWalkableTriangles(nullptr, 45, points, 3, indices, 1, &area, false);
        bool expected = area == RC_WALKABLE_AREA;
        if (output[i] == 2)
        {
            ++uncertain;
            continue;
        }
        ++accelerated;
        need(bool(output[i]) == expected, "GPU walkability differs from actual retained native float32 classifier");
        if (output[i])
            ++walkable;
        else
            ++blocked;
    }
    need(accelerated > 2000 && uncertain > 500 && walkable && blocked,
         "GPU test did not cover actual accelerated ordinary and CPU-boundary triangles");
    std::vector<std::uint8_t> repeat;
    std::string repeat_backend;
    need(run_map_navmesh_gpu_prepass(triangles, 45, repeat, repeat_backend, error) && repeat == output &&
             repeat_backend == backend,
         "Cached navigation GPU device changed classification");
}
}
