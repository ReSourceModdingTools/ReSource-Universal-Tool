#pragma once
// Original bounded procedural static-prop authoring; ground queries are caller-owned.
#include "formats/map_vegetation_scatter.hpp"
#include <functional>
#include <atomic>
namespace rsr::map
{
enum class PropScatterShape
{
    Rectangle,
    Circle
};
// What a prop may land on. Water: only the top of a water volume, as lily pads and pond scum need it.
enum class PropScatterSurface
{
    Any,
    Ground,
    Water
};
struct PropScatterModel
{
    std::string path;
    double weight{1}, radius{16};
    std::shared_ptr<const PropFootprint> footprint{}; // measured model: seats it on slopes and bumps
};
struct PropScatterOptions
{
    PropScatterShape shape{PropScatterShape::Rectangle};
    PropScatterSurface surface{PropScatterSurface::Any}; // applied by the caller's ground sampler
    Vec3 center{};
    double half_width{512}, half_depth{512}, radius{512};
    std::vector<PropScatterModel> palette;
    unsigned count{128}, max_attempts{};
    double density_per_10000_units2{}, min_spacing{32};
    double probe_height{512}, max_drop{8192}, max_slope_degrees{45}, surface_offset{};
    double min_scale{1}, max_scale{1}, min_yaw{}, max_yaw{360};
    std::uint64_t seed{1};
    bool align_to_ground{}, reject_overlap{true};
    const std::atomic_bool *cancel{};
};
struct PropScatterResult
{
    std::vector<VegetationPlacement> placements;
    std::uint64_t source_state_id{};
    std::size_t requested{}, attempts{}, ground_misses{}, slope_rejected{}, spacing_rejected{}, overlap_rejected{},
        uneven_rejected{};
    std::string warning;
};
using PropGroundSampler = std::function<bool(Vec3 probe, Vec3 &position, Vec3 &normal)>;
// True permits the sampled scaled model footprint. Caller can use cached object bounds.
using PropPlacementAllowed = std::function<bool(Vec3 position, double radius)>;
bool generate_prop_scatter(const PropScatterOptions &, const PropGroundSampler &, const PropPlacementAllowed &,
                           PropScatterResult &, std::string &error);
// One ordinary Editor undo entry; creates genuine prop_static entities, no brush groups.
bool commit_prop_scatter(Editor &, const PropScatterResult &, std::string &error);
}
