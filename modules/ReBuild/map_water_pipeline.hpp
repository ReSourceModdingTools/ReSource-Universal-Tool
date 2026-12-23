#pragma once
#include "modules/ReBuild/map_water_atlas.hpp"
#include "modules/ReBuild/map_water_bsp_collision.hpp"
#include "modules/ReBuild/map_water_bsp_render.hpp"
#include "modules/ReBuild/map_water_records.hpp"
#include "modules/ReBuild/map_water_spatial.hpp"
namespace rsr::map
{
struct WaterPipelineInfo
{
    bsp::WaterBspCollisionInfo collision;
    WaterAtlasInfo atlas;
    bsp::WaterBspRenderInfo render;
    WaterPartition partition;
    std::size_t plane_base{};
    bool collision_ready{}, spatial_ready{}, leaf_records_ready{}, surface_ready{}, structural_ready{}, engine_ready{};
    std::vector<std::string> warnings;
};
// Original complete component orchestration. Requires a fully admitted original
// SOLID base, explicit metadata bindings/opaque water words and a dry envelope.
// Stages one full copy, validates actual encoded/readback bytes, then atomically
// updates image/geometry/info. No files or claim of in-engine acceptance.
bool compile_water_pipeline(const CompileResult &scene, bsp::GeometryInfo &geometry, bsp::Container &image,
                            std::span<const bsp::WaterRenderMeshBinding> bindings,
                            std::span<const std::uint32_t> opaque_row_words, WaterPipelineInfo &info,
                            std::string &error);
void test_map_water_pipeline();
}
