#pragma once
#include "formats/map_navmesh.hpp"
namespace rsr::map
{
// Dedicated, cached hardware D3D11 compute device; never uses editor context.
// 0=blocked,1=walkable,2=uncertain (caller uses exact native CPU classifier).
// Returns false for small inputs/device/resource/cancellation/deadline failures;
// caller keeps its bounded CPU route. Atomic output and no game/GUI launch.
bool run_map_navmesh_gpu_prepass(std::span<const CompileTriangle> triangles, float slope,
                                 std::vector<std::uint8_t> &output, std::string &backend, std::string &error,
                                 const std::atomic_bool *cancel = nullptr);
bsp::CandidateNavmeshCallback make_gpu_candidate_navmesh_callback(NavMeshOptions options = {});
void test_map_navmesh_gpu_prepass();
}
