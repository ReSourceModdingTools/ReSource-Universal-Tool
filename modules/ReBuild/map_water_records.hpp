#pragma once
#include "formats/map_bsp.hpp"
#include <optional>
namespace rsr::map
{
struct WaterLeafRecord
{
    double surface_height{};
    std::uint32_t texture_data_index{};
    // Native conversion reads offsets0/8. Offset4 remains an explicit opaque
    // word, not an asserted minimum-depth field or an inferred default.
    std::optional<std::uint32_t> opaque_word;
};
bool emit_water_leaf_records(std::span<const WaterLeafRecord> records, bsp::Container &image, std::string &error);
bool validate_water_leaf_records(const bsp::Container &image, std::string &error);
void test_map_water_records();
}
