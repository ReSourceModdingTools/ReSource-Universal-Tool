#include "foundation/core.hpp"
#include <array>

namespace rsr
{
namespace
{
void put(Bytes &b, std::size_t at, std::uint32_t value, unsigned count = 4)
{
    for (unsigned i = 0; i < count; ++i)
        b[at + i] = static_cast<std::uint8_t>(value >> (8 * i));
}
void expect_texture(bool ok, std::string_view why)
{
    if (!ok)
        throw Error("Texture selftest: " + std::string(why));
}
template <class F> void reject_texture(F f, std::string_view why)
{
    bool failed = false;
    try
    {
        f();
    }
    catch (const Error &)
    {
        failed = true;
    }
    expect_texture(failed, why);
}
Bytes vtf_fixture(unsigned minor, unsigned format, unsigned width = 8, unsigned height = 8, unsigned mips = 4)
{
    const unsigned header = minor >= 3 ? 88 : minor >= 2 ? 80 : 64;
    Bytes b(header, 0);
    put(b, 0, 0x00465456);
    put(b, 4, 7);
    put(b, 8, minor);
    put(b, 12, header);
    put(b, 16, width, 2);
    put(b, 18, height, 2);
    put(b, 24, 1, 2);
    put(b, 52, format);
    put(b, 56, mips, 1);
    put(b, 57, 0xffffffff);
    if (minor >= 2)
        put(b, 63, 1, 2);
    if (minor >= 3)
    {
        put(b, 68, 1);
        put(b, 80, 0x30);
        put(b, 84, header);
    }
    const unsigned block = format == 13 || format == 20 ? 8 : 16;
    for (unsigned level = mips; level-- > 0;)
    {
        const auto w = std::max(1u, width >> level), h = std::max(1u, height >> level);
        b.insert(b.end(), ((w + 3) / 4) * ((h + 3) / 4) * block, static_cast<std::uint8_t>(level + 1));
    }
    return b;
}
}
void test_texture()
{
    for (auto minor : {0u, 1u, 2u, 3u, 4u, 5u})
        for (auto format : {13u, 14u, 15u, 20u})
        {
            const auto b = vtf_fixture(minor, format);
            const auto exported = export_vtf_dds(b, "texture/test.dds");
            expect_texture(exported.files.size() == 1 && exported.files[0].path == "texture/test.dds",
                           "output route/count");
            const auto &d = exported.files[0].bytes;
            View v{d};
            expect_texture(v.u32(0) == 0x20534444 && v.u32(4) == 124 && v.u32(76) == 32,
                           "DDS signatures and struct sizes");
            expect_texture(v.u32(12) == 8 && v.u32(16) == 8 && v.u32(28) == 4, "DDS dimensions and mip count");
            expect_texture(v.u32(8) == 0xa1007 && v.u32(108) == 0x401008 && v.u32(80) == 4, "DDS surface flags");
            const unsigned block = format == 13 || format == 20 ? 8 : 16;
            expect_texture(v.u32(20) == block * 4 && d.size() == 128 + block * 7, "block and output sizing");
            expect_texture(v.u32(84) == (format == 14   ? 0x33545844u
                                         : format == 15 ? 0x35545844u
                                                        : 0x31545844u),
                           "DDS FourCC");
            std::size_t at = 128;
            for (unsigned level = 0; level < 4; ++level)
            {
                const auto count = level == 0 ? block * 4 : block;
                expect_texture(std::all_of(d.begin() + at, d.begin() + at + count,
                                           [level](auto byte) { return byte == level + 1; }),
                               "mip reordering preserves all blocks");
                at += count;
            }
            for (std::size_t prefix = 0; prefix < b.size(); ++prefix)
                reject_texture([&] { export_vtf_dds(std::span(b).first(prefix), "out.dds"); },
                               "truncated prefix accepted");
        }
    auto thumbnail = vtf_fixture(2, 13);
    put(thumbnail, 57, 13);
    put(thumbnail, 61, 4, 1);
    put(thumbnail, 62, 4, 1);
    thumbnail.insert(thumbnail.begin() + 80, 8, 0xfe);
    expect_texture(export_vtf_dds(thumbnail, "a.dds").files[0].bytes[128] == 1, "classic thumbnail skip");
    auto odd = export_vtf_dds(vtf_fixture(3, 15, 7, 5, 3), "a.dds").files[0].bytes;
    expect_texture(odd.size() == 128 + 16 * 6 && View{odd}.u32(20) == 64, "non-power-of-two block rounding");
    auto small = export_vtf_dds(vtf_fixture(0, 13, 1, 1, 1), "a.dds").files[0].bytes;
    expect_texture(small.size() == 136 && View{small}.u32(108) == 0x1000 && View{small}.u32(8) == 0x81007,
                   "single sub-block mip");
    auto bgra = vtf_fixture(3, 13, 1, 1, 1);
    put(bgra, 52, 12);
    bgra.resize(92);
    bgra[88] = 10;
    bgra[89] = 20;
    bgra[90] = 30;
    bgra[91] = 40;
    const auto expanded = export_vtf_dds(bgra, "color.dds").files[0].bytes;
    expect_texture(expanded.size() == 152 && expanded[148] == 30 && expanded[149] == 20 && expanded[150] == 10 &&
                       expanded[151] == 40,
                   "authored VTF BGRA decoder and DX10 DDS export");
    auto base = vtf_fixture(3, 13);
    auto resource_gap = base;
    resource_gap.insert(resource_gap.begin() + 88, 23, 0);
    put(resource_gap, 12, 104);
    put(resource_gap, 68, 3);
    put(resource_gap, 84, 111);
    put(resource_gap, 88, 0x01);
    put(resource_gap, 92, static_cast<unsigned>(resource_gap.size()));
    put(resource_gap, 96, 0x02435243);
    put(resource_gap, 100, 0x12345678);
    resource_gap.insert(resource_gap.end(), 8, 0xee);
    expect_texture(export_vtf_dds(resource_gap, "a.dds").files[0].bytes == export_vtf_dds(base, "a.dds").files[0].bytes,
                   "resource dictionary offset, unrelated thumbnail and inline CRC");
    for (auto [at, value, count] : std::vector<std::array<unsigned, 3>>{{0, 0, 4},
                                                                        {4, 8, 4},
                                                                        {8, 6, 4},
                                                                        {12, 79, 4},
                                                                        {16, 0, 2},
                                                                        {24, 0, 2},
                                                                        {24, 2, 2},
                                                                        {20, 0x4000, 4},
                                                                        {63, 2, 2},
                                                                        {52, 99, 4},
                                                                        {56, 0, 1},
                                                                        {56, 5, 1},
                                                                        {68, 2, 4},
                                                                        {80, 0x2000030, 4},
                                                                        {80, 0x435841, 4},
                                                                        {84, 87, 4},
                                                                        {84, 0xffffffff, 4},
                                                                        {68, 0, 4}})
    {
        auto bad = base;
        put(bad, at, value, count);
        reject_texture([&] { export_vtf_dds(bad, "a.dds"); }, "invalid texture metadata accepted");
    }
    reject_texture([&] { export_vtf_dds(base, "../a.dds"); }, "unsafe output route accepted");
    reject_texture([&] { export_vtf_dds(base, "a.bin"); }, "non-DDS output route accepted");
    auto boundary = base;
    boundary.insert(boundary.begin() + 88, 8, 0);
    put(boundary, 12, 96);
    put(boundary, 68, 2);
    put(boundary, 84, 96);
    put(boundary, 88, 0x0044564b);
    put(boundary, 92, 104);
    reject_texture([&] { export_vtf_dds(boundary, "a.dds"); }, "mip data overlaps another resource");
    put(boundary, 88, 0x30);
    put(boundary, 92, 96);
    reject_texture([&] { export_vtf_dds(boundary, "a.dds"); }, "duplicate image resource accepted");
}
}
