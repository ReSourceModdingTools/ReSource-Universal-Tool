#pragma once
// Original source-plane binding and native query-submodel staging. No engine edits.
#include "formats/map_bsp.hpp"
namespace rsr::map
{
struct SourceEnvironmentPlane
{
    Vec3 normal;
    double distance{};
};
struct SourceEnvironmentVolume
{
    ObjectId entity{};
    std::uint32_t environment_index{};
    Vec3 origin;
    CompileBounds local_bounds;
    std::vector<SourceEnvironmentPlane> planes;
    Entity source_properties;
    double maximum_box_corner_violation{};
};
struct SourceEnvironmentVolumeOptions
{
    // Zero means exact real-halfspace containment. Nonzero must be a caller's
    // explicit analysis error budget; it is retained in the output, not hidden.
    double halfspace_error_budget{};
    // Source entity planes are printed float32 values. Permit a real-arithmetic
    // corner discrepancy only when all float32 dot orderings still contain the
    // corner, including one-rounding evaluation. Never admits a positive float
    // plane cut; the maximum real discrepancy remains recorded on the volume.
    bool source_float32_redundant_planes{};
    // Optional caller bounds; default unbounded (input size bounds the work).
    std::size_t maximum_volumes{SIZE_MAX}, maximum_planes{SIZE_MAX};
};
struct SourceEnvironmentVolumeAssembly
{
    std::vector<SourceEnvironmentVolume> volumes;
    std::vector<Entity> runtime_entities;
    std::vector<std::uint32_t> model_indices;
    double admitted_halfspace_error_budget{};
    bool analysis_only{true}, engine_ready{};
};
// Requires source provenance on every selected entity. Caller must have pinned
// the source document to the actual BSP; this does not authenticate a forged rmap.
bool bind_source_environment_box_volumes(const Document &, std::string_view source_sha256,
                                         std::vector<SourceEnvironmentVolume> &, std::string &,
                                         SourceEnvironmentVolumeOptions = {});
// Stages dedicated type8 query roots in NEW brush models. Model0's root and all
// existing collision/render bytes remain unchanged; no inline *coll assumption.
// Only exact native-grid boxes plus explicitly admitted source-plane error are
// supported. Runtime lifecycle/environment shadow ownership remains unverified.
bool emit_source_environment_box_submodels(std::span<const SourceEnvironmentVolume>, bsp::Container &,
                                           SourceEnvironmentVolumeAssembly &, std::string &,
                                           SourceEnvironmentVolumeOptions = {});
bool validate_source_environment_box_submodels(const bsp::Container &before, const bsp::Container &after,
                                               std::span<const SourceEnvironmentVolume>, std::string &,
                                               SourceEnvironmentVolumeOptions = {});
int run_map_source_environment_assembly_cli(const std::vector<std::string> &);
}
