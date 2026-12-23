#pragma once
// Original ReSource deterministic surface scatter. No models are loaded/copied.
#include "formats/map_prop_seating.hpp"
#include <span>
#include <limits>

namespace rsr::map
{
// Editor slider ranges: the field types (the scatter itself does not cap count or density).
inline constexpr std::uint32_t vegetation_max_per_stroke = (std::numeric_limits<std::uint32_t>::max)();
inline constexpr double vegetation_max_density = (std::numeric_limits<float>::max)();
struct VegetationScatterOptions
{
    Vec3 center;
    double radius{128}, min_spacing{16}, max_slope_degrees{45};
    double min_scale{1}, max_scale{1}, min_yaw_degrees{}, max_yaw_degrees{360}, max_tilt_degrees{};
    // Zero density uses count. Positive density targets this many instances per
    // 10,000 square map units of circular brush area, still capped by count.
    double density_per_10000_units2{};
    std::uint32_t count{32}, max_attempts{}; // zero attempts chooses a bounded default
    std::uint64_t seed{1};
    std::vector<std::string> model_paths;
    // Relative pick weight per model_paths entry; missing or non-positive entries count as 1.
    std::vector<double> model_weights;
    // Signed contact adjustment along the sampled surface normal, in map units.
    // Use a small positive value for coplanar cards, or negative to bury roots.
    double surface_offset{};
    // Ground and model sizes: with them no part of a model's base stays in the air on slopes and bumps.
    std::shared_ptr<const PropSeating> seating;
};
struct VegetationPlacement
{
    std::string model;
    Vec3 position, angles, normal; // Source degrees: pitch / yaw / roll
    double uniform_scale{1};
};
struct VegetationScatterResult
{
    std::vector<VegetationPlacement> placements;
    std::size_t requested{}, attempts{}, eligible_triangles{}, proximity_checks{};
    std::size_t uneven_rejected{}; // no seat on the ground there: over an edge, or it would sink in completely
    std::vector<std::string> warnings;
};
// Uniform triangle-area sampling within a spherical surface brush, deterministic
// for the same ordered inputs/options. Existing positions participate in spacing
// (count and density are not capped; work is bounded by the attempt budget).
// Returns partial success with a warning if bounded work/spacing limits placement.
// Invalid input leaves output unchanged. Records do not imply engine readiness.
bool generate_vegetation_scatter(std::span<const ScatterSurfaceTriangle> surfaces,
                                 const VegetationScatterOptions &options, std::span<const Vec3> existing_positions,
                                 VegetationScatterResult &output, std::string &error);
void test_map_vegetation_scatter();
}
