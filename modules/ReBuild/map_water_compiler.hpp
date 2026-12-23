#pragma once
// Original collision/spatial water component integration; no publication.
#include "modules/ReBuild/map_water_bsp_collision.hpp"
#include "modules/ReBuild/map_water_spatial.hpp"
namespace rsr::map
{
struct WaterCompilerInfo
{
    WaterPartition partition;
    bsp::WaterBspCollisionInfo collision;
    std::size_t plane_base{};
    bool collision_ready{}, spatial_ready{}, render_ready{}, engine_ready{};
    std::vector<std::string> warnings;
};
// One full staging copy; both image and info commit only after structural
// collision/spatial checks and complete container encode/readback succeed.
// Input entities must already come from the collector's solid_document.
// Empty water list is an explicit no-op. No water rendering or file write.
bool compile_water_components(const CompileResult &scene, const bsp::GeometryInfo &geometry, bsp::Container &image,
                              WaterCompilerInfo &info, std::string &error);
void test_map_water_compiler();
}
