#pragma once
#include "modules/ReBuild/map_water_format.hpp"
#include "foundation/core.hpp"
#include <array>
#include <optional>
namespace rsr::map
{
// Exact28-byte S3 lump48 disk record.
// Pair names describe byte offsets; their native material/atlas roles are not
// inferred from the loader's UV-offset table. Both pairs must be supplied.
struct WaterVertex28
{
    std::uint32_t position_index{}, normal_index{};
    std::optional<std::array<double, 2>> uv_at8, uv_at20;
    std::array<std::uint8_t, 4> color{255, 255, 255, 255};
};
bool encode_water_vertices28(std::span<const WaterVertex28> vertices, std::size_t position_count,
                             std::size_t normal_count, Bytes &out, std::string &error,
                             std::size_t max_vertices = water_format::u16_index_max);
// Actual stock S3 depth-blend water uses disk flags0x200: selector2,
// lump49,32 bytes. The S3 converter consumes the first 28 bytes above plus
// a second normal-table index/sign at 28. Presence is mandatory.
struct WaterVertex32 : WaterVertex28
{
    std::optional<std::uint32_t> second_normal_with_sign;
};
bool encode_water_vertices32(std::span<const WaterVertex32> vertices, std::size_t position_count,
                             std::size_t normal_count, Bytes &out, std::string &error,
                             std::size_t max_vertices = water_format::u16_index_max);
void test_map_water_vertex();
}
