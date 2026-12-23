#include "modules/ReBuild/map_water_atlas.hpp"
#include "modules/ReBuild/map_lightmap_format.hpp"
#include <stdexcept>
#include <algorithm>
#include <cmath>
namespace rsr::map
{
namespace
{
void need(bool good, const std::string &why)
{
    if (!good)
        throw std::runtime_error(why);
}
bool same(const bsp::Container &a, const bsp::Container &b)
{
    if (a.version != b.version || a.map_revision != b.map_revision || a.max_lump != b.max_lump)
        return false;
    for (std::size_t i = 0; i < 128; ++i)
        if (a.lumps[i].bytes != b.lumps[i].bytes || a.lumps[i].version != b.lumps[i].version ||
            a.lumps[i].four_cc != b.lumps[i].four_cc)
            return false;
    return true;
}
}
void test_map_water_atlas()
{
    auto fullbright = native_fullbright_water_atlas();
    need(fullbright.width == 4 && fullbright.height == 4 &&
             fullbright.first_plane_pixel == std::array<std::uint8_t, 4>{255, 255, 255, 63} &&
             fullbright.second_plane_pixel == std::array<std::uint8_t, 4>{127, 127, 127, 0},
         "Fullbright atlas patterns differ from native built-in DWORDs");
    for (unsigned axis = 0; axis < 3; ++axis)
    {
        double color = (double(fullbright.first_plane_pixel[axis]) / 255.) *
                       ((double(fullbright.first_plane_pixel[3]) / 255.) * 3.984375 + .015625);
        double directional = (double(fullbright.second_plane_pixel[axis]) / 255.) * 2.007874 - 1.;
        need(std::abs(color - 1.) < 1e-12 && std::abs(directional) < 1e-6,
             "Native water shader fullbright RGB/directional decode mismatch");
    }
    bsp::Container native_image;
    WaterAtlasInfo native_info;
    std::string native_error;
    need(append_water_lightmap_atlas(native_image, fullbright, native_info, native_error) &&
             native_info.native_fullbright_profile && !native_info.engine_ready,
         native_error);
    bsp::Container image;
    image.lumps[3].bytes = {1, 2, 3};
    image.lumps[0x55].bytes = {9, 8, 7};
    auto original = image;
    WaterAtlasOptions options;
    options.width = 2;
    options.height = 3;
    options.first_plane_pixel = {1, 2, 3, 4};
    options.second_plane_pixel = {5, 6, 7, 8};
    WaterAtlasInfo info;
    std::string error;
    need(append_water_lightmap_atlas(image, options, info, error), error);
    need(validate_water_lightmap_atlas(image, error), error);
    need(image.lumps[0x53].bytes == std::vector<std::uint8_t>{1, 0, 0, 0, 2, 0, 3, 0},
         "Atlas native8-byte header mismatch");
    // S3 loader contract: 2x3 R32 light IDs (0x00ffffff = unlit) = 24, BC5 of 4x8 aligned = 32, block plane 4x4/2 = 8.
    std::vector<std::uint8_t> companion;
    for (int i = 0; i < 6; ++i)
        companion.insert(companion.end(), {0xff, 0xff, 0xff, 0});
    companion.resize(64, 0);
    need(image.lumps[0x69].bytes == companion, "Atlas realtime-light companion differs from retail layout");
    auto &data = image.lumps[0x62].bytes;
    need(data.size() == 48, "Atlas native8B-per-texel size mismatch");
    for (std::size_t i = 0; i < 6; ++i)
        for (std::size_t lane = 0; lane < 4; ++lane)
            need(data[i * 4 + lane] == options.first_plane_pixel[lane] &&
                     data[24 + i * 4 + lane] == options.second_plane_pixel[lane],
                 "Atlas channels interleaved or changed caller pixels");
    need(info.page_index == 0 && info.width == 2 && info.height == 3 && info.sky_data_offset == 0 &&
             info.added_bytes == 56 && info.structural_ready && !info.engine_ready && !info.warnings.empty(),
         "Atlas result readiness/offset metadata mismatch");
    for (unsigned i = 0; i < 128; ++i)
        if (i != 0x53 && i != 0x62 && i != 0x69)
            need(image.lumps[i].bytes == original.lumps[i].bytes, "Atlas changed unowned lump (especially stale0x55)");
    auto once = image;
    WaterAtlasOptions second;
    second.width = second.height = 1;
    second.first_plane_pixel = {11, 12, 13, 14};
    second.second_plane_pixel = {21, 22, 23, 24};
    need(append_water_lightmap_atlas(image, second, info, error) && info.page_index == 1 &&
             info.sky_data_offset == 48 && image.lumps[0x62].bytes.size() == 56,
         "Atlas append did not preserve existing page offsets");
    need(std::equal(once.lumps[0x62].bytes.begin(), once.lumps[0x62].bytes.end(), image.lumps[0x62].bytes.begin()),
         "Atlas append changed prior page payload");
    std::vector<std::uint8_t> encoded;
    need(bsp::encode_container(image, encoded, error), error);
    bsp::Container parsed;
    need(bsp::parse_container(encoded, parsed, error) && same(parsed, image) &&
             validate_water_lightmap_atlas(parsed, error),
         "Atlas encoded container readback mismatch");
    auto reject = [&](bsp::Container bad, WaterAtlasOptions o) {
        auto saved = bad;
        WaterAtlasInfo sentinel;
        sentinel.page_index = 999;
        need(!append_water_lightmap_atlas(bad, o, sentinel, error) && !error.empty() && same(saved, bad) &&
                 sentinel.page_index == 999,
             "Invalid atlas append partially published");
    };
    auto badoptions = options;
    badoptions.width = 0;
    reject(image, badoptions);
    badoptions = options;
    badoptions.height = std::uint16_t(lightmap_format().max_page_dimension + 1);
    reject(image, badoptions);
    auto bad = image;
    bad.lumps[0x62].bytes.pop_back();
    reject(bad, options);
    bad = image;
    bad.lumps[0x53].bytes[0] = 4;
    reject(bad, options);
    bad = image;
    bad.lumps[0x53].bytes[1] = 1;
    reject(bad, options);
    bad = image;
    bad.lumps[0x53].version = 1;
    reject(bad, options);
    bad = image;
    bad.lumps[0x69].bytes = {0};
    reject(bad, options);
    bad = image;
    bad.lumps[0x5a].bytes = {0};
    reject(bad, options);
    bsp::Container maximum;
    WaterAtlasOptions tiny;
    tiny.width = tiny.height = 1;
    // 1 page below the page index limit of the format: the last page fits, the next one is refused.
    const auto pages = lightmap_format().max_pages;
    auto &headers = maximum.lumps[0x53].bytes;
    for (std::size_t i = 0; i + 1 < pages; ++i)
        headers.insert(headers.end(), {1, 0, 0, 0, 1, 0, 1, 0});
    maximum.lumps[0x62].bytes.resize((pages - 1) * 8);
    maximum.lumps[0x69].bytes = empty_realtime_lightmap_companions(headers);
    need(append_water_lightmap_atlas(maximum, tiny, info, error) && info.page_index == pages - 1, error);
    reject(maximum, tiny);
    maximum = {};
    maximum.map_revision = 29;
    need(append_water_lightmap_atlas(maximum, tiny, info, error), error);
}
}
