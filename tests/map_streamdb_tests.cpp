// StreamDB: a synthetic file with lumps out of order, a written copy, then one damaged field per case.
#include "formats/map_streamdb.hpp"
#include "foundation/core.hpp"
#include <cstring>
#include <functional>

namespace rsr::map
{
namespace
{
void need(bool value, const char *why)
{
    if (!value)
        throw Error(std::string("StreamDB test: ") + why);
}
template <class T> void put(std::vector<std::uint8_t> &out, std::size_t at, T value)
{
    if (out.size() < at + sizeof(T))
        out.resize(at + sizeof(T));
    std::memcpy(out.data() + at, &value, sizeof(T));
}
constexpr std::size_t lumps = 0xa8, header = 0x188, page_table = header + 48;
std::uint32_t word(std::uint16_t minor, std::uint32_t material, std::uint32_t mip, std::uint32_t coverage)
{
    return material | mip << (minor ? 12 : 10) | coverage << 16;
}
// 6 x 3 cells with stride 4 = 2 pages of 12 and 6 cells, both ending at the grid edge.
std::vector<std::uint8_t> fixture(std::uint16_t minor)
{
    std::vector<std::uint8_t> out(header);
    put<std::uint32_t>(out, 0, 0xCB00CBB5u);
    put<std::uint16_t>(out, 4, 8);
    put<std::uint16_t>(out, 6, minor);
    put<std::int32_t>(out, 8, -4);
    put<std::int32_t>(out, 0xc, -2);
    put<std::int32_t>(out, 0x10, 6);
    put<std::int32_t>(out, 0x14, 3);
    put<std::uint32_t>(out, 0x18, 4);
    put<float>(out, 0x1c, 128.f);
    put<float>(out, 0x20, 128.f);
    auto lump = [&](std::size_t index, std::uint64_t count) {
        put<std::uint64_t>(out, lumps + index * 16, out.size());
        put<std::uint64_t>(out, lumps + index * 16 + 8, count);
        return out.size();
    };
    // Page 0: 2 words in cell 1. Page 1: 1 word in its last cell.
    auto at = lump(5, 32 + 16);
    out.resize(at + 32 + 16);
    put<std::uint16_t>(out, at + 2, 2);
    put<std::uint32_t>(out, at + 4, word(minor, 0, 3, 0xffff));
    put<std::uint32_t>(out, at + 8, word(minor, 0, 2, 0x1234));
    put<std::uint16_t>(out, at + 32 + 10, 1);
    put<std::uint32_t>(out, at + 32 + 12, word(minor, 0, 5, 7));
    at = lump(4, 2);
    for (std::uint32_t i = 0; i < 2; ++i)
    {
        put<std::uint64_t>(out, at + i * 24, i * 32);
        put<std::int32_t>(out, at + i * 24 + 8, i ? 16 : 32);
        put<float>(out, at + i * 24 + 12, 1.f);
        put<std::int16_t>(out, at + i * 24 + 16, i ? 0 : -4);
        put<std::int16_t>(out, at + i * 24 + 18, -2);
        put<std::int16_t>(out, at + i * 24 + 20, i ? 2 : 0);
        put<std::int16_t>(out, at + i * 24 + 22, 1);
    }
    at = lump(1, 1);
    put<std::uint32_t>(out, at, 2);
    put<std::uint32_t>(out, at + 4, 77);
    put<std::uint64_t>(out, at + 8, 0x1122334455667788ull);
    put<std::uint64_t>(out, at + 16, 0);
    at = lump(0, 6);
    for (char c : {'a', '\0', 'w', 'a', 'l', '\0'})
        out.push_back(static_cast<std::uint8_t>(c));
    return out;
}
void refused(const char *name, const std::function<void(std::vector<std::uint8_t> &)> &damage)
{
    auto bytes = fixture(1);
    damage(bytes);
    try
    {
        (void)read_map_streamdb(bytes);
    }
    catch (const Error &)
    {
        return;
    }
    throw Error(std::string("StreamDB test: accepted ") + name);
}
}
void test_map_streamdb()
{
    for (std::uint16_t minor : {std::uint16_t(0), std::uint16_t(1)})
    {
        const auto db = read_map_streamdb(fixture(minor));
        need(db.version.minor == minor && db.version.material_bits == (minor ? 12u : 10u), "version or bit widths");
        need(db.materials.size() == 1 && db.materials[0].name == "wal" && db.materials[0].unknown == 77 &&
                 db.materials[0].guid == 0x1122334455667788ull,
             "material record");
        need(db.pages.size() == 2 && db.pages[0].cell_counts.size() == 12 && db.pages[0].cell_counts[1] == 2 &&
                 db.pages[0].words.size() == 2 && db.pages[1].cell_counts.size() == 6 &&
                 db.pages[1].cell_counts[5] == 1 && db.pages[1].words.size() == 1,
             "page cells");
        const auto value = decode_streamdb_word(db.version, db.pages[0].words[0]);
        need(value.material == 0 && value.mip == 3 && value.coverage == 0xffff, "coverage word fields");
        need(db.vtfs.empty() && db.vmts.empty() && db.notes.empty(), "absent lumps");
        const auto report = map_streamdb_json(db);
        need(report.find("\"pages\":2") != std::string::npos &&
                 report.find("\"words_the_engine_skips\":1") != std::string::npos,
             "report");
    }
    refused("a bad magic", [](auto &b) { b[0] ^= 1; });
    refused("an unknown version", [](auto &b) { b[6] = 9; });
    refused("a short header", [](auto &b) { b.resize(header - 1); });
    refused("a truncated file", [](auto &b) { b.pop_back(); });
    refused("a lump past the end", [](auto &b) { put<std::uint64_t>(b, lumps + 16 + 8, ~std::uint64_t{0}); });
    refused("a wrong page count", [](auto &b) { put<std::uint64_t>(b, lumps + 4 * 16 + 8, 1); });
    refused("a page past its data", [](auto &b) { put<std::int32_t>(b, page_table + 8, 64); });
    refused("bytes after the last cell", [](auto &b) { put<std::int32_t>(b, page_table + 8, 34); });
    refused("a cell past its page", [](auto &b) { put<std::uint16_t>(b, header + 2, 3); });
    refused("a word with an unknown material", [](auto &b) { put<std::uint32_t>(b, header + 4, 1); });
    refused("a zero cell size", [](auto &b) { put<float>(b, 0x1c, 0.f); });
    refused("a zero stride", [](auto &b) { put<std::uint32_t>(b, 0x18, 0); });
}
}
