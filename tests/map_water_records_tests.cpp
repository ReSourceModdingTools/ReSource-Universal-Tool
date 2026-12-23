#include "modules/ReBuild/map_water_records.hpp"
#include <array>
#include <limits>
#include <stdexcept>
namespace rsr::map
{
void test_map_water_records()
{
    auto need = [](bool pass, const std::string &why) {
        if (!pass)
            throw std::runtime_error(why);
    };
    bsp::Container image;
    image.lumps[2].bytes.resize(16);
    image.lumps[0x6b].bytes.resize(8);
    image.lumps[7].bytes = {1, 2, 3};
    std::string error;
    std::array<WaterLeafRecord, 1> rows{{{32, 0, 0x12345678}}};
    need(emit_water_leaf_records(rows, image, error), error);
    need(image.lumps[0x24].bytes == std::vector<std::uint8_t>({0, 0, 0, 0x42, 0x78, 0x56, 0x34, 0x12, 0, 0, 0, 0}),
         "Water literal height/opaque/texture offsets changed");
    need(validate_water_leaf_records(image, error) && image.lumps[7].bytes == std::vector<std::uint8_t>({1, 2, 3}),
         "Water records changed unrelated data");
    auto saved = image.lumps[0x24].bytes;
    need(!emit_water_leaf_records(rows, image, error) && image.lumps[0x24].bytes == saved,
         "Water records overwrote existing data");
    auto bad = image;
    bad.lumps[0x6b].bytes[6] = 1;
    need(!validate_water_leaf_records(bad, error), "Absent cell water reference accepted");
    bad = image;
    bad.lumps[0x24].bytes.pop_back();
    need(!validate_water_leaf_records(bad, error), "Truncated water row accepted");
    image.lumps[0x24].bytes.clear();
    rows[0].opaque_word.reset();
    need(!emit_water_leaf_records(rows, image, error) && image.lumps[0x24].bytes.empty(),
         "Unproved default water word was invented");
    rows[0].opaque_word = 0;
    rows[0].texture_data_index = 1;
    need(!emit_water_leaf_records(rows, image, error) && image.lumps[0x24].bytes.empty(),
         "Absent water material accepted");
    rows[0].texture_data_index = 0;
    rows[0].surface_height = std::numeric_limits<double>::quiet_NaN();
    need(!emit_water_leaf_records(rows, image, error) && image.lumps[0x24].bytes.empty(),
         "Nonfinite water height accepted");
}
}
