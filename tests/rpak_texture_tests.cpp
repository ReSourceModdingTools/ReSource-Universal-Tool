#include "foundation/core.hpp"
#include "formats/file_stat_cache.hpp"
#include <chrono>
#include <fstream>
#include <array>
namespace rsr
{
namespace
{
void set(Bytes &b, std::size_t at, std::uint64_t value, unsigned n = 4)
{
    for (unsigned i = 0; i < n; ++i)
        b.at(at + i) = static_cast<std::uint8_t>(value >> (8 * i));
}
void ensure(bool condition, const char *why)
{
    if (!condition)
        throw Error(std::string("RPAK texture test: ") + why);
}
Package fixture()
{
    Package p;
    p.format = "rpak";
    p.version = 8;
    p.storage = rsr::fixture_storage(512);
    p.segments.push_back({0, 512});
    Asset a;
    a.type = "txtr";
    a.guid = 0xabc;
    a.version = 8;
    a.header = {16, 56};
    a.data = {128, 0};
    p.assets.push_back(a);
    auto &b = rsr::fixture_bytes(p.storage);
    set(b, 16, 0xabc, 8);
    set(b, 32, 4, 2);
    set(b, 34, 4, 2);
    set(b, 38, 1, 2);
    set(b, 40, 48);
    set(b, 46, 1, 1);
    set(b, 49, 3, 1);
    for (unsigned i = 0; i < 48; ++i)
        b[128 + i] = static_cast<std::uint8_t>(1 + i / 16);
    return p;
}
}
void test_rpak_texture()
{
    auto p = fixture();
    ensure(rpak_texture_blocker(p, p.assets[0]).empty(), "inline fixture eligibility");
    auto result = export_rpak_texture(p, p.assets[0]);
    ensure(result.files.size() == 1 && result.files[0].path == "texture/0x0000000000000abc.dds", "canonical output");
    auto &d = result.files[0].bytes;
    View v{d};
    ensure(d.size() == 172 && v.u32(0) == 0x20534444 && v.u32(128) == 72 && v.u32(132) == 3 && v.u32(140) == 1,
           "DX10 DDS header");
    for (unsigned i = 0; i < 24; ++i)
        ensure(d[148 + i] == 3 - i / 8, "mip reversal and allocation padding removal");
    // Format expectations independently observed in original Alpha DDS data.
    for (const auto &spec : std::vector<std::array<unsigned, 4>>{{0, 71, 48, 24},
                                                                 {6, 80, 48, 24},
                                                                 {8, 83, 48, 48},
                                                                 {12, 98, 48, 48},
                                                                 {13, 99, 48, 48},
                                                                 {31, 28, 96, 84},
                                                                 {32, 29, 96, 84},
                                                                 {44, 49, 64, 42},
                                                                 {53, 61, 48, 21}})
    {
        auto q = fixture();
        set(rsr::fixture_bytes(q.storage), 38, spec[0], 2);
        set(rsr::fixture_bytes(q.storage), 40, spec[2]);
        auto bytes = export_rpak_texture(q, q.assets[0]).files[0].bytes;
        ensure(View{bytes}.u32(128) == spec[1] && bytes.size() == 148 + spec[3], "observed format and DDS extent");
    }
    auto legacy = fixture();
    set(rsr::fixture_bytes(legacy.storage), 46, 0, 1);
    ensure(export_rpak_texture(legacy, legacy.assets[0]).files[0].bytes == d,
           "verified legacy zero-array single2D profile");
    auto rejects = [&](Package q) {
        ensure(!rpak_texture_blocker(q, q.assets[0]).empty(), "invalid eligibility admitted");
        bool failed = false;
        try
        {
            (void)export_rpak_texture(q, q.assets[0]);
        }
        catch (const Error &)
        {
            failed = true;
        }
        ensure(failed, "invalid export admitted");
    };
    for (auto [at, value] : std::vector<std::pair<std::size_t, unsigned>>{
             {16, 0}, {32, 0}, {36, 2}, {38, 65535}, {40, 47}, {47, 6}, {49, 4}})
    {
        auto q = fixture();
        set(rsr::fixture_bytes(q.storage), at, value,
            at == 46 || at == 47 || at == 49 ? 1
            : at == 16 || at == 40           ? 4
                                             : 2);
        rejects(std::move(q));
    }
    auto array = fixture();
    set(rsr::fixture_bytes(array.storage), 46, 2, 1);
    set(rsr::fixture_bytes(array.storage), 40, 96);
    for (unsigned allocation = 0; allocation < 6; ++allocation)
        for (unsigned j = 0; j < 16; ++j)
            (rsr::fixture_bytes(array.storage))[128 + allocation * 16 + j] = uint8_t(allocation + 1);
    auto arraydds = export_rpak_texture(array, array.assets[0]).files[0].bytes;
    ensure(View{arraydds}.u32(140) == 2 && arraydds.size() == 196, "array DDS extent");
    constexpr unsigned expectedAllocations[] = {5, 3, 1, 6, 4, 2};
    for (unsigned i = 0; i < 48; ++i)
        ensure(arraydds[148 + i] == expectedAllocations[i / 8],
               "slice-major descending DDS mips from mip-major ascending allocations");
    auto cube = fixture();
    set(rsr::fixture_bytes(cube.storage), 38, 10, 2);
    set(rsr::fixture_bytes(cube.storage), 40, 288);
    set(rsr::fixture_bytes(cube.storage), 46, 6, 1);
    set(rsr::fixture_bytes(cube.storage), 47, 2, 1);
    for (unsigned i = 0; i < 288; ++i)
        (rsr::fixture_bytes(cube.storage))[128 + i] = static_cast<uint8_t>(i / 16 + 1);
    auto cubedds = export_rpak_texture(cube, cube.assets[0]).files[0].bytes;
    View cv{cubedds};
    ensure(cv.u32(128) == 95 && cv.u32(132) == 3 && cv.u32(136) == 4 && cv.u32(140) == 1 && cv.u32(112) == 0xfe00 &&
               cubedds.size() == 436,
           "native cube DDS metadata");
    for (unsigned face = 0; face < 6; ++face)
        for (unsigned mip = 0; mip < 3; ++mip)
            ensure(cubedds[148 + (face * 3 + mip) * 16] == 13 + face - mip * 6, "cube mip/face byte order");
    auto volume = fixture();
    set(rsr::fixture_bytes(volume.storage), 32, 2, 2);
    set(rsr::fixture_bytes(volume.storage), 34, 2, 2);
    set(rsr::fixture_bytes(volume.storage), 36, 2, 2);
    set(rsr::fixture_bytes(volume.storage), 38, 31, 2);
    set(rsr::fixture_bytes(volume.storage), 49, 2, 1);
    std::fill(rsr::fixture_bytes(volume.storage).begin() + 128, rsr::fixture_bytes(volume.storage).begin() + 176,
              uint8_t{0});
    (rsr::fixture_bytes(volume.storage))[130] = (rsr::fixture_bytes(volume.storage))[131] = 255;
    for (unsigned i = 0; i < 4; ++i)
    {
        (rsr::fixture_bytes(volume.storage))[144 + i * 4] = (rsr::fixture_bytes(volume.storage))[147 + i * 4] = 255;
        (rsr::fixture_bytes(volume.storage))[161 + i * 4] = (rsr::fixture_bytes(volume.storage))[163 + i * 4] = 255;
    }
    auto volumedds = export_rpak_texture(volume, volume.assets[0]).files[0].bytes;
    View vv{volumedds};
    ensure(vv.u32(24) == 2 && vv.u32(132) == 4 && vv.u32(112) == 0x200000 && volumedds.size() == 184,
           "native volume DDS metadata");
    ensure(volumedds[148] == 255 && volumedds[149] == 0 && volumedds[164] == 0 && volumedds[165] == 255 &&
               volumedds[182] == 255,
           "volume mip/z-slice byte order");

    // Distinct later native layouts: GUID moved to asset table; all field
    // positions below follow v9/v10 declarations, not a relabeled v8 header.
    auto later = [](const Package &source, unsigned version) {
        Package out = source;
        out.storage = rsr::fixture_storage(source.storage->to_bytes());
        auto &b = rsr::fixture_bytes(out.storage);
        const auto old = b;
        const auto h = out.assets[0].header.offset;
        std::fill(b.begin() + h, b.begin() + h + 56, uint8_t{0});
        auto v = View{old};
        out.assets[0].version = version;
        set(b, h + 8, v.u16(h + 22), 2);
        set(b, h + 10, v.u16(h + 16), 2);
        set(b, h + 12, v.u16(h + 18), 2);
        set(b, h + 14, v.u16(h + 20), 2);
        set(b, h + 16, v.u8(h + 30), 1);
        set(b, h + 17, v.u8(h + 31), 1);
        set(b, h + 20, v.u32(h + 24));
        set(b, h + 24, v.u8(h + 33), 1);
        set(b, h + 25, v.u8(h + 34), 1);
        set(b, h + 26, v.u8(h + 29), 1);
        return out;
    };
    for (unsigned version : {9u, 10u})
        for (const Package *source : {&p, &array, &cube, &volume})
        {
            auto native = later(*source, version);
            ensure(rpak_texture_blocker(native, native.assets[0]).empty(), "later exact native profile admitted");
            ensure(export_rpak_texture(native, native.assets[0]).files[0].bytes ==
                       export_rpak_texture(*source, source->assets[0]).files[0].bytes,
                   "later resident mips/array/cube/volume preserve expected DDS");
        }
    for (unsigned version : {9u, 10u})
    {
        auto native = later(p, version);
        set(rsr::fixture_bytes(native.storage), native.assets[0].header.offset + 18, 8, 1);
        ensure(!rpak_texture_blocker(native, native.assets[0]).empty(),
               "later console swizzle must not be mistaken for PC");
    }
    {
        auto native = later(p, 10);
        set(rsr::fixture_bytes(native.storage), native.assets[0].header.offset + 28, 1, 1);
        ensure(!rpak_texture_blocker(native, native.assets[0]).empty(),
               "unknown extra mip namespace must remain guarded");
    }
    auto q = fixture();
    q.assets[0].data.offset = 500;
    rejects(std::move(q));
    q = fixture();
    q.assets[0].version = 9;
    rejects(std::move(q));
    const auto dir =
        fs::temp_directory_path() /
        ("rsr-texture-unit-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directory(dir);
    struct Cleanup
    {
        fs::path path;
        ~Cleanup()
        {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
    } cleanup{dir};
    const auto stream = dir / "tiny.starpak";
    Bytes file(8216);
    set(file, 0, 0x6b505253);
    set(file, 4, 1);
    for (unsigned i = 0; i < 16; ++i)
        file[4096 + i] = 3;
    set(file, 8192, 4096, 8);
    set(file, 8200, 4096, 8);
    set(file, 8208, 1, 8);
    auto write = [&]() {
        std::ofstream out(stream, std::ios::binary);
        out.write(reinterpret_cast<const char *>(file.data()), static_cast<std::streamsize>(file.size()));
        if (!out)
            throw Error("Cannot write texture unit STARPAK");
        out.close();
        fs::last_write_time(stream, fs::file_time_type::clock::now() + std::chrono::seconds(1));
    };
    write();
    q = fixture();
    q.path = dir / "tiny.rpak";
    q.streaming_paths.push_back("paks/Win64/tiny.starpak");
    q.assets[0].streaming_offset = 4096;
    set(rsr::fixture_bytes(q.storage), 49, 2, 1);
    set(rsr::fixture_bytes(q.storage), 50, 1, 1);
    auto streamed = export_rpak_texture(q, q.assets[0]);
    ensure(streamed.files[0].bytes == d, "authenticated streamed mip assembly");
    {
        CompanionReadScope reads;
        ensure(export_rpak_texture(q, q.assets[0]).files[0].bytes == d, "cached STARPAK differs from ordinary read");
    }
    auto optional = q;
    optional.optional_streaming_paths = optional.streaming_paths;
    optional.streaming_paths.clear();
    optional.assets[0].optional_streaming_offset = 4096;
    optional.assets[0].streaming_offset = UINT64_MAX;
    set(rsr::fixture_bytes(optional.storage), 45, 1, 1);
    set(rsr::fixture_bytes(optional.storage), 50, 0, 1);
    ensure(export_rpak_texture(optional, optional.assets[0]).files[0].bytes == d, "optional STARPAK mip assembly");
    // A game without its optional STARPAK still has the smaller mips, and says what is not in the file.
    optional.optional_streaming_paths = {"paks/Win64/absent.opt.starpak"};
    ensure(rpak_texture_blocker(optional, optional.assets[0]).empty(), "an absent optional STARPAK blocks no texture");
    const auto smaller = export_rpak_texture(optional, optional.assets[0]);
    const auto &small = smaller.files[0].bytes;
    const View whole{d}, part{small};
    ensure(part.u32(16) == std::max(1u, whole.u32(16) / 2) && part.u32(12) == std::max(1u, whole.u32(12) / 2) &&
               part.u32(28) == whole.u32(28) - 1 && std::equal(small.begin() + 148, small.end(), d.end() - std::ptrdiff_t(small.size() - 148), d.end()),
           "without its optional STARPAK a texture starts at the next mip");
    ensure(smaller.warnings.size() == 1, "the export says that larger sizes are absent");
    {
        CompanionReadScope reads;
        const auto before = companion_probe_count();
        for (int i = 0; i < 100; ++i)
            ensure(rpak_texture_blocker(optional, optional.assets[0]).empty(), "an absent optional STARPAK blocks no texture of a batch");
        ensure(companion_probe_count() == before + 1, "a batch asks the disk once per STARPAK whether it is there, not once per texture");
    }
    optional.streaming_paths = {"paks/Win64/absent.starpak"};
    optional.assets[0].streaming_offset = 4096;
    set(rsr::fixture_bytes(optional.storage), 45, 0, 1);
    set(rsr::fixture_bytes(optional.storage), 50, 1, 1);
    rejects(optional);
    // Restore separate fixture storage after checking optional routing.
    q = fixture();
    q.path = dir / "tiny.rpak";
    q.streaming_paths.push_back("paks/Win64/tiny.starpak");
    q.assets[0].streaming_offset = 4096;
    set(rsr::fixture_bytes(q.storage), 49, 2, 1);
    set(rsr::fixture_bytes(q.storage), 50, 1, 1);

    for (unsigned version : {9u, 10u})
    {
        auto native = later(q, version);
        set(rsr::fixture_bytes(native.storage), 128, 1, 1);
        set(rsr::fixture_bytes(native.storage), 40, 1, 1);
        set(rsr::fixture_bytes(native.storage), 41, 2, 1); // native resident=1, regular=2
        std::fill(file.begin() + 4096, file.begin() + 4112, uint8_t{3});
        std::fill(file.begin() + 4112, file.begin() + 4128, uint8_t{2});
        write();
        ensure(export_rpak_texture(native, native.assets[0]).files[0].bytes == d,
               "later stream mips large-to-small, resident mips small-to-large");
        auto opt = native;
        opt.storage = rsr::fixture_storage(native.storage->to_bytes());
        opt.optional_streaming_paths = opt.streaming_paths;
        opt.streaming_paths.clear();
        opt.assets[0].optional_streaming_offset = 4096;
        opt.assets[0].streaming_offset = UINT64_MAX;
        set(rsr::fixture_bytes(opt.storage), 41, 0, 1);
        set(rsr::fixture_bytes(opt.storage), 42, 2, 1);
        ensure(export_rpak_texture(opt, opt.assets[0]).files[0].bytes == d,
               "later optional namespace retains distinct descending allocation order");
    }
    std::fill(file.begin() + 4096, file.begin() + 4112, uint8_t{3});
    write();
    auto bad = q;
    bad.assets[0].streaming_offset = 4097;
    rejects(std::move(bad));
    bad = q;
    bad.streaming_paths.push_back("other.starpak");
    ensure(export_rpak_texture(bad, bad.assets[0]).files[0].bytes == d,
           "extra stream namespace preserves selected handle");
    bad = q;
    bad.assets[0].streaming_offset = 8192;
    rejects(std::move(bad));

    // Native pc_all STARPAK footer entries can cover multiple texture handles.
    // Authenticate the containing interval without requiring its end to equal
    // the texture allocation's padded end, and read only this texture's bytes.
    file.resize(12312);
    set(file, 8192, 0);
    std::fill(file.begin() + 8192, file.begin() + 8208, uint8_t{4});
    set(file, 12288, 4096, 8);
    set(file, 12296, 8192, 8);
    set(file, 12304, 1, 8);
    write();
    ensure(export_rpak_texture(q, q.assets[0]).files[0].bytes == d,
           "coalesced footer region retains first texture allocation");
    auto interior = q;
    interior.assets[0].streaming_offset = 8192;
    auto interiorExpected = d;
    std::fill(interiorExpected.begin() + 148, interiorExpected.begin() + 156, uint8_t{4});
    ensure(export_rpak_texture(interior, interior.assets[0]).files[0].bytes == interiorExpected,
           "interior logical handle resolves within authenticated coalesced stream region");
    auto outside = q;
    outside.assets[0].streaming_offset = 12288;
    rejects(outside);

    // One native8192-byte streamed mip spans two contiguous footer regions.
    auto spanning = q;
    spanning.storage = rsr::fixture_storage(4096);
    std::copy(q.storage->begin(), q.storage->end(), rsr::fixture_bytes(spanning.storage).begin());
    spanning.segments = {{0, 4096}};
    set(rsr::fixture_bytes(spanning.storage), 32, 128, 2);
    set(rsr::fixture_bytes(spanning.storage), 34, 128, 2);
    set(rsr::fixture_bytes(spanning.storage), 38, 0, 2);
    set(rsr::fixture_bytes(spanning.storage), 40, 10240);
    set(rsr::fixture_bytes(spanning.storage), 49, 1, 1);
    set(rsr::fixture_bytes(spanning.storage), 50, 1, 1);
    std::fill(rsr::fixture_bytes(spanning.storage).begin() + 128, rsr::fixture_bytes(spanning.storage).begin() + 2176,
              uint8_t{2});
    file.assign(12328, 0);
    set(file, 0, 0x6b505253);
    set(file, 4, 1);
    std::fill(file.begin() + 4096, file.begin() + 8192, uint8_t{3});
    std::fill(file.begin() + 8192, file.begin() + 12288, uint8_t{4});
    set(file, 12288, 4096, 8);
    set(file, 12296, 4096, 8);
    set(file, 12304, 8192, 8);
    set(file, 12312, 4096, 8);
    set(file, 12320, 2, 8);
    write();
    const auto spanningDds = export_rpak_texture(spanning, spanning.assets[0]).files[0].bytes;
    ensure(spanningDds.size() == 10388 &&
               std::all_of(spanningDds.begin() + 148, spanningDds.begin() + 4244, [](uint8_t b) { return b == 3; }) &&
               std::all_of(spanningDds.begin() + 4244, spanningDds.begin() + 8340, [](uint8_t b) { return b == 4; }) &&
               std::all_of(spanningDds.begin() + 8340, spanningDds.end(), [](uint8_t b) { return b == 2; }),
           "logical mip bytes cross contiguous authenticated intervals unchanged");
    file.assign(16424, 0);
    set(file, 0, 0x6b505253);
    set(file, 4, 1);
    set(file, 16384, 4096, 8);
    set(file, 16392, 4096, 8);
    set(file, 16400, 12288, 8);
    set(file, 16408, 4096, 8);
    set(file, 16416, 2, 8);
    write();
    rejects(spanning); // a physical gap must never become file-length-only admission
    file.assign(8216, 0);
    set(file, 0, 0x6b505253);
    set(file, 4, 1);
    std::fill(file.begin() + 4096, file.begin() + 4112, uint8_t{3});
    set(file, 8192, 4096, 8);
    set(file, 8200, 4096, 8);
    set(file, 8208, 1, 8);
    write();

    set(file, 4, 2);
    write();
    rejects(q);
    set(file, 4, 1);
    set(file, 8200, 4097, 8);
    write();
    rejects(q);
    set(file, 8200, 4096, 8);
    set(file, 8208, UINT64_MAX, 8);
    write();
    rejects(q);
    fs::remove(stream);
    rejects(q);
}
}
