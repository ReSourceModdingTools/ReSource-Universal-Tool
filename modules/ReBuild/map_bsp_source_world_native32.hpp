#pragma once
#include "modules/ReBuild/map_bsp_source_world_render.hpp"
namespace rsr::map
{
struct SourceWorldNative32Options : SourceWorldRenderOptions
{
    // Explicit measured WLDC/native32 shader admission; never inferred from a
    // source TF|2 mesh flag. CLI checks the converted, hash-bound declarations.
    bool wldc_native32_verified{};
    bool special_sky_native20_verified{};
};
struct SourceWorldNative32Info
{
    SourceWorldRenderInfo render;
    std::size_t tangent_vertices{}, original_normals{}, output_bytes{};
    bool collision_preserved{}, source_lighting_preserved{}, engine_ready{};
    std::string profile{"s3-source-linked-native32-wldc-fullbright-analysis-only"};
};
// Replaces only render ABI-owned records in a source-compared unlit candidate.
// Existing collision, entities, static props and spatial data remain byte exact.
// A tangent the source vertex carries is kept (carried_tangent, rsr/map_compile.hpp). The others are reconstructed
// from valid primary UVs; singular UVs refuse.
bool upgrade_source_world_native32_analysis(const Document &, const BspSourceRenderBindings &,
                                            const SourceWorldRenderAdmission &, const bsp::Container &,
                                            bsp::Container &, SourceWorldNative32Info &, std::string &,
                                            SourceWorldNative32Options options = {});
bool validate_source_world_native32_analysis(const Document &, const BspSourceRenderBindings &,
                                             const SourceWorldRenderAdmission &, const bsp::Container &,
                                             SourceWorldNative32Info &, std::string &,
                                             SourceWorldNative32Options options = {});
int run_map_source_world_native32_analysis_cli(const std::vector<std::string> &);
void test_map_source_world_native32_analysis();
}
