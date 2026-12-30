#include "formats/patch_document.hpp"
#include "foundation/guid.hpp"
#include "foundation/package_time.hpp"
#include <array>
#include <bit>
#include <chrono>
#include <fstream>

namespace rsr
{
namespace
{
void check(bool ok, std::string_view reason)
{
    if (!ok)
        throw Error("Patch document selftest: " + std::string(reason));
}
template <class F> void rejects(F action, std::string_view reason)
{
    bool failed = false;
    try
    {
        action();
    }
    catch (const std::exception &)
    {
        failed = true;
    }
    check(failed, reason);
}
void put(Bytes &b, std::size_t at, std::uint64_t value, unsigned n = 4)
{
    for (unsigned i = 0; i < n; ++i)
        b.at(at + i) = std::uint8_t(value >> (i * 8));
}
void text(Bytes &b, std::size_t at, std::string_view s)
{
    std::copy(s.begin(), s.end(), b.begin() + at);
    b.at(at + s.size()) = 0;
}
void real(Bytes &b, std::size_t at, float f)
{
    put(b, at, std::bit_cast<std::uint32_t>(f));
}
Bytes descriptor(std::uint64_t guid, std::uint32_t type, unsigned version, unsigned head, unsigned size)
{
    Bytes a(80, 0);
    put(a, 0, guid, 8);
    put(a, 16, 0);
    put(a, 20, head);
    put(a, 24, UINT32_MAX);
    put(a, 32, UINT64_MAX, 8);
    put(a, 40, UINT64_MAX, 8);
    put(a, 48, 1, 2);
    put(a, 50, 1, 2);
    put(a, 68, size);
    put(a, 72, version);
    put(a, 76, type);
    return a;
}
struct Fixture
{
    Bytes page = Bytes(2048, 0);
    std::vector<unsigned> pointers, guids, dependents;
    std::vector<Bytes> assets;
    void ptr(unsigned at, unsigned target)
    {
        put(page, at, 0);
        put(page, at + 4, target);
        pointers.push_back(at);
    }
    Bytes image(std::string_view stream = {}) const
    {
        const auto paths = stream.empty() ? 0 : stream.size() + 1;
        const std::size_t page_start =
            128 + paths + 16 + 12 + pointers.size() * 8 + assets.size() * 80 + guids.size() * 8 + dependents.size() * 4;
        Bytes b(page_start + page.size(), 0);
        put(b, 0, 0x6b615052);
        put(b, 4, 8, 2);
        put(b, 24, b.size(), 8);
        put(b, 48, b.size(), 8);
        put(b, 76, 1, 2);
        put(b, 78, 1, 2);
        put(b, 84, pointers.size());
        put(b, 88, assets.size());
        put(b, 92, guids.size());
        put(b, 96, dependents.size());
        put(b, 72, paths, 2);
        if (paths)
            text(b, 128, stream);
        const auto s = 128 + paths;
        put(b, s, 1);
        put(b, s + 4, 8);
        put(b, s + 8, page.size(), 8);
        put(b, s + 16, 0);
        put(b, s + 20, 8);
        put(b, s + 24, page.size());
        std::size_t at = s + 28;
        for (auto offset : pointers)
        {
            put(b, at, 0);
            put(b, at + 4, offset);
            at += 8;
        }
        for (const auto &a : assets)
        {
            std::copy(a.begin(), a.end(), b.begin() + at);
            at += 80;
        }
        for (auto offset : guids)
        {
            put(b, at, 0);
            put(b, at + 4, offset);
            at += 8;
        }
        for (auto index : dependents)
        {
            put(b, at, index);
            at += 4;
        }
        std::copy(page.begin(), page.end(), b.begin() + at);
        return b;
    }
};
Bytes literal_encoded(const Bytes &raw)
{
    // Independently authored one-literal-run fixture: fixed native framing,
    // 0b0101 literal17 selector, extension base1450/13bits. Not an encoder API.
    const auto total = raw.size(), literal = total - 128;
    check(literal >= 1467 && literal < 1467 + 8192, "literal fixture profile");
    const unsigned exponent = static_cast<unsigned>(std::bit_width(total) - 1);
    std::uint64_t bits = 0;
    unsigned used = 0;
    const auto append = [&](std::uint64_t value, unsigned n) {
        check(used + n <= 64, "literal fixture control capacity");
        bits |= value << used;
        used += n;
    };
    append(exponent, 6);
    append(total - (std::size_t(1) << exponent), exponent);
    append(22, 6);
    append(22, 6);
    append(0, 1);
    append(5, 4);
    append(0, 3);
    append(13, 4);
    append(literal - 1467, 13);
    Bytes encoded(total + 14, 0);
    std::copy_n(raw.begin(), 128, encoded.begin());
    put(encoded, 6, 0x100, 2);
    put(encoded, 24, encoded.size(), 8);
    put(encoded, 128, bits, 8);
    put(encoded, 139, encoded.size(), 3);
    std::copy(raw.begin() + 128, raw.end(), encoded.begin() + 142);
    return encoded;
}
Fixture datatable(bool alias = false)
{
    Fixture f;
    f.assets.push_back(descriptor(0x123, 0x6c627464, 1, 0, 40));
    put(f.page, 0, 5);
    put(f.page, 4, 1);
    f.ptr(8, 64);
    f.ptr(16, 192);
    put(f.page, 32, 32);
    const std::array<unsigned, 5> codes{0, 1, 2, 3, 4}, offsets{0, 4, 8, 12, 24};
    for (unsigned i = 0; i < 5; ++i)
    {
        f.ptr(64 + i * 16, 400 + i * 16);
        put(f.page, 64 + i * 16 + 8, codes[i]);
        put(f.page, 64 + i * 16 + 12, offsets[i]);
        text(f.page, 400 + i * 16, "col" + std::to_string(i));
    }
    put(f.page, 192, 7);
    put(f.page, 196, std::uint32_t(-7));
    real(f.page, 200, .25f);
    real(f.page, 204, 1);
    real(f.page, 208, 2);
    real(f.page, 212, 3);
    f.ptr(216, 600);
    text(f.page, 600, "hello");
    if (alias)
    {
        f.ptr(300, 600);
    }
    return f;
}
Fixture settings()
{
    Fixture f;
    const auto a = string_to_guid("material/a.rpak"), b = string_to_guid("material/b.rpak");
    f.assets = {descriptor(0x111, 0x746c7473, 0, 128, 72), descriptor(0x222, 0x73677473, 1, 0, 72),
                descriptor(a, 0x74736574, 1, 288, 8), descriptor(b, 0x74736574, 1, 296, 8)};
    put(f.page, 0, 0x111, 8);
    f.ptr(8, 512);
    f.ptr(16, 1000);
    put(f.page, 56, 128);
    text(f.page, 1000, "settings/test");
    f.ptr(128 + 8, 320);
    f.ptr(128 + 16, 328);
    put(f.page, 128 + 24, 1);
    put(f.page, 128 + 28, 1);
    f.ptr(128 + 56, 336);
    f.ptr(128 + 64, 208);
    put(f.page, 320, 9, 2);
    put(f.page, 322, 0, 2);
    put(f.page, 324, 0);
    put(f.page, 328, 0, 2);
    text(f.page, 336, "entries");
    f.ptr(208 + 8, 352);
    f.ptr(208 + 16, 376);
    put(f.page, 208 + 24, 3);
    put(f.page, 208 + 28, 3);
    put(f.page, 208 + 48, 32);
    f.ptr(208 + 56, 400);
    const std::array<unsigned, 3> types{6, 4, 0}, names{0, 10, 19}, offsets{0, 8, 20};
    for (unsigned i = 0; i < 3; ++i)
    {
        put(f.page, 352 + i * 8, types[i], 2);
        put(f.page, 354 + i * 8, names[i], 2);
        put(f.page, 356 + i * 8, offsets[i]);
        put(f.page, 376 + i * 4, i, 2);
    }
    text(f.page, 400, "reference");
    text(f.page, 410, "position");
    text(f.page, 419, "enabled");
    put(f.page, 512, 2);
    put(f.page, 516, 16);
    f.ptr(528, 900);
    f.ptr(560, 936);
    text(f.page, 900, "material/a.rpak");
    text(f.page, 936, "material/a.rpak");
    for (unsigned i = 0; i < 6; ++i)
        real(f.page, 536 + (i / 3) * 32 + (i % 3) * 4, float(i + 1));
    f.page[548] = 1;
    f.page[580] = 0;
    put(f.page, 600, a, 8);
    put(f.page, 608, a, 8);
    f.guids = {0, 600, 608};
    f.dependents = {1, 1};
    put(f.assets[0], 52, 0);
    put(f.assets[0], 60, 1);
    put(f.assets[1], 50, 3, 2);
    put(f.assets[1], 56, 0);
    put(f.assets[1], 64, 3, 2);
    put(f.assets[2], 52, 1);
    put(f.assets[2], 60, 1);
    return f;
}
struct Temp
{
    fs::path base, path;
    Temp()
    {
        base = fs::weakly_canonical(fs::temp_directory_path());
        const auto token = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
        path = base / ("rsr-patch-tests-" + token);
        check(path.parent_path() == base && fs::create_directory(path), "exclusive test directory");
    }
    ~Temp()
    {
        std::error_code ec;
        if (path.parent_path() == base && path.filename().wstring().starts_with(L"rsr-patch-tests-"))
            fs::remove_all(path, ec);
    }
};
void write(const fs::path &p, const Bytes &b)
{
    std::ofstream s(p, std::ios::binary);
    s.write(reinterpret_cast<const char *>(b.data()), static_cast<std::streamsize>(b.size()));
    s.flush();
    check(bool(s), "fixture file write");
}
std::size_t field(const PatchDocument &d, std::string_view name)
{
    for (std::size_t i = 0; i < d.fields().size(); ++i)
        if (d.fields()[i].name == name)
            return i;
    throw Error("Missing patch fixture field " + std::string(name));
}
}
void test_patch_document()
{
    Temp temp;
    const auto source = temp.path / "test.rpak";
    const auto original = datatable().image();
    write(source, original);
    PatchDocument d;
    d.open(source);
    check(d.fields().size() == 7 && d.notes().empty(), "DTBL scalar/vector/text enumeration");
    check(d.field_indices(0x123).size() == 7 && d.field_indices(0xffff).empty(), "per-asset field index");
    for (auto i : d.field_indices(0x123))
        check(d.fields().at(i).asset_guid == 0x123, "field index belongs to another asset");
    const auto boolean = field(d, "row[0]/col0"), integer = field(d, "row[0]/col1"), value = field(d, "row[0]/col2"),
               string = field(d, "row[0]/col4");
    check(d.fields()[boolean].text == "true" && d.fields()[string].growable, "bool32/growth capabilities");
    for (std::size_t i = 0; i < d.fields().size(); ++i)
    {
        const auto text = d.fields()[i].text;
        check(d.stage(i, text), "unchanged draft rejected");
    }
    check(d.change_count() == 0, "unchanged logical bool normalized original word");
    auto copy = d.save_copy(temp.path / "no-op");
    check(read_file(copy) == original && read_file(source) == original, "no-op byte preservation");
    const auto stable_fields = d.fields().data();
    check(d.stage(integer, "42") && d.change_count() == 1 && d.fields().data() == stable_fields,
          "valid integer stage or stable field model");
    check(!d.stage(integer, "2147483648") && d.has_invalid_drafts() && d.change_count() == 1,
          "invalid draft replaced last valid mutation");
    rejects([&] { d.save_copy(temp.path / "invalid"); }, "invalid draft saved");
    check(!fs::exists(temp.path / "invalid"), "invalid save created output directory");
    d.reset(integer);
    check(!d.has_invalid_drafts() && !d.change_count(), "reset draft/edit");
    check(!d.stage(value, "nan") && !d.stage(value, "1x"), "invalid float admitted");
    d.reset(value);
    check(d.stage(boolean, "false") && d.stage(integer, "-2147483648") && d.stage(field(d, "row[0]/col3.y"), "-2.5") &&
              d.stage(string, "hi"),
          "typed edits rejected");
    copy = d.save_copy(temp.path / "fixed");
    // A changed copy is newer than its source, or the game could keep using the source. The rest is compared exactly.
    const auto dated = [&](Bytes golden) {
        const auto edited = read_file(copy);
        check(package_time(edited) > package_time(golden), "edited package is not newer than its source");
        std::copy_n(edited.begin() + package_time_offset, 8, golden.begin() + package_time_offset);
        return golden;
    };
    auto expected = original;
    const auto page = expected.size() - 2048;
    put(expected, page + 192, 0);
    put(expected, page + 196, 0x80000000);
    real(expected, page + 208, -2.5f);
    std::fill(expected.begin() + page + 600, expected.begin() + page + 606, std::uint8_t(0));
    text(expected, page + 600, "hi");
    check(read_file(copy) == dated(expected) && read_file(source) == original,
          "fixed golden changed bytes outside selected fields");
    PatchDocument reopened;
    reopened.open(copy);
    check(reopened.fields()[integer].text == "-2147483648", "fixed edit readback");
    d.open(source);
    check(d.stage(string, "a string larger than the original allocation"), "owned string growth rejected");
    copy = d.save_copy(temp.path / "growth");
    reopened.open(copy);
    check(reopened.fields()[string].text == "a string larger than the original allocation" &&
              View{read_file(copy)}.u16(78) == 2,
          "grown new page/readback");
    check(read_file(source) == original, "growth altered source");
    auto bad = original;
    put(bad, 80, 1, 2);
    write(temp.path / "chain.rpak", bad);
    rejects([&] { d.open(temp.path / "chain.rpak"); }, "patch chain admitted as standalone");
    check(d.source() == fs::weakly_canonical(source) && d.change_count() == 1,
          "failed open discarded current document");
    d.open(source);
    check(d.stage(integer, "3"), "source-change draft");
    bad = original;
    bad.back() ^= 1;
    write(source, bad);
    rejects([&] { d.save_copy(temp.path / "changed-source"); }, "changed original source saved");
    write(source, original);
    d.open(source);
    check(d.stage(integer, "9"), "overwrite draft");
    const auto backup = d.overwrite_original();
    check(read_file(backup) == original, "backup differs from original");
    reopened.open(source);
    check(reopened.fields()[integer].text == "9", "explicit synthetic overwrite missing");
    write(source, original);
    write(temp.path / "alias.rpak", datatable(true).image());
    reopened.open(temp.path / "alias.rpak");
    check(reopened.fields().size() == 6 && !reopened.notes().empty(), "shared string target exposed as editable");
    {
        auto f = datatable();
        f.assets.push_back(descriptor(0x555, 0x74736574, 1, 193, 8));
        write(temp.path / "header-alias.rpak", f.image());
        reopened.open(temp.path / "header-alias.rpak");
        check(reopened.fields().empty(), "indexed header start inside value buffer escaped ownership guard");
        f = datatable();
        auto a = descriptor(0x555, 0x74736574, 1, 1000, 8);
        put(a, 24, 0);
        put(a, 28, 192);
        f.assets.push_back(a);
        write(temp.path / "cpu-alias.rpak", f.image());
        reopened.open(temp.path / "cpu-alias.rpak");
        check(reopened.fields().empty(), "indexed foreign CPU descriptor escaped ownership guard");
    }
    const auto settings_path = temp.path / "settings.rpak";
    const auto settings_original = settings().image();
    write(settings_path, settings_original);
    d.open(settings_path);
    check(d.fields().size() == 10, "dynamic generic settings layout/vector enumeration");
    const auto ref = field(d, "entries[0]/reference");
    check(d.fields()[ref].kind == PatchKind::asset_reference &&
              d.fields()[ref].reference_guid == string_to_guid("material/a.rpak"),
          "asset reference identity not typed");
    check(!d.stage(ref, "") && d.has_invalid_drafts(), "active precache reference cleared");
    d.reset(ref);
    check(d.stage(ref, "material/b.rpak"), "dynamic asset reference stage");
    copy = d.save_copy(temp.path / "asset-reference");
    reopened.open(copy);
    check(reopened.fields()[ref].text == "material/b.rpak" &&
              reopened.fields()[ref].reference_guid == string_to_guid("material/b.rpak"),
          "asset reference path/GUID readback diverged");
    auto output = read_file(copy);
    View view{output};
    check(view.u32(96) == 3, "reverse dependency graph was not rebuilt");
    const auto asset_table = 156 + view.u32(84) * 8;
    check(view.u16(asset_table + 80 + 50) == 4 && view.u32(asset_table + 3 * 80 + 60) == 1,
          "local dependency count/new reverse owner not updated");
    check(read_file(settings_path) == settings_original, "asset-reference save changed original");
    d.open(settings_path);
    check(d.stage(ref, "material/long_external_reference.rpak"), "grown external asset reference rejected");
    copy = d.save_copy(temp.path / "grown-reference");
    reopened.open(copy);
    check(reopened.fields()[ref].reference_guid == string_to_guid("material/long_external_reference.rpak"),
          "grown asset ref path/GUID disagree");
    auto invalid = settings();
    put(invalid.page, 600, 0xdeadbeef, 8);
    write(temp.path / "unmatched.rpak", invalid.image());
    reopened.open(temp.path / "unmatched.rpak");
    check(reopened.fields().size() == 9 && !reopened.notes().empty(), "unmatched registered GUID exposed");
    invalid = settings();
    invalid.guids = {0, 1500, 1508};
    std::copy_n(invalid.page.begin() + 600, 16, invalid.page.begin() + 1500);
    invalid.assets.push_back(descriptor(0x555, 0x74736574, 1, 1496, 8));
    write(temp.path / "guid-header-alias.rpak", invalid.image());
    reopened.open(temp.path / "guid-header-alias.rpak");
    check(reopened.fields().size() == 8, "indexed overlapping header escaped GUID ownership guard");
    const auto encoded = literal_encoded(original);
    const auto encoded_path = temp.path / "encoded.rpak";
    write(encoded_path, encoded);
    d.open(encoded_path);
    copy = d.save_copy(temp.path / "encoded-noop");
    check(read_file(copy) == encoded, "encoded no-op did not preserve original storage bytes");
    check(d.stage(integer, "4"), "decoded field not editable");
    copy = d.save_copy(temp.path / "encoded-edit");
    expected = original;
    put(expected, expected.size() - 2048 + 196, 4);
    check(read_file(copy) == dated(expected) && read_file(encoded_path) == encoded,
          "changed encoded output did not normalize to exact raw golden");
    Fixture wrap;
    wrap.assets.push_back(descriptor(0x333, 0x70617277, 7, 0, 40));
    put(wrap.assets[0], 32, 4096, 8);
    wrap.ptr(0, 256);
    text(wrap.page, 256, "scripts/test.nut");
    put(wrap.page, 20, 7);
    put(wrap.page, 24, 5);
    put(wrap.page, 28, 16, 2);
    put(wrap.page, 34, 17, 2);
    const auto wrap_path = temp.path / "wrap.rpak", stream_path = temp.path / "test.starpak";
    const auto wrap_image = wrap.image("test.starpak");
    write(wrap_path, wrap_image);
    Bytes stream(8216, 0);
    put(stream, 0, 0x6b505253);
    put(stream, 4, 1);
    stream[4096] = 0x12;
    stream[4097] = 0x34;
    text(stream, 4098, "abc\n");
    put(stream, 8192, 4096, 8);
    put(stream, 8200, 4096, 8);
    put(stream, 8208, 1, 8);
    write(stream_path, stream);
    d.open(wrap_path);
    check(d.fields().size() == 1 && d.fields()[0].kind == PatchKind::script && d.fields()[0].streamed &&
              d.fields()[0].growable,
          "stored streamed wrapper admission");
    check(d.stage(0, "x"), "fixed streamed script draft");
    rejects([&] { d.overwrite_original(); }, "shared stream source overwrite permitted");
    copy = d.save_copy(temp.path / "stream-fixed");
    check(read_file(copy) == dated(wrap_image), "fixed stream edit changed RPak image");
    auto expected_stream = stream;
    expected_stream[4098] = 'x';
    std::fill(expected_stream.begin() + 4099, expected_stream.begin() + 4102, std::uint8_t(' '));
    check(read_file(copy.parent_path() / "test.starpak") == expected_stream,
          "fixed stream changed bytes outside source allocation");
    d.open(wrap_path);
    check(d.stage(0, "long new vscript content"), "owned streamed growth rejected");
    copy = d.save_copy(temp.path / "stream-growth");
    reopened.open(copy);
    check(reopened.fields()[0].text == "long new vscript content", "grown stream readback");
    const auto grown = read_file(copy.parent_path() / "test.starpak");
    check(grown.size() > stream.size() && std::equal(stream.begin(), stream.end(), grown.begin()),
          "stream growth altered original prefix/footer");
    check(read_file(stream_path) == stream && read_file(wrap_path) == wrap_image,
          "stream edits changed original sources");
}
}
