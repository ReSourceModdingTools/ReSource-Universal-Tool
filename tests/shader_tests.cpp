#include "foundation/core.hpp"
#include "formats/contextual_export.hpp"
#include "formats/shader.hpp"
namespace rsr
{
ExportResult export_shader(const Package &, const Asset &);
std::string shader_blocker(const Package &, const Asset &);
namespace
{
void word(Bytes &b, std::size_t at, std::uint64_t value, unsigned n = 4)
{
    for (unsigned i = 0; i < n; ++i)
        b.at(at + i) = static_cast<std::uint8_t>(value >> (8 * i));
}
void need(bool value, const char *why)
{
    if (!value)
        throw Error(std::string("Shader selftest: ") + why);
}
void synthetic_container(Bytes &b, std::size_t at, unsigned stage)
{
    word(b, at, 0x43425844);
    word(b, at + 20, 1);
    word(b, at + 24, 52);
    word(b, at + 28, 1);
    word(b, at + 32, 36);
    word(b, at + 36, 0x58454853);
    word(b, at + 40, 8);
    word(b, at + 44, (stage << 16) | 0x50);
    word(b, at + 48, 2);
}
Package fixture()
{
    Package p;
    p.format = "rpak";
    p.version = 8;
    p.storage = rsr::fixture_storage(4096);
    p.segments.push_back({0, 4096});
    auto &b = rsr::fixture_bytes(p.storage);
    Asset ps;
    ps.index = 0;
    ps.guid = 0x111;
    ps.type = "shdr";
    ps.version = 12;
    ps.header = {16, 32};
    ps.data = {256, 0};
    p.assets.push_back(ps);
    Asset vs = ps;
    vs.index = 1;
    vs.guid = 0x222;
    vs.header = {48, 32};
    vs.data = {320, 0};
    p.assets.push_back(vs);
    Asset set;
    set.index = 2;
    set.guid = 0x333;
    set.type = "shds";
    set.version = 11;
    set.header = {80, 64};
    p.assets.push_back(set);
    word(b, 25, 1, 1);
    word(b, 44, 192);
    word(b, 56, 1, 1);
    word(b, 57, 1, 1);
    word(b, 76, 224);
    for (unsigned i = 0; i < 32; ++i)
        b[192 + i] = static_cast<std::uint8_t>(i);
    for (unsigned i = 0; i < 16; ++i)
        b[224 + i] = static_cast<std::uint8_t>(i + 64);
    word(b, 260, 512);
    word(b, 264, 52);
    word(b, 324, 640);
    word(b, 328, 52);
    word(b, 332, 52);
    word(b, 340, 640);
    word(b, 104, 2, 2);
    word(b, 106, 3, 2);
    word(b, 108, 4, 2);
    word(b, 110, 5, 1);
    word(b, 111, 6, 1);
    word(b, 128, 0x222, 8);
    word(b, 136, 0x111, 8);
    synthetic_container(b, 512, 0);
    synthetic_container(b, 576, 0);
    synthetic_container(b, 640, 1);
    synthetic_container(b, 768, 1);
    return p;
}
}
void test_shader()
{
    auto p = fixture();
    auto ps = export_shader(p, p.assets[0]).files[0], vs = export_shader(p, p.assets[1]).files[0];
    View v{ps.bytes};
    need(ps.path == "shader/0x0000000000000111.msw" && ps.bytes.size() == 97, "single output identity/size");
    need(v.u32(0) == 0x0357534d && v.u8(4) == 0 && v.u64(12) == 1 && v.u8(20) == 0, "MSW v3 prefix");
    need(v.u32(21) == 52 && v.u32(25) == 24, "entry size/relative offset");
    need(std::equal(ps.bytes.begin() + 29, ps.bytes.begin() + 45, rsr::fixture_bytes(p.storage).begin() + 192),
         "128-bit input bindings preserved");
    need(std::equal(ps.bytes.begin() + 45, ps.bytes.end(), rsr::fixture_bytes(p.storage).begin() + 512),
         "complete DXBC preserved");
    auto packed = export_shader(p, p.assets[2]).files[0];
    View pv{packed.bytes};
    need(packed.path == "shaderset/0x0000000000000333.msw" && packed.bytes.size() == 221,
         "packed output identity/size");
    need(pv.u8(4) == 1 && pv.u64(5) == 0x111 && pv.u64(13) == 0x222 && pv.u32(29) == 37 && pv.u32(33) == 129,
         "packed stage identities and offsets");
    need(pv.u16(21) == 2 && pv.u16(23) == 1 && pv.u16(25) == 4 && pv.u8(27) == 5 && pv.u8(28) == 6,
         "normalized pixel/vertex/sampler/resource counts");
    need(std::equal(ps.bytes.begin() + 5, ps.bytes.end(), packed.bytes.begin() + 37) &&
             std::equal(vs.bytes.begin() + 5, vs.bytes.end(), packed.bytes.begin() + 129),
         "both complete stage bodies embedded");
    auto multiple = fixture();
    word(rsr::fixture_bytes(multiple.storage), 25, 2, 1);
    auto out = export_shader(multiple, multiple.assets[0]).files[0].bytes;
    need(out.size() == 121 && View{out}.u32(45) == UINT32_MAX && View{out}.u32(49) == UINT32_MAX,
         "missing permutation marker");
    word(rsr::fixture_bytes(multiple.storage), 276, 576);
    word(rsr::fixture_bytes(multiple.storage), 280, 52);
    out = export_shader(multiple, multiple.assets[0]).files[0].bytes;
    need(out.size() == 173 && View{out}.u32(25) == 48 && View{out}.u32(49) == 76, "offsets relative to each entry");
    word(rsr::fixture_bytes(multiple.storage), 272, 0, 8);
    word(rsr::fixture_bytes(multiple.storage), 280, UINT32_MAX);
    out = export_shader(multiple, multiple.assets[0]).files[0].bytes;
    need(View{out}.u32(45) == 0 && View{out}.u32(49) == 0, "native reference zero");
    auto ref = fixture();
    word(rsr::fixture_bytes(ref.storage), 25, 3, 1);
    word(rsr::fixture_bytes(ref.storage), 276, 576);
    word(rsr::fixture_bytes(ref.storage), 280, 52);
    word(rsr::fixture_bytes(ref.storage), 296, UINT32_MAX - 1);
    out = export_shader(ref, ref.assets[0]).files[0].bytes;
    need(View{out}.u32(69) == 1 && View{out}.u32(73) == 0, "native reference one");
    auto rejects = [&](Package q, std::size_t index = 0) {
        need(!shader_blocker(q, q.assets[index]).empty(), "malformed shader eligibility");
        bool rejected = false;
        try
        {
            (void)export_shader(q, q.assets[index]);
        }
        catch (const Error &)
        {
            rejected = true;
        }
        need(rejected, "malformed shader export");
    };
    auto alter = [&](std::size_t at, std::uint64_t value, unsigned n = 4) {
        auto q = fixture();
        word(rsr::fixture_bytes(q.storage), at, value, n);
        rejects(std::move(q));
    };
    alter(25, 128, 1);
    alter(24, 6, 1);
    alter(24, 255, 1);
    alter(44, 4090);
    alter(264, UINT32_MAX - 8);
    alter(264, 4096);
    // RePak's S3 MSW null pixel stage has no bytecode from which to infer
    // a stage. Preserve its exact empty descriptor, but never admit executable
    // unknown-stage buffers or bind the sentinel as a vertex shader.
    auto null_pixel = fixture();
    word(rsr::fixture_bytes(null_pixel.storage), 24, 255, 1);
    word(rsr::fixture_bytes(null_pixel.storage), 264, 0);
    const auto null_body = export_shader(null_pixel, null_pixel.assets.front()).files.front().bytes;
    need(null_body.size() == 45 && View{null_body}.u32(21) == UINT32_MAX, "S3 null pixel descriptor was not preserved");
    need(export_shader(null_pixel, null_pixel.assets.back()).files.front().bytes.size() == 169,
         "depth-only set null pixel stage rejected");
    need(shader_preview_json(null_pixel, null_pixel.assets.front()).find("null (no bytecode)") != std::string::npos,
         "null shader preview stage label missing");
    word(rsr::fixture_bytes(null_pixel.storage), 128, 0x111, 8);
    word(rsr::fixture_bytes(null_pixel.storage), 136, 0x222, 8);
    rejects(null_pixel, 2);
    auto q = fixture();
    q.assets[0].version = 15;
    rejects(std::move(q));
    q = fixture();
    word(rsr::fixture_bytes(q.storage), 340, 768);
    word(rsr::fixture_bytes(q.storage), 772, 1);
    need(shader_blocker(q, q.assets[1]).empty(), "distinct valid vertex layout is independent from exported bytecode");
    q = fixture();
    q.assets.erase(q.assets.begin());
    need(!shader_blocker(q, q.assets.back()).empty(), "missing packed stage dependency");
    q = fixture();
    word(rsr::fixture_bytes(q.storage), 25, 3, 1);
    word(rsr::fixture_bytes(q.storage), 280, UINT32_MAX - 2);
    word(rsr::fixture_bytes(q.storage), 296, UINT32_MAX - 1);
    rejects(std::move(q));
    for (unsigned version : {8u, 12u, 13u, 14u, 15u, 16u, 17u, 19u, 21u})
    {
        auto q = fixture();
        auto &a = q.assets[0];
        a.version = version;
        a.header = {1024, version == 8 || version == 12    ? 32u
                          : version == 13                  ? 40u
                          : version >= 15 && version <= 17 ? 56u
                                                           : 48u};
        word(rsr::fixture_bytes(q.storage), 1033, 1, 1);
        if (version == 8)
            word(rsr::fixture_bytes(q.storage), 1036, 1);
        word(rsr::fixture_bytes(q.storage), 1024 + (version >= 15 && version <= 17 ? 36 : 28), 192);
        auto bytes = export_shader(q, a).files.front().bytes;
        need(bytes.size() == 97 &&
                 std::equal(bytes.end() - 52, bytes.end(), rsr::fixture_bytes(q.storage).begin() + 512),
             "CPU-backed SHDR version bytecode profile");
        a.data.offset = 0;
        need(!shader_blocker(q, a).empty(), "CPU-less alias is not exportable");
    }
    for (auto [version, size] :
         {std::pair{8u, 88u}, {11u, 64u}, {12u, 80u}, {13u, 80u}, {13u, 112u}, {14u, 64u}, {15u, 80u}})
    {
        auto q = fixture();
        auto &a = q.assets[2];
        a.version = version;
        a.header = {1200, size};
        unsigned stage = version == 8 ? 72 : version == 11 || version == 14 ? 48 : size == 112 ? 96 : 64;
        unsigned counts = version == 14 ? 16 : 24;
        word(rsr::fixture_bytes(q.storage), 1200 + stage, 0x222, 8);
        word(rsr::fixture_bytes(q.storage), 1208 + stage, 0x111, 8);
        word(rsr::fixture_bytes(q.storage), 1200 + counts, 1, 2);
        word(rsr::fixture_bytes(q.storage), 1202 + counts, 3, 2);
        word(rsr::fixture_bytes(q.storage), 1204 + counts, 2, 2);
        word(rsr::fixture_bytes(q.storage), 1206 + counts, 4, version == 8 ? 2 : 1);
        word(rsr::fixture_bytes(q.storage), 1200 + counts + (version == 8 ? 8 : 7), 5, version == 8 ? 2 : 1);
        auto bytes = export_shader(q, a).files.front().bytes;
        View v{bytes};
        need(v.u64(5) == 0x111 && v.u64(13) == 0x222, "SHDS version GUIDs");
        if (version == 15)
            need(bytes.size() == 37 && v.u32(29) == 0 &&
                     shader_preview_json(q, a).find("\"resourceCountsKnown\":false") != std::string::npos,
                 "Alpha GUID-only SHDS15 export");
        else
            need(bytes.size() == 221 && v.u16(21) == (version == 8 ? 3 : 1) && v.u16(23) == (version == 8 ? 1 : 2),
                 "SHDS native resource normalization");
    }
}
void test_shader_context()
{
    auto owner = fixture();
    owner.assets = {owner.assets[2]};
    owner.assets[0].index = 0;
    auto stages = fixture();
    stages.assets.resize(2);
    std::vector<Package> loaded{owner, stages};
    need(!shader_blocker(loaded.front(), loaded.front().assets.front()).empty(),
         "owning-package-only export unexpectedly resolved remote stages");
    auto out = export_shader(loaded, loaded.front(), loaded.front().assets.front());
    need(out.files.front().bytes.size() == 221 && View{out.files.front().bytes}.u32(29) == 37,
         "loaded-package shader stages were not packed");
    need(
        shader_preview_json(loaded, loaded.front(), loaded.front().assets.front()).find("\"packedExportReady\":true") !=
            std::string::npos,
        "contextual shader property eligibility differs");
    refresh_shader_eligibility(loaded);
    need(loaded.front().assets.front().native_export && loaded.front().assets.front().blocker.empty(),
         "contextual shader manifest eligibility not refreshed");
    loaded.push_back(stages);
    loaded.back().storage = rsr::fixture_storage(stages.storage->to_bytes());
    need(shader_blocker(loaded, loaded.front(), loaded.front().assets.front()).empty(),
         "identical repeated loaded shader GUID was rejected");
    rsr::fixture_bytes(loaded.back().storage).at(516) ^= 1;
    need(!shader_blocker(loaded, loaded.front(), loaded.front().assets.front()).empty(),
         "conflicting loaded shader GUID was silently selected");
    // A list keeps no package contents: what it says must be what the loaded packages say.
    const auto same_when_released = [](std::vector<Package> set, const char *what) {
        for (auto &package : set) // the state a package is opened in: each shader checked on its own
            for (auto &asset : package.assets)
            {
                asset.blocker = shader_blocker(package, asset);
                asset.native_export = asset.blocker.empty();
            }
        auto kept = set;
        refresh_contextual_eligibility(kept);
        std::vector<ReleasedPackage> released;
        for (auto &package : set)
        {
            released.push_back(release_contents(package));
            need(package.storage->empty(), "a listed package kept its contents");
        }
        refresh_released_eligibility(set, released, [](const fs::path &) -> Package {
            throw Error("shader listing read a package twice");
        });
        for (std::size_t p = 0; p < set.size(); ++p)
            for (std::size_t i = 0; i < set[p].assets.size(); ++i)
                need(set[p].assets[i].native_export == kept[p].assets[i].native_export &&
                         set[p].assets[i].blocker == kept[p].assets[i].blocker,
                     what);
    };
    {
        auto first = owner, second = stages, third = stages, wrong = stages;
        first.path = "a.rpak", second.path = "b.rpak", third.path = "c.rpak", wrong.path = "d.rpak";
        third.storage = rsr::fixture_storage(stages.storage->to_bytes());
        std::swap(wrong.assets[0].guid, wrong.assets[1].guid);
        same_when_released({first}, "released: absent stages differ");
        same_when_released({first, second}, "released: remote stages differ");
        same_when_released({first, second, third}, "released: identical stages differ");
        rsr::fixture_bytes(third.storage).at(516) ^= 1;
        same_when_released({first, second, third}, "released: stage variants differ");
        third.path = second.path;
        same_when_released({first, second, third}, "released: conflicting stages differ");
        same_when_released({first, wrong}, "released: wrong stage types differ");
        same_when_released({fixture(), second}, "released: local stages differ");
    }
    auto local = stages.assets.front();
    local.index = 1;
    loaded.front().assets.push_back(local);
    need(shader_blocker(loaded, loaded.front(), loaded.front().assets.front()).empty(),
         "owning-package stage did not take explicit precedence");
    auto q = fixture();
    word(rsr::fixture_bytes(q.storage), 25, 2, 1);
    word(rsr::fixture_bytes(q.storage), 256, 0, 8);
    word(rsr::fixture_bytes(q.storage), 264, UINT32_MAX - 1);
    auto empty_ref = export_shader(q, q.assets.front()).files.front().bytes;
    need(empty_ref.size() == 69 && View{empty_ref}.u32(21) == 1 && View{empty_ref}.u32(25) == 0 &&
             View{empty_ref}.u32(45) == UINT32_MAX,
         "Alpha reference-to-empty slot was not preserved");
    q = fixture();
    word(rsr::fixture_bytes(q.storage), 264, 0);
    auto empty = export_shader(q, q.assets.front()).files.front().bytes;
    need(empty.size() == 45 && View{empty}.u32(21) == UINT32_MAX, "Alpha all-empty CPU permutation table was rejected");
    q.assets.front().data.offset = 0;
    need(!shader_blocker(q, q.assets.front()).empty(), "CPU-less alias was falsely decoded");
}
void test_shader_native_framing()
{
    {
        auto p = fixture();
        auto &b = rsr::fixture_bytes(p.storage);
        word(b, 0, 0x6b615052);
        word(b, 4, 8, 2);
        word(b, 72, 0, 2);
        word(b, 74, 0, 2);
        word(b, 76, 0, 2);
        word(b, 78, 1, 2);
        word(b, 84, 1);
        word(b, 140, 0);
        word(b, 144, 256);
        word(b, 256, 0, 8);
        auto bytes = export_shader(p, p.assets.front()).files.front().bytes;
        need(bytes.size() == 97 && std::equal(bytes.end() - 52, bytes.end(), b.begin()),
             "registered page0/offset0 pointer was treated as NULL");
        word(b, 264, 4097);
        need(!shader_blocker(p, p.assets.front()).empty(), "registered page0 pointer bypassed true page range bounds");
    }
    {
        auto p = fixture();
        word(rsr::fixture_bytes(p.storage), 256, 0, 8);
        auto bytes = export_shader(p, p.assets.front()).files.front().bytes;
        need(bytes.size() == 45 && View{bytes}.u32(21) == UINT32_MAX,
             "positive-length native null buffer was not serialized as empty slot");
        word(rsr::fixture_bytes(p.storage), 256, UINT32_MAX);
        need(shader_blocker(p, p.assets.front()).empty(), "native absent-page shader sentinel was dereferenced");
    }
    auto q = fixture();
    word(rsr::fixture_bytes(q.storage), 25, 0, 1);
    q.assets.front().data.offset = 0;
    word(rsr::fixture_bytes(q.storage), 40, UINT64_MAX, 8);
    const auto empty = export_shader(q, q.assets.front()).files.front().bytes;
    need(empty.size() == 21 && View{empty}.u64(12) == 0, "native count-zero shader was treated as missing CPU alias");
    need(shader_preview_json(q, q.assets.front()).find("zero permutations") != std::string::npos,
         "empty native MSW executable status absent");
    const auto packed = export_shader(q, q.assets.back()).files.front().bytes;
    need(packed.size() == 145 && View{packed}.u32(29) == 37 && View{packed}.u32(33) == 53,
         "native empty stage did not remain embedded as empty MSW body");
    q = fixture();
    word(rsr::fixture_bytes(q.storage), 264, 12);
    auto opaque = export_shader(q, q.assets.front()).files.front().bytes;
    need(opaque.size() == 57 &&
             std::equal(opaque.end() - 12, opaque.end(), rsr::fixture_bytes(q.storage).begin() + 512),
         "bounded opaque native shader buffer was not preserved");
    need(shader_preview_json(q, q.assets.front()).find("\"nativeBytesPreserved\":true") != std::string::npos,
         "opaque payload diagnostic missing");
    q = fixture();
    word(rsr::fixture_bytes(q.storage), 548, 0x4e475349);
    auto signature = export_shader(q, q.assets.front()).files.front().bytes;
    need(signature.size() == 97 && View{signature}.u32(81) == 0x4e475349,
         "signature-only DXBC was required to contain executable program");
    q = fixture();
    word(rsr::fixture_bytes(q.storage), 332, UINT32_MAX);
    word(rsr::fixture_bytes(q.storage), 336, UINT64_MAX, 8);
    need(shader_blocker(q, q.assets[1]).empty(), "MSW export validated unrelated auxiliary vertex-layout fields");
}
}
