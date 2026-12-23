#include "modules/ReBuild/map_water_profile.hpp"
#include <stdexcept>
namespace rsr::map
{
void test_map_water_profile()
{
    auto need = [](bool pass, const std::string &why) {
        if (!pass)
            throw std::runtime_error(why);
    };
    CompileResult scene;
    scene.success = true;
    scene.materials.push_back({"world/water/water_dirty_01_depth_blend", 256, 256});
    scene.water_volumes.push_back({5, {{-8, -8, 0}, {8, 8, 16}}, 0});
    S3WaterProfileBindings profile;
    std::string error;
    need(make_s3_depth_blend_water_profile(scene, profile, error), error);
    need(profile.meshes.size() == 1 && profile.opaque_row_words == std::vector<std::uint32_t>{0} &&
             !profile.warnings.empty(),
         "S3 water profile lost scope warnings or row policy");
    const auto &mesh = profile.meshes[0];
    need(mesh.range_ordinal == 2 && mesh.lightmap_index == -1 && mesh.vertices && mesh.mesh_bytes10_21 &&
             mesh.sort_words4_6,
         "S3 water profile lacks required binding metadata");
    need((*mesh.mesh_bytes10_21)[0] == 2 && (*mesh.mesh_bytes10_21)[1] == 0 && (*mesh.sort_words4_6)[1] == 3,
         "S3 water tile or inclusive-span profile changed");
    for (const auto &vertex : *mesh.vertices)
        need(vertex.uv_at20 == std::array<double, 2>{.125, .125} && vertex.tangent.x == 1 && vertex.tangent.y == 0 &&
                 vertex.tangent.z == 0 && !vertex.tangent_sign,
             "Water atlas/tangent profile changed");
    scene.water_volumes[0].material = 1;
    need(!make_s3_depth_blend_water_profile(scene, profile, error) && profile.meshes.size() == 1,
         "Invalid water material changed the prior profile");
}
}
