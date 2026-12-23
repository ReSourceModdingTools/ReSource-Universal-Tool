#pragma once
#include "modules/ReBuild/map_water_bsp_render.hpp"
namespace rsr::map
{
struct S3WaterProfileBindings
{
    std::vector<bsp::WaterRenderMeshBinding> meshes;
    std::vector<std::uint32_t> opaque_row_words;
    std::vector<std::string> warnings;
};
// Original authored bindings for the measured transparent S3 depth-blend
// profile and the pipeline's constant4x4 native fullbright page. Compatible
// material providers and in-game acceptance remain separate requirements.
bool make_s3_depth_blend_water_profile(const CompileResult &scene, S3WaterProfileBindings &out, std::string &error);
void test_map_water_profile();
}
