#pragma once
#include "formats/map_bsp.hpp"
#include "foundation/core.hpp"

namespace rsr::map
{
struct Tf2S3LightingReport
{
    std::size_t pages{}, texels{}, realtime_bytes{}, world_lights{}, probes{}, prop_rows{};
    std::size_t cubemaps{}, shadow_environments{}, transcoded_lobes{}, placeholder_slots{};
    double maximum_visibility_error{}, maximum_coefficient_error{};
};

// Internal BSP37 -> internal BSP47. Caller preserves material-sort page IDs,
// prop order, model IDs and shadow mesh dependencies. For reordered props pass
// target-row -> source-row ordinals (an empty span means identity).
// Cube textures require the separate universal_map_cubemaps.py package stage.
bool convert_tf2_s3_lighting(std::span<const std::uint8_t> source, bsp::Container &target, Tf2S3LightingReport &,
                             std::string &error, std::span<const std::uint32_t> prop_ordinals = {});
int run_tf2_s3_lighting_cli(const std::vector<std::string> &args);
int test_tf2_s3_lighting();

struct SourceWorldRenderAdmission;
namespace bsp
{
struct StaticPropDictionary;
struct StaticPropModelBounds;
}
// Called after scene composition has finalized the hierarchy and render sorts.
void transfer_tf2_s3_sun(std::span<const std::uint8_t>, bsp::Container &, const SourceWorldRenderAdmission &,
                         const bsp::StaticPropDictionary &, std::span<const bsp::StaticPropModelBounds>);

struct SourcePropLightingReport;
namespace detail
{
void remap_shadow_materials(View sorts, View textures, View offsets, View names, const SourceWorldRenderAdmission &,
                            const bsp::Container &, Bytes &meshes);
void transcode_tf2_probe_lobes(std::vector<std::uint8_t> &, SourcePropLightingReport &);
}
}
