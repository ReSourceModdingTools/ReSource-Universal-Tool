#pragma once
#include "formats/map_bsp.hpp"
namespace rsr::map
{
// Native built-in fullbright and grey-alpha-zero patterns are verified by
// the S3 material system and the water shader.
struct WaterAtlasOptions
{
    std::uint16_t width{4}, height{4};
    std::array<std::uint8_t, 4> first_plane_pixel{255, 255, 255, 63};
    std::array<std::uint8_t, 4> second_plane_pixel{127, 127, 127, 0};
};
struct WaterAtlasInfo
{
    std::uint16_t page_index{}, width{}, height{};
    std::size_t sky_data_offset{}, added_bytes{};
    bool structural_ready{}, native_fullbright_profile{}, engine_ready{};
    std::vector<std::string> warnings;
};
// Original type1 eight-byte-header/eight-bytes-per-texel append. Owns only
// header0x53 and sky-data0x62, with two planar caller-supplied RGBA channels.
// Refuses mixed compressed formats and nonempty realtime companion data.
// Atomic; no files, texture provider changes or light baking.
WaterAtlasOptions native_fullbright_water_atlas(std::uint16_t width = 4, std::uint16_t height = 4);
bool append_water_lightmap_atlas(bsp::Container &image, const WaterAtlasOptions &options, WaterAtlasInfo &info,
                                 std::string &error);
bool validate_water_lightmap_atlas(const bsp::Container &image, std::string &error);
void test_map_water_atlas();
}
