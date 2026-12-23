#include "modules/ReBuild/map_water_vertex.hpp"
#include <bit>
#include <limits>
namespace rsr::map
{
void test_map_water_vertex()
{
    auto need = [](bool value, const std::string &why) {
        if (!value)
            throw Error(why);
    };
    WaterVertex28 vertex;
    vertex.position_index = 3;
    vertex.normal_index = 5;
    vertex.uv_at8 = std::array<double, 2>{1.25, -2.5};
    vertex.color = {17, 34, 51, 68};
    vertex.uv_at20 = std::array<double, 2>{.125, .75};
    Bytes bytes;
    std::string error;
    need(encode_water_vertices28({&vertex, 1}, 10, 12, bytes, error), error);
    auto u32 = [&](std::size_t at) {
        return std::uint32_t(bytes[at]) | (std::uint32_t(bytes[at + 1]) << 8) | (std::uint32_t(bytes[at + 2]) << 16) |
               (std::uint32_t(bytes[at + 3]) << 24);
    };
    need(bytes.size() == 28 && u32(0) == 3 && u32(4) == 5, "Water vertex index offsets differ from native28B record");
    need(std::bit_cast<float>(u32(8)) == 1.25f && std::bit_cast<float>(u32(12)) == -2.5f && u32(16) == 0x44332211 &&
             std::bit_cast<float>(u32(20)) == .125f && std::bit_cast<float>(u32(24)) == .75f,
         "Water vertex UV/color byte offsets changed");
    auto saved = bytes;
    vertex.uv_at20.reset();
    need(!encode_water_vertices28({&vertex, 1}, 10, 12, bytes, error) && bytes == saved,
         "Missing explicit secondary pair modified water output");
    vertex.uv_at20 = std::array<double, 2>{0, 0};
    need(encode_water_vertices28({&vertex, 1}, 10, 12, bytes, error),
         "Explicit zero UV values were not preserved as authored data");
    saved = bytes;
    vertex.position_index = 10;
    need(!encode_water_vertices28({&vertex, 1}, 10, 12, bytes, error) && bytes == saved,
         "Out-of-range water index was admitted");
    vertex.position_index = 3;
    vertex.uv_at8 = std::array<double, 2>{std::numeric_limits<double>::quiet_NaN(), 0};
    need(!encode_water_vertices28({&vertex, 1}, 10, 12, bytes, error) && bytes == saved,
         "Nonfinite water UV changed output");
    WaterVertex32 bump;
    static_cast<WaterVertex28 &>(bump) = vertex;
    bump.position_index = 3;
    bump.uv_at8 = std::array<double, 2>{1.25, -2.5};
    bump.uv_at20 = std::array<double, 2>{.125, .75};
    bump.second_normal_with_sign = 0x80000007u;
    need(encode_water_vertices32({&bump, 1}, 10, 12, bytes, error), error);
    need(bytes.size() == 32 && u32(0) == 3 && u32(4) == 5 && u32(16) == 0x44332211 && u32(28) == 0x80000007u,
         "Native water32 color/normal2 byte layout mismatch");
    saved = bytes;
    bump.second_normal_with_sign.reset();
    need(!encode_water_vertices32({&bump, 1}, 10, 12, bytes, error) && bytes == saved,
         "Water32 missing second normal changed output");
    bump.second_normal_with_sign = 0x8000000cu;
    need(!encode_water_vertices32({&bump, 1}, 10, 12, bytes, error) && bytes == saved,
         "Water32 second normal bound was ignored");
}
}
