#include "formats/datatable.hpp"
#include <bit>

namespace rsr
{
namespace
{
void put(Bytes &b, std::size_t at, std::uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i)
        b.at(at + i) = static_cast<std::uint8_t>(value >> (i * 8));
}
void text(Bytes &b, std::size_t at, std::string_view value)
{
    std::copy(value.begin(), value.end(), b.begin() + at);
    b.at(at + value.size()) = 0;
}
void check(bool ok, std::string_view why)
{
    if (!ok)
        throw Error("Datatable selftest: " + std::string(why));
}
template <class F> void rejects(F action, std::string_view why)
{
    bool failed = false;
    try
    {
        action();
    }
    catch (const Error &)
    {
        failed = true;
    }
    check(failed, why);
}
Package fixture(bool vector = false)
{
    Package p;
    p.format = "rpak";
    p.version = 8;
    p.storage = rsr::fixture_storage(1024, std::uint8_t(0));
    p.segments = {{0, 64}, {64, 112}, {176, 64}, {240, 784}};
    Asset a;
    a.guid = 0xabc;
    a.type = "dtbl";
    a.version = 1;
    a.header = {0, 40};
    p.assets.push_back(a);
    auto &b = rsr::fixture_bytes(p.storage);
    put(b, 0, vector ? 7 : 6);
    put(b, 4, 1);
    put(b, 8, 1);
    put(b, 16, 2);
    put(b, 32, vector ? 48 : 36);
    constexpr std::array<unsigned, 7> types{0, 1, 2, 4, 5, 6, 3}, offsets{0, 4, 8, 12, 20, 28, 36};
    for (unsigned c = 0; c < (vector ? 7u : 6u); ++c)
    {
        const auto at = 64 + c * 16;
        put(b, at, 3);
        put(b, at + 4, c * 16);
        put(b, at + 8, types[c]);
        put(b, at + 12, offsets[c]);
        text(b, 240 + c * 16, "c" + std::to_string(c));
    }
    put(b, 176, 7);
    put(b, 180, std::bit_cast<std::uint32_t>(std::int32_t(-2147483647 - 1)));
    put(b, 184, std::bit_cast<std::uint32_t>(0.25f));
    for (unsigned c = 0; c < 3; ++c)
    {
        put(b, 188 + c * 8, 3);
        put(b, 192 + c * 8, 128 + c * 32);
    }
    text(b, 368, "a,\"b\"\nnext");
    text(b, 400, "mdl/x.rmdl");
    text(b, 432, "");
    put(b, 212, std::bit_cast<std::uint32_t>(1.0f));
    put(b, 216, std::bit_cast<std::uint32_t>(-0.0f));
    put(b, 220, std::bit_cast<std::uint32_t>(-2.0f));
    return p;
}
}
void test_datatable()
{
    {
        auto q = fixture();
        q.version = 7;
        q.assets[0].version = 0;
        q.assets[0].header.size = 32;
        // DTBL0 stores stride at24 and adjacent byte-sized booleans.
        put(rsr::fixture_bytes(q.storage), 0, 2);
        put(rsr::fixture_bytes(q.storage), 24, 2);
        put(rsr::fixture_bytes(q.storage), 72, 0);
        put(rsr::fixture_bytes(q.storage), 76, 0);
        put(rsr::fixture_bytes(q.storage), 88, 0);
        put(rsr::fixture_bytes(q.storage), 92, 1);
        (rsr::fixture_bytes(q.storage))[176] = 0;
        (rsr::fixture_bytes(q.storage))[177] = 255;
        const auto legacy = read_datatable(q, q.assets[0]);
        check(legacy.row_stride == 2 && legacy.columns.size() == 2, "DTBL0 header32/stride24");
        check(!std::get<bool>(legacy.at(0, 0).value) && std::get<bool>(legacy.at(0, 1).value),
              "DTBL0 adjacent boolean bytes");
        check(legacy.at(0, 0).source.size == 1 && legacy.at(0, 1).words[0] == 255,
              "DTBL0 byte source/raw preservation");
        check(datatable_blocker(q, q.assets[0]).empty(), "DTBL0 export eligibility");
        put(rsr::fixture_bytes(q.storage), 92, 2);
        rejects([&] { read_datatable(q, q.assets[0]); }, "DTBL0 bool past row end accepted");
        q.version = 6;
        rejects([&] { read_datatable(q, q.assets[0]); }, "Unverified DTBL0 package version accepted");
    }
    auto p = fixture();
    auto &a = p.assets[0];
    const auto table = read_datatable(p, a);
    check(table.logical_name == "datatable/0xABC.rpak" && table.row_count == 1 && table.row_stride == 36,
          "logical name and dimensions");
    check(std::get<bool>(table.at(0, 0).value) && table.at(0, 0).words[0] == 7,
          "noncanonical bool retains original word");
    check(std::get<std::int32_t>(table.at(0, 1).value) == INT32_MIN && std::get<float>(table.at(0, 2).value) == 0.25f,
          "signed integer and float");
    check(table.columns[3].type == DataColumnType::string && table.columns[4].type == DataColumnType::asset &&
              table.columns[5].type == DataColumnType::asset_noprecache,
          "three string kinds retained");
    check(table.at(0, 4).source.offset == 196 && table.at(0, 4).words[0] == 3, "unaligned PagePtr provenance");
    const auto result = export_datatable(p, a);
    const std::string actual(result.files[0].bytes.begin(), result.files[0].bytes.end());
    check(result.files[0].path == "datatable/0xABC.csv", "CSV path");
    check(
        actual ==
            "\"c0\",\"c1\",\"c2\",\"c3\",\"c4\",\"c5\"\ntrue,-2147483648,0.25,\"a,\"\"b\"\"\nnext\",\"mdl/x.rmdl\",\"\"\n\"bool\",\"int\",\"float\",\"string\",\"asset\",\"asset_noprecache\"",
        "CSV escaping, LF, metadata and no trailing newline");
    rejects([&] { table.at(1, 0); }, "out-of-range row accepted");
    rejects([&] { table.at(0, 6); }, "out-of-range column accepted");
    p.storage.reset();
    check(std::get<std::string>(table.at(0, 3).value) == "a,\"b\"\nnext", "typed preview owns its values");
    {
        auto q = fixture(true);
        const auto t = read_datatable(q, q.assets[0]);
        const auto v = std::get<std::array<float, 3>>(t.at(0, 6).value);
        check(v[0] == 1 && v[1] == 0 && v[2] == -2 && t.at(0, 6).words[1] == 0x80000000,
              "vector axis/raw negative zero preservation");
        check(datatable_blocker(q, q.assets[0]).empty(), "native vector CSV should be eligible");
        auto csv = export_datatable(q, q.assets[0]);
        const std::string value(csv.files[0].bytes.begin(), csv.files[0].bytes.end());
        check(csv.files[0].path == "datatable/0xABC.csv" && value.find(",\"<1,-0,-2>\"\n") != std::string::npos,
              "Alpha exact quoted vector field/no spaces/negative zero");
        put(rsr::fixture_bytes(q.storage), 212, std::bit_cast<std::uint32_t>(1.23456789f));
        put(rsr::fixture_bytes(q.storage), 216, std::bit_cast<std::uint32_t>(10000000.f));
        put(rsr::fixture_bytes(q.storage), 220, std::bit_cast<std::uint32_t>(-0.0000001f));
        csv = export_datatable(q, q.assets[0]);
        const std::string precision(csv.files[0].bytes.begin(), csv.files[0].bytes.end());
        check(precision.find("\"<1.23457,1e+07,-1e-07>\"") != std::string::npos,
              "Alpha default ostream precision6 vector spelling");
        put(rsr::fixture_bytes(q.storage), 216, 0x7fc00001);
        rejects([&] { export_datatable(q, q.assets[0]); }, "nonfinite vector should remain explicit");
    }
    {
        auto q = fixture();
        put(rsr::fixture_bytes(q.storage), 4, 0);
        put(rsr::fixture_bytes(q.storage), 16, UINT32_MAX);
        put(rsr::fixture_bytes(q.storage), 20, UINT32_MAX);
        const auto t = read_datatable(q, q.assets[0]);
        check(t.cells.empty() && t.row_count == 0, "empty rows unnecessarily dereference row pointer");
        const auto out = export_datatable(q, q.assets[0]).files[0].bytes;
        check(std::count(out.begin(), out.end(), '\n') == 1, "zero-row table lacks header/metadata pair");
    }
    {
        auto q = fixture();
        put(rsr::fixture_bytes(q.storage), 24, 0x12345678);
        put(rsr::fixture_bytes(q.storage), 28, 0xabcdef01);
        put(rsr::fixture_bytes(q.storage), 36, 0x87654321);
        check(datatable_blocker(q, q.assets[0]).empty(), "Opaque native DTBL1 metadata is not an export blocker");
        const auto opaque = export_datatable(q, q.assets[0]);
        check(opaque.files[0].bytes == result.files[0].bytes, "Opaque metadata must not alter exact CSV cells");
    }
    for (auto [at, value] : std::vector<std::pair<unsigned, unsigned>>{{0, 65537},
                                                                       {4, UINT32_MAX},
                                                                       {8, 4},
                                                                       {12, 1},
                                                                       {16, 4},
                                                                       {20, 40},
                                                                       {72, 7},
                                                                       {76, 36},
                                                                       {64, 4},
                                                                       {68, 784},
                                                                       {188, 4}})
    {
        auto q = fixture();
        put(rsr::fixture_bytes(q.storage), at, value);
        check(!datatable_blocker(q, q.assets[0]).empty(), "malformed DTBL eligible");
        rejects([&] { read_datatable(q, q.assets[0]); }, "malformed header/column/cell accepted");
    }
    {
        auto q = fixture();
        put(rsr::fixture_bytes(q.storage), 184, 0x7fc00001);
        check(read_datatable(q, q.assets[0]).at(0, 2).words[0] == 0x7fc00001, "NaN payload discarded");
        rejects([&] { export_datatable(q, q.assets[0]); }, "unverified nonfinite CSV emitted");
    }
    {
        auto q = fixture();
        put(rsr::fixture_bytes(q.storage), 192, 780);
        std::fill(rsr::fixture_bytes(q.storage).begin() + 1020, rsr::fixture_bytes(q.storage).end(), std::uint8_t('x'));
        rejects([&] { read_datatable(q, q.assets[0]); }, "unterminated page-boundary string accepted");
    }
}
}
