#include "formats/studio_model.hpp"
#include "foundation/core.hpp"
#include "formats/studio_model.hpp"
#include <chrono>
#include <fstream>
namespace rsr
{
ExportResult export_studio_model(const Package &, const Asset &);
std::string studio_model_blocker(const Package &, const Asset &);
namespace
{
void put(Bytes &b, std::size_t at, std::uint64_t value, unsigned n = 4)
{
    for (unsigned i = 0; i < n; ++i)
        b.at(at + i) = static_cast<std::uint8_t>(value >> (8 * i));
}
void name(Bytes &b, std::size_t at, std::string_view text)
{
    std::copy(text.begin(), text.end(), b.begin() + static_cast<std::ptrdiff_t>(at));
    b.at(at + text.size()) = 0;
}
void need(bool condition, const char *why)
{
    if (!condition)
        throw Error(std::string("Studio model selftest: ") + why);
}
Bytes geometry_fixture()
{
    Bytes b(429);
    put(b, 0, 0x47567430);
    put(b, 4, 1);
    put(b, 12, b.size());
    const std::uint64_t offsets[] = {224, 224, 296, 302, 338, 338, 386, 394, 394};
    const std::uint64_t counts[] = {0, 1, 3, 36, 0, 1, 1, 0, 1};
    for (unsigned i = 0; i < 9; ++i)
    {
        put(b, 16 + i * 16, offsets[i], 8);
        put(b, 24 + i * 16, counts[i], 8);
    }
    put(b, 224, 1, 8);
    put(b, 236, 12);
    put(b, 240, 3);
    put(b, 260, 3);
    put(b, 276, 1);
    put(b, 296, 0, 2);
    put(b, 298, 1, 2);
    put(b, 300, 2, 2);
    put(b, 388, 1, 2);
    b[420] = 0xd5;
    return b;
}
Package fixture(const fs::path &dir, const Bytes &vg)
{
    Package p;
    p.format = "rpak";
    p.version = 8;
    p.path = dir / "tiny.rpak";
    p.streaming_paths.push_back("paks/Win64/model.starpak");
    p.storage = rsr::fixture_storage(4096);
    p.segments.push_back({0, 4096});
    Asset a;
    a.type = "mdl_";
    a.version = 10;
    a.guid = 0xaaa;
    a.header = {16, 120};
    a.streaming_offset = 4096;
    a.dependencies = {0x111, 0x222, 0x333, 0x444};
    p.assets.push_back(a);
    Asset rig;
    rig.index = 1;
    rig.guid = 0x111;
    rig.type = "arig";
    rig.name = "animrig/example.rrig";
    p.assets.push_back(rig);
    rig.index = 2;
    rig.guid = 0x222;
    rig.type = "aseq";
    rig.name = "animseq/example.rseq";
    p.assets.push_back(rig);
    rig.index = 3;
    rig.guid = 0x333;
    rig.type = "matl";
    rig.name = "material/example_rgdp.rpak";
    p.assets.push_back(rig);
    auto &b = rsr::fixture_bytes(p.storage);
    put(b, 20, 256);
    put(b, 36, 1536);
    put(b, 52, 1664);
    put(b, 68, 1792);
    put(b, 76, 1600);
    put(b, 80, 1);
    put(b, 88, 4096);
    put(b, 116, 1);
    put(b, 124, 1608);
    name(b, 1536, "mdl/example.rmdl");
    put(b, 1600, 0x111, 8);
    put(b, 1608, 0x222, 8);
    const std::size_t s = 256;
    put(b, s, 0x54534449);
    put(b, s + 4, 54);
    put(b, s + 80, 1024);
    put(b, s + 160, 1);
    put(b, s + 164, 548);
    put(b, s + 548, 960 - 548);
    put(b, s + 552, UINT32_MAX);
    put(b, s + 476, 64);
    name(b, s + 960, "root");
    b[s + 1001] = 0xab;
    put(b, 1664, 20);
    put(b, 1668, 1);
    put(b, 1672, 1);
    put(b, 1680, 52);
    name(b, 1716, "{}\n");
    std::copy(vg.begin(), vg.end(), b.begin() + 1792);
    return p;
}
}
void test_studio_model()
{
    const auto dir = fs::temp_directory_path() /
                     ("rsr-studio-unit-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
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
    const auto file = dir / "model.starpak";
    const auto vg = geometry_fixture();
    Bytes stream(8216);
    put(stream, 0, 0x6b505253);
    put(stream, 4, 1);
    std::copy(vg.begin(), vg.end(), stream.begin() + 4096);
    put(stream, 8192, 4096, 8);
    put(stream, 8200, 4096, 8);
    put(stream, 8208, 1, 8);
    unsigned revision = 0;
    auto write = [&]() {
        std::ofstream out(file, std::ios::binary);
        out.write(reinterpret_cast<const char *>(stream.data()), static_cast<std::streamsize>(stream.size()));
        if (!out)
            throw Error("Cannot write studio unit companion");
        out.close();
        fs::last_write_time(file, fs::file_time_type::clock::now() + std::chrono::seconds(++revision));
    };
    write();
    auto p = fixture(dir, vg);
    need(studio_model_blocker(p, p.assets[0]).empty(), "native model profile eligibility");
    auto result = export_studio_model(p, p.assets[0]);
    need(result.files.size() == 6, "all native model products plus references");
    need(result.files[0].path == "mdl/example.rmdl" &&
             result.files[0].bytes ==
                 Bytes(rsr::fixture_bytes(p.storage).begin() + 256, rsr::fixture_bytes(p.storage).begin() + 1280),
         "complete RMDL including unknown declared bytes");
    need(result.files[1].path == "mdl/example.vg" && result.files[1].bytes == vg &&
             result.files[2].path == "mdl/example.vg_static" && result.files[2].bytes == vg,
         "exact logical streamed/resident VG without allocation padding");
    need(result.files[3].path == "mdl/example.phy" &&
             result.files[3].bytes ==
                 Bytes(rsr::fixture_bytes(p.storage).begin() + 1664, rsr::fixture_bytes(p.storage).begin() + 1728),
         "complete PHY retained");
    const std::string rson(result.files[4].bytes.begin(), result.files[4].bytes.end());
    need(rson == "rigs:\n[\n\tanimrig\\example.rrig\n]\nseqs:\n[\n\tanimseq\\example.rseq\n]\n",
         "complete ordered native relationships");
    const std::string manifest(result.files[5].bytes.begin(), result.files[5].bytes.end());
    need(manifest.find("resource-studio-model-references-v1") != std::string::npos &&
             manifest.find("0x0000000000000444\",\"resolved\":false") != std::string::npos &&
             manifest.find("\"dependency_assets_exported\":false") != std::string::npos,
         "GUID graph with external requirements and truthful dependency status");
    {
        auto legacyPhy = fixture(dir, vg);
        auto &b = rsr::fixture_bytes(legacyPhy.storage);
        std::fill(b.begin() + 1664, b.begin() + 1760, 0);
        put(b, 256 + 476, 96);
        put(b, 1664, 16);
        put(b, 1672, 1);
        put(b, 1680, 76);
        put(b, 1684, 0x59485056);
        put(b, 1688, 256, 2);
        need(studio_model_blocker(legacyPhy, legacyPhy.assets[0]).empty(), "bounded legacy VPHY native byte route");
        auto exported = export_studio_model(legacyPhy, legacyPhy.assets[0]);
        need(exported.files[3].bytes == Bytes(b.begin() + 1664, b.begin() + 1760),
             "legacy PHY bytes preserved exactly");
        put(b, 1680, UINT32_MAX);
        need(!studio_model_blocker(legacyPhy, legacyPhy.assets[0]).empty(), "legacy surface cannot leave declared PHY");
    }
    for (unsigned version : {9u, 11u, 12u})
    {
        auto admitted = fixture(dir, vg);
        admitted.assets[0].version = version;
        need(studio_model_blocker(admitted, admitted.assets[0]).empty(), "shared classic IDST54/VG1 native profile");
        need(export_studio_model(admitted, admitted.assets[0]).files[1].bytes == vg,
             "shared classic VG export stays exact");
    }
    // Compact native extents come from CPU descriptors and declared group sizes.
    {
        auto compact = fixture(dir, vg);
        auto &a = compact.assets[0];
        auto &b = rsr::fixture_bytes(compact.storage);
        a.version = 16;
        a.header.size = 96;
        a.data.offset = 200;
        std::fill(b.begin() + 16, b.begin() + 112, 0);
        std::fill(b.begin() + 256, b.begin() + 1280, 0);
        put(b, 20, 256);
        put(b, 28, 1536);
        put(b, 60, 4096);
        put(b, 212, 1024);
        put(b, 256 + 180, 120, 2);
        put(b, 256 + 182, 1, 2);
        put(b, 256 + 304, vg.size());
        put(b, 256 + 308, vg.size());
        auto compact_export = export_studio_model(compact, a);
        need(compact_export.files[0].bytes.size() == 1024 && compact_export.files[1].bytes == vg,
             "compact exact model CPU span and uncompressed VG group");
    }
    {
        auto owner = fixture(dir, vg);
        Package provider;
        provider.assets.assign(owner.assets.begin() + 1, owner.assets.end());
        owner.assets.resize(1);
        std::vector<Package> loaded{owner, provider};
        auto contextual = export_studio_model(loaded, loaded[0], loaded[0].assets[0]);
        const std::string refs(contextual.files[4].bytes.begin(), contextual.files[4].bytes.end());
        need(refs == std::string(result.files[4].bytes.begin(), result.files[4].bytes.end()),
             "loaded-package native relationship names preserved");
    }
    unsigned mutation = 0;
    auto rejects = [&](Package q) {
        ++mutation;
        if (studio_model_blocker(q, q.assets[0]).empty())
            throw Error("Studio model selftest: unexpected eligibility for mutation " + std::to_string(mutation));
        bool failed = false;
        try
        {
            (void)export_studio_model(q, q.assets[0]);
        }
        catch (const Error &)
        {
            failed = true;
        }
        need(failed, "malformed native model export");
    };
    auto alter = [&](std::size_t at, std::uint64_t value, unsigned n = 4) {
        auto q = fixture(dir, vg);
        put(rsr::fixture_bytes(q.storage), at, value, n);
        rejects(std::move(q));
    };
    alter(256, 0);
    alter(260, 55);
    alter(336, 547);
    alter(336, 4096);
    alter(416, UINT32_MAX);
    alter(808, 0);
    alter(36, 4096);
    alter(52, 0);
    {
        auto inferred = fixture(dir, vg);
        auto &bytes = rsr::fixture_bytes(inferred.storage);
        put(bytes, 256 + 476, 0);
        auto exported = export_studio_model(inferred, inferred.assets[0]);
        need(exported.files.at(3).bytes == Bytes(bytes.begin() + 1664, bytes.begin() + 1720),
             "size-free PHY ends at its property terminator");
        put(bytes, 1680, UINT32_MAX);
        rejects(std::move(inferred));
    }
    alter(1668, 0);
    alter(1680, 64);
    alter(88, 8192);
    alter(76, 4096);
    alter(80, UINT32_MAX);
    alter(116, UINT32_MAX);
    alter(1792, 0);
    auto q = fixture(dir, vg);
    q.assets[0].version = 8;
    rejects(std::move(q));
    q = fixture(dir, vg);
    q.assets[0].optional_streaming_offset = 4096;
    rejects(std::move(q));
    q = fixture(dir, vg);
    q.assets[0].streaming_offset = 4097;
    rejects(std::move(q));
    q = fixture(dir, vg);
    q.assets[0].data.offset = 200;
    rejects(std::move(q));
    q = fixture(dir, vg);
    q.assets[1].name.clear();
    {
        auto unresolved = export_studio_model(q, q.assets[0]);
        need(studio_model_blocker(q, q.assets[0]).empty() && !unresolved.warnings.empty(),
             "unresolved names preserve native data and GUID references");
    }
    q = fixture(dir, vg);
    name(rsr::fixture_bytes(q.storage), 1536, "../outside.rmdl");
    rejects(std::move(q));
    auto bad_stream = [&](std::size_t at, std::uint64_t value, unsigned n = 4) {
        auto original = stream;
        put(stream, at, value, n);
        write();
        rejects(fixture(dir, vg));
        stream = std::move(original);
        write();
    };
    bad_stream(4, 2);
    bad_stream(8208, UINT64_MAX, 8);
    bad_stream(8200, 8192, 8);
    bad_stream(4096, 0);
    bad_stream(4108, 224);
    bad_stream(4096 + 236, 0);
    bad_stream(4096 + 240, UINT32_MAX);
    bad_stream(4096 + 260, UINT32_MAX);
    bad_stream(4096 + 388, 2, 2);
    // S3 files can have zero global legacy-weight count and exact per-mesh references.
    auto legacy = vg;
    legacy.resize(477);
    put(legacy, 12, 477);
    put(legacy, 144, 442, 8);
    put(legacy, 224 + 44, 3);
    std::copy(legacy.begin(), legacy.end(), stream.begin() + 4096);
    write();
    auto legacyPackage = fixture(dir, legacy);
    need(studio_model_blocker(legacyPackage, legacyPackage.assets[0]).empty(),
         "per-mesh legacy weights remain valid with an unused zero global count");
    auto byteOffsets = vg;
    byteOffsets.resize(495);
    put(byteOffsets, 12, 495);
    put(byteOffsets, 144, 460, 8);
    put(byteOffsets, 224 + 40, 16);
    put(byteOffsets, 224 + 44, 3);
    std::copy(byteOffsets.begin(), byteOffsets.end(), stream.begin() + 4096);
    write();
    auto bytePackage = fixture(dir, byteOffsets);
    need(studio_model_blocker(bytePackage, bytePackage.assets[0]).empty(),
         "observed native byte-based legacy offset profile retained");
    put(stream, 4096 + 224 + 40, UINT32_MAX);
    write();
    rejects(bytePackage);
    // Referenced top-level views may overlap; independent explicit bounds are authoritative.
    auto overlap = vg;
    put(overlap, 88, 24, 8);
    std::copy(overlap.begin(), overlap.end(), stream.begin() + 4096);
    write();
    auto overlapPackage = fixture(dir, overlap);
    need(studio_model_blocker(overlapPackage, overlapPackage.assets[0]).empty(),
         "bounded overlapping VG views retained");
    std::copy(vg.begin(), vg.end(), stream.begin() + 4096);
    write();
    // Zero-count fields carry no referenced extent even when their offsets are unused sentinels.
    put(stream, 4096 + 264, UINT32_MAX);
    write();
    q = fixture(dir, vg);
    need(studio_model_blocker(q, q.assets[0]).empty(), "unused zero-count mesh range ignored");
    fs::remove(file);
    rejects(fixture(dir, vg));
}
}
