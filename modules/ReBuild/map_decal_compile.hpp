#pragma once
#include "formats/map_bsp.hpp"
#include "modules/ReBuild/map_water_partition.hpp"
namespace rsr::map::bsp
{
struct DecalCompileInfo
{
    std::size_t added_meshes{}, added_triangles{}, added_vertices{};
    bool structural_ready{}, engine_ready{};
    std::vector<std::string> warnings;
};
bool append_decal_bsp(std::span<const CompileTriangle> triangles, Container &image, GeometryInfo &geometry,
                      DecalCompileInfo &out, std::string &error, const WaterPartition *water_partition = nullptr);
bool validate_complete_decal_candidate(const Container &image, std::string &error);
void test_map_decal_compile();
}
