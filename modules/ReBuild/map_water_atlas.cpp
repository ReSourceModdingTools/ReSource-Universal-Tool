// Original component producer. The S3 loader consumes
// header0x53, dimensions at+4/+6, type1 sky0x62 with width*height*8 bytes.
#include "foundation/core.hpp"
#include "modules/ReBuild/map_water_atlas.hpp"
#include "modules/ReBuild/map_lightmap_format.hpp"
#include <algorithm>
#include <stdexcept>
namespace rsr::map
{
namespace
{
using Bytes = std::vector<std::uint8_t>;
void need(bool good, const char *why)
{
    if (!good)
        throw std::runtime_error(why);
}
std::uint16_t word(const Bytes &b, std::size_t p)
{
    need(p <= b.size() && b.size() - p >= 2, "Truncated lightmap header field");
    return std::uint16_t(b[p]) | std::uint16_t(b[p + 1]) << 8;
}
void put(Bytes &b, std::uint16_t value)
{
    b.push_back(std::uint8_t(value));
    b.push_back(std::uint8_t(value >> 8));
}
void validate(const Bytes &headers, const Bytes &data)
{
    const auto &format = lightmap_format();
    need(headers.size() % 8 == 0 && headers.size() / 8 <= format.max_pages,
         "Lightmap header size is not a multiple of 8 or has more pages than the format can index");
    std::size_t expected = 0;
    for (std::size_t p = 0; p < headers.size(); p += 8)
    {
        need(headers[p] == 1 && headers[p + 1] == 0 && headers[p + 2] == 0 && headers[p + 3] == 0,
             "Only original uncompressed type1/zero-reserved atlas headers are admitted");
        auto width = word(headers, p + 4), height = word(headers, p + 6);
        need(width && height && width <= format.max_page_dimension && height <= format.max_page_dimension,
             "Lightmap page dimensions are outside the format limit");
        auto bytes = std::size_t(width) * height * 8;
        need(bytes <= format.max_component_bytes - expected, "Lightmap sky data exceeds the lump size limit");
        expected += bytes;
    }
    need(data.size() == expected, "Lightmap sky bytes do not equal type1 width*height*8 total");
}
}
WaterAtlasOptions native_fullbright_water_atlas(std::uint16_t width, std::uint16_t height)
{
    WaterAtlasOptions result;
    result.width = width;
    result.height = height;
    return result;
}
bool validate_water_lightmap_atlas(const bsp::Container &image, std::string &error)
{
    error.clear();
    try
    {
        need(image.version == 47 && image.max_lump == 127,
             "Unsupported water atlas BSP profile");
        need(image.lumps[0x53].version == 0 && !image.lumps[0x53].four_cc && image.lumps[0x62].version == 0 &&
                 !image.lumps[0x62].four_cc,
             "Unsupported water atlas descriptor version/compression");
        need(image.lumps[0x5a].bytes.empty() && image.lumps[0x69].version == 0 && !image.lumps[0x69].four_cc,
             "Unsupported realtime lightmap companion version/compression");
        validate(image.lumps[0x53].bytes, image.lumps[0x62].bytes);
        need(image.lumps[0x69].bytes == empty_realtime_lightmap_companions(image.lumps[0x53].bytes),
             "Every lightmap page needs its native realtime-light companion (lump 0x69)");
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool append_water_lightmap_atlas(bsp::Container &image, const WaterAtlasOptions &options, WaterAtlasInfo &info,
                                 std::string &error)
{
    error.clear();
    try
    {
        if (!validate_water_lightmap_atlas(image, error))
            return false;
        const auto &format = lightmap_format();
        need(options.width && options.height && options.width <= format.max_page_dimension &&
                 options.height <= format.max_page_dimension,
             "Lightmap page dimensions are outside the format limit");
        auto pages = image.lumps[0x53].bytes.size() / 8;
        need(pages < format.max_pages, "Water lightmap page count limit reached");
        auto count = std::size_t(options.width) * options.height;
        auto added = count * 8;
        need(added <= format.max_component_bytes - image.lumps[0x62].bytes.size(),
             "Lightmap sky data exceeds the lump size limit");
        std::size_t budget = 2064;
        for (auto &lump : image.lumps)
        {
            need(lump.bytes.size() <= std::size_t(rsr::available_physical_memory()) - budget,
                 "Existing BSP exceeds aggregate byte budget");
            budget = (budget + lump.bytes.size() + 3) & ~std::size_t(3);
            need(budget <= std::size_t(rsr::available_physical_memory()), "Existing BSP exceeds aggregate byte budget");
        }
        need(added + 8 + realtime_lightmap_companion_bytes(options.width, options.height) <=
                 std::size_t(rsr::available_physical_memory()) - budget,
             "Water atlas exceeds aggregate BSP byte budget");
        auto headers = image.lumps[0x53].bytes, data = image.lumps[0x62].bytes;
        headers.insert(headers.end(), {1, 0, 0, 0});
        put(headers, options.width);
        put(headers, options.height);
        data.reserve(data.size() + added);
        for (std::size_t i = 0; i < count; ++i)
            data.insert(data.end(), options.first_plane_pixel.begin(), options.first_plane_pixel.end());
        for (std::size_t i = 0; i < count; ++i)
            data.insert(data.end(), options.second_plane_pixel.begin(), options.second_plane_pixel.end());
        validate(headers, data);
        WaterAtlasInfo result;
        result.page_index = static_cast<std::uint16_t>(pages);
        result.width = options.width;
        result.height = options.height;
        result.sky_data_offset = image.lumps[0x62].bytes.size();
        result.added_bytes = added + 8;
        result.structural_ready = true;
        auto native_profile = native_fullbright_water_atlas();
        result.native_fullbright_profile = options.first_plane_pixel == native_profile.first_plane_pixel &&
                                           options.second_plane_pixel == native_profile.second_plane_pixel;
        result.warnings.push_back(
            result.native_fullbright_profile
                ? "Native fullbright/grey-alpha-zero lightmap patterns emitted; this is fallback-quality lighting, not "
                  "a scene bake or proof of engine acceptance"
                : "Type1 lightmap header and planar bytes are structurally valid; custom caller channel values are not "
                  "proof of baked lighting");
        // The engine uploads a page only with its realtime-light companion; retail pages always carry one.
        auto realtime = empty_realtime_lightmap_companions(headers);
        image.lumps[0x53].bytes = std::move(headers);
        image.lumps[0x62].bytes = std::move(data);
        image.lumps[0x69].bytes = std::move(realtime);
        info = std::move(result);
        return true;
    }
    catch (const std::exception &e)
    {
        if (error.empty())
            error = e.what();
        return false;
    }
}
}
