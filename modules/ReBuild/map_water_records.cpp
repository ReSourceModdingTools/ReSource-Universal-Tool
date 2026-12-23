// Original serialization of the fields the S3 loader reads.
#include "modules/ReBuild/map_water_records.hpp"
#include "modules/ReBuild/map_water_format.hpp"
#include "modules/ReBuild/bsp_visibility_format.hpp"
#include <bit>
#include <cmath>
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
std::uint32_t word(const Bytes &b, std::size_t p)
{
    need(p <= b.size() && 4 <= b.size() - p, "Truncated water record");
    return std::uint32_t(b[p]) | (std::uint32_t(b[p + 1]) << 8) | (std::uint32_t(b[p + 2]) << 16) |
           (std::uint32_t(b[p + 3]) << 24);
}
void put(Bytes &b, std::uint32_t v)
{
    for (unsigned n = 0; n < 4; ++n)
        b.push_back(std::uint8_t(v >> (n * 8)));
}
void validate(const Bytes &rows, const bsp::Container &image)
{
    need(image.version == 47 && image.max_lump == 127, "Water records require BSP47");
    need(rows.size() % 12 == 0 && rows.size() / 12 <= std::size_t(water_format::s16_max) + 1,
         "Water records exceed the signed16 cell index range");
    const auto &textures = image.lumps[2].bytes;
    need(textures.size() % 16 == 0, "Invalid water texture-data stride");
    for (std::size_t p = 0; p < rows.size(); p += 12)
    {
        const float z = std::bit_cast<float>(word(rows, p));
        need(std::isfinite(z), "Invalid water surface height");
        need(word(rows, p + 8) < textures.size() / 16, "Water texture-data reference is absent");
    }
    const auto &cells = image.lumps[0x6b].bytes;
    // Cell ids are u16 visibility rows with 0xffff reserved as none (bsp_visibility_format.hpp); that is the bound.
    need(cells.size() % 8 == 0 && cells.size() / 8 <= visibility_format::u16_none, "Invalid water-cell stride");
    for (std::size_t p = 6; p < cells.size(); p += 8)
    {
        const auto index = static_cast<std::int16_t>(std::uint16_t(cells[p]) | (std::uint16_t(cells[p + 1]) << 8));
        need(index == -1 || (index >= 0 && std::size_t(index) < rows.size() / 12),
             "Cell references an absent water record");
    }
}
}
bool validate_water_leaf_records(const bsp::Container &image, std::string &error)
{
    error.clear();
    try
    {
        need(image.lumps[0x24].version == 0 && !image.lumps[0x24].four_cc, "Unsupported water-record descriptor");
        validate(image.lumps[0x24].bytes, image);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool emit_water_leaf_records(std::span<const WaterLeafRecord> records, bsp::Container &image, std::string &error)
{
    error.clear();
    try
    {
        need(image.lumps[0x24].bytes.empty() && !image.lumps[0x24].version && !image.lumps[0x24].four_cc,
             "Water-record append requires an empty owned descriptor");
        Bytes pending;
        pending.reserve(records.size() * 12);
        for (const auto &record : records)
        {
            need(record.opaque_word.has_value(),
                 "Water offset4 must be provided explicitly with its profile provenance");
            const float z = static_cast<float>(record.surface_height);
            need(std::isfinite(record.surface_height) && double(z) == record.surface_height,
                 "Water surface height requires exact finite float32");
            put(pending, std::bit_cast<std::uint32_t>(z));
            put(pending, *record.opaque_word);
            put(pending, record.texture_data_index);
        }
        validate(pending, image);
        image.lumps[0x24].bytes = std::move(pending);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
