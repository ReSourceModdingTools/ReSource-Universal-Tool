#pragma once
#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rsr::map
{
// Texture streaming database of a map, <game>/stbsp/<map>.stbsp. Versions and bit widths: profiles/formats/stbsp.json.
struct StreamDbVersion
{
    unsigned minor{}, material_bits{}, mip_bits{}, coverage_bits{};
    std::string game;
};
struct StreamDbLump
{
    std::uint64_t offset{}, count{}; // offset 0 = absent
};
struct StreamDbMaterial
{
    std::uint32_t name_offset{}, unknown{};
    std::uint64_t guid{};
    std::uint32_t vmt{}, vtf{}; // valid only when guid is 0
    std::string name;
};
struct StreamDbWord
{
    std::uint32_t material{}, mip{}, coverage{};
};
struct StreamDbPage
{
    std::uint64_t data_offset{}; // from the start of the page data lump
    std::int32_t data_size{};
    float coverage_scale{};      // multiplies the coverage of every word in the page
    std::array<std::int16_t, 2> mins{}, maxs{}; // cells, maxs is exclusive
    // Coverage words of each cell, x first, then y. The engine uses only the first word of a material in a cell.
    std::vector<std::uint16_t> cell_counts;
    std::vector<std::uint32_t> words;
};
struct StreamDb
{
    StreamDbVersion version;
    std::array<std::int32_t, 2> mins{}, length{};
    std::uint32_t stride{};
    std::array<float, 2> scale{};
    std::array<StreamDbLump, 6> lumps{};
    std::string names;
    std::vector<StreamDbMaterial> materials;
    std::vector<std::uint32_t> vtfs;
    std::vector<std::uint16_t> vmts;
    std::vector<StreamDbPage> pages;
    // Header bytes outside known fields and other findings that do not stop the reader.
    std::vector<std::string> notes;
};
// Reads and checks a whole file. Throws Error with the field and numbers when it is damaged.
StreamDb read_map_streamdb(std::span<const std::uint8_t> bytes);
StreamDbWord decode_streamdb_word(const StreamDbVersion &version, std::uint32_t word);
std::string map_streamdb_json(const StreamDb &db);
int run_map_streamdb_cli(const std::vector<std::string> &args);
void test_map_streamdb();
}
