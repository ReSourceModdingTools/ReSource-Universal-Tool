// Authored synthetic record recovery and transactional rejection.
#include "modules/ReBuild/map_bsp_import.hpp"
#include <bit>
#include <stdexcept>
namespace rsr::map
{
void test_map_bsp_import()
{
    using B = std::vector<std::uint8_t>;
    std::array<B, 128> l;
    auto put = [](B &b, std::size_t p, std::uint32_t n) {
        if (b.size() < p + 4)
            b.resize(p + 4);
        for (unsigned i = 0; i < 4; ++i)
            b[p + i] = std::uint8_t(n >> (i * 8));
    };
    auto scalar = [&](B &b, std::size_t p, float x) {
        put(b, p, std::bit_cast<std::uint32_t>(x));
    };
    std::string entities = "{\n\"classname\" \"worldspawn\"\n}\n";
    l[0] = B(entities.begin(), entities.end());
    l[2].resize(36);
    l[43] = {'w', 'o', 'r', 'l', 'd', '/', 't', 'e', 's', 't', 0};
    l[44].resize(4);
    l[3].resize(36);
    scalar(l[3], 12, 64);
    scalar(l[3], 28, 64);
    l[30].resize(12);
    scalar(l[30], 8, 1);
    l[14].resize(32);
    put(l[14], 28, 1);
    l[73].resize(132);
    for (unsigned v = 0; v < 3; ++v)
    {
        put(l[73], v * 44, v);
        scalar(l[73], v * 44 + 8, float(v) * .5f);
    }
    l[79] = {0, 0, 2, 0, 1, 0};
    l[80].resize(28);
    l[80][4] = 1;
    put(l[80], 24, 0x200);
    l[82].resize(12);
    B bytes(2064);
    put(bytes, 0, 0x50534272);
    put(bytes, 4, 37);
    put(bytes, 8, 30);
    put(bytes, 12, 127);
    for (unsigned i = 0; i < 128; ++i)
    {
        put(bytes, 16 + i * 16, std::uint32_t(bytes.size()));
        put(bytes, 20 + i * 16, std::uint32_t(l[i].size()));
        if (i == 2 || i == 73)
            put(bytes, 24 + i * 16, 1);
        bytes.insert(bytes.end(), l[i].begin(), l[i].end());
    }
    auto check = [](bool p, const char *why) {
        if (!p)
            throw std::runtime_error(why);
    };
    Document output;
    BspImportReport report;
    std::string error;
    check(import_titanfall2_bsp(bytes, output, report, error), error.c_str());
    check(output.terrains.size() == 1 && report.triangles == 1 && report.vertices == 3 && report.version == 37,
          "BSP recovered record counts differ");
    const auto &mesh = output.terrains[0];
    auto a = mesh.vertices[mesh.triangles[0].indices[1]].position,
         b = mesh.vertices[mesh.triangles[0].indices[2]].position;
    check(a.x == 64 && b.y == 64 && mesh.materials[0] == "world/test", "BSP winding/material recovery differs");
    check(mesh.vertices[1].uv[0] == 1, "BSP UV recovery lost source index");
    auto reject = [&](B bad) {
        auto prior = report.source_sha256;
        auto n = output.terrains.size();
        check(!import_titanfall2_bsp(bad, output, report, error) && !error.empty(), "Malformed BSP import accepted");
        check(output.terrains.size() == n && report.source_sha256 == prior, "Rejected BSP import changed outputs");
    };
    auto bad = bytes;
    put(bad, 4, 47);
    reject(bad);
    bad = bytes;
    put(bad, 16 + 80 * 16, 0xfffffff0);
    reject(bad);
    bad = bytes;
    put(bad, 28 + 73 * 16, 1);
    reject(bad);
    bad = bytes;
    put(bad, 16 + 80 * 16, 2064);
    reject(bad);
    auto offset = std::uint32_t(bytes[16 + 79 * 16]) | std::uint32_t(bytes[17 + 79 * 16]) << 8 |
                  std::uint32_t(bytes[18 + 79 * 16]) << 16 | std::uint32_t(bytes[19 + 79 * 16]) << 24;
    bad = bytes;
    bad[offset] = 255;
    bad[offset + 1] = 255;
    reject(bad);
}
}
