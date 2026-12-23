#pragma once
#include "formats/map_document.hpp"

namespace rsr::map
{
// Editor slider ranges; the simulation enforces only the stability floors (min_*).
struct HydraulicErosionLimits
{
    static constexpr unsigned max_iterations = 512;
    static constexpr double max_rainfall = 16, min_sediment_capacity = .001, max_sediment_capacity = 64,
                            min_height_change = .001, max_height_change = 65536;
};
struct HydraulicErosionOptions
{
    unsigned iterations{48};
    std::uint64_t seed{1};
    double rainfall{.25}, flow_rate{.5}, evaporation{.08};
    double sediment_capacity{2}, erosion_rate{.15}, deposition_rate{.25};
    double max_height_change{128};
    bool footprint{};
    TerrainPoint center{};
    double radius{256};
    std::size_t work_budget{SIZE_MAX}; // optional caller bounds
    std::size_t memory_budget{SIZE_MAX};
    const std::atomic_bool *cancel{};
};
struct HydraulicErosionStats
{
    std::size_t editable_vertices{}, changed_vertices{}, boundary_vertices{}, work{};
    unsigned iterations{};
    double eroded{}, deposited{}, max_water{}, height_sum_error{};
};
// Original synchronous heightfield water/sediment simulation. Admits only a
// unique-XY, uniformly spaced lattice with complete two-triangle cells; whole
// missing cells are holes. Indexed open boundaries are fixed and never welded.
// Four-neighbour water flow transports suspended sediment; capacity controls
// erosion/deposition, evaporation removes only water. Final sediment settles.
// Coordinates, topology, IDs, material slots and UVs are retained; only Z and
// derived normals change. True includes a valid no-op. On refusal/cancellation,
// output and stats remain unchanged. Output may alias input.
bool erode_terrain_hydraulic(const TerrainMesh &, const HydraulicErosionOptions &, TerrainMesh &output,
                             HydraulicErosionStats &, std::string &error);
// Exactly one selected Surface layer. Successful changes are one undo edit;
// valid no-op returns true without history. Precondition: the host has finished
// all active gestures/transactions. This action never ends another transaction.
bool erode_selected_terrain_hydraulic(Editor &, const HydraulicErosionOptions &, HydraulicErosionStats &,
                                      std::string &error);
void test_map_terrain_hydraulic();
}
