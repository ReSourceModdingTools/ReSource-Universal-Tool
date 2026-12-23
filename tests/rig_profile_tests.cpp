#include "formats/animation_preview.hpp"
#include "formats/rig_profile.hpp"
#include "formats/model_metadata.hpp"
#include <bit>
#include <cstring>
namespace rsr
{
namespace
{
void put(Bytes &b, size_t at, uint64_t n, unsigned count = 4)
{
    for (unsigned i = 0; i < count; ++i)
        b.at(at + i) = uint8_t(n >> (8 * i));
}
void scalar(Bytes &b, size_t at, float f)
{
    put(b, at, std::bit_cast<uint32_t>(f));
}
void check(bool value, const char *why)
{
    if (!value)
        throw Error(why);
}
Package fixture(unsigned version)
{
    Package p;
    p.format = "rpak";
    p.storage = rsr::fixture_storage(2048);
    p.segments = {{0, 2048}};
    Asset rig;
    rig.type = "arig";
    rig.guid = 1;
    rig.version = version;
    rig.header = {0, 40};
    Asset model;
    model.type = "mdl_";
    model.index = 1;
    model.version = version == 5 ? 16 : version == 6 ? 17 : 19;
    p.assets = {rig, model};
    auto &b = rsr::fixture_bytes(p.storage);
    put(b, 4, 128);
    put(b, 12, 64);
    const char name[] = "animrig/test.rrig";
    std::copy(std::begin(name), std::end(name), b.begin() + 64);
    put(b, 18, 1, 2);
    put(b, 28, 112);
    put(b, 112, 0x123456, 8);
    const size_t s = 128;
    put(b, s + 116, 2, 2);
    put(b, s + 118, 256, 2);
    put(b, s + 120, 384, 2);
    for (unsigned i = 0; i < 2; ++i)
    {
        const size_t h = s + 256 + i * 12;
        put(b, h + 10, 320 + i * 8 - (256 + i * 12), 2);
        const char *n = i ? "child" : "root";
        std::copy(n, n + strlen(n) + 1, b.begin() + s + 320 + i * 8);
    }
    if (version < 7)
    {
        for (unsigned i = 0; i < 2; ++i)
        {
            const size_t d = s + 384 + i * 128;
            put(b, d + 116, i ? 0 : 65535, 2);
            scalar(b, d, 1);
            scalar(b, d + 20, 1);
            scalar(b, d + 40, 1);
            scalar(b, d + 64, float(i + 1));
            scalar(b, d + 88, 1);
            for (unsigned c = 0; c < 3; ++c)
                scalar(b, d + 104 + c * 4, 1);
        }
    }
    else
    {
        const size_t l = s + 700;
        put(b, s + 202, 700, 2);
        put(b, l, 2, 2);
        const unsigned fields[] = {2, 4, 6, 8, 10, 12, 14, 16}, offsets[] = {18, 26, 30, 54, 86, 110, 206, 238};
        for (unsigned j = 0; j < 8; ++j)
            put(b, l + fields[j], offsets[j], 2);
        for (unsigned i = 0; i < 2; ++i)
        {
            put(b, s + 384 + i * 16, i ? 0 : 65535, 2);
            scalar(b, l + 30 + i * 12, float(i + 1));
            scalar(b, l + 54 + i * 16 + 12, 1);
            for (unsigned c = 0; c < 3; ++c)
                scalar(b, l + 238 + i * 12 + c * 4, 1);
            scalar(b, l + 110 + i * 48, 1);
            scalar(b, l + 110 + i * 48 + 20, 1);
            scalar(b, l + 110 + i * 48 + 40, 1);
        }
    }
    return p;
}

}
void test_rig_profiles()
{
    for (unsigned version : {5u, 6u, 7u})
    {
        auto p = fixture(version);
        const auto before = *p.storage;
        const auto rig = preview_rig(p, p.assets[0]);
        check(rig.bones.size() == 2 && rig.bones[1].parent == 0 && rig.bones[0].name == "root" &&
                  rig.bones[1].world[3] == 3,
              "Compact native rig hierarchy/transform mismatch");
        const auto profile = inspect_native_rig_profile(p, p.assets[0]);
        check(profile.bones == 2 && profile.studio.offset == 128, "Compact skeleton source profile lost");
        check(model_animation_guids(p, p.assets[0]) == std::vector<uint64_t>{0x123456},
              "Unresolved compact sequence reference lost");
        check(profile.native_export_blocker.empty() && model_blocker(p, p.assets[0]).empty(),
              "Complete compact reference profile was rejected");
        const auto output = export_model(p, p.assets[0]);
        check(output.files[0].bytes == Bytes(before.begin() + profile.studio.offset,
                                             before.begin() + profile.studio.offset + profile.studio.size),
              "Proven compact native bytes changed");
        check(rsr::fixture_bytes(p.storage) == before, "Rig inspection modified source");
        auto incomplete = p;
        incomplete.storage = rsr::fixture_storage(p.storage->to_bytes());
        put(rsr::fixture_bytes(incomplete.storage), 128 + 134, 1, 2);
        check(!inspect_native_rig_profile(incomplete, incomplete.assets[0]).native_export_blocker.empty() &&
                  !model_blocker(incomplete, incomplete.assets[0]).empty(),
              "Unknown nonempty node graph was exported without proof");
        put(rsr::fixture_bytes(p.storage), 128 + 384 + (version < 7 ? 116 : 0), 0, 2);
        bool cycle = false;
        try
        {
            (void)preview_rig(p, p.assets[0]);
        }
        catch (const Error &)
        {
            cycle = true;
        }
        check(cycle, "Compact hierarchy cycle not rejected");
    }

    // Non-skeleton metadata lies beyond the bone extent and must all survive.
    for (unsigned version : {5u, 6u, 7u})
    {
        auto p = fixture(version);
        auto &b = rsr::fixture_bytes(p.storage);
        const size_t base = 128;
        auto text = [&](size_t at, const char *value) {
            std::copy(value, value + strlen(value) + 1, b.begin() + base + at);
        };
        put(b, base + 162, 1, 2);
        put(b, base + 164, 1100, 2);
        put(b, base + 1100, 20, 2);
        scalar(b, base + 1104, -1);
        scalar(b, base + 1108, 1);
        text(1120, "aim");
        put(b, base + 140, 1, 2);
        put(b, base + 142, 1140, 2);
        put(b, base + 1140, 14, 2);
        put(b, base + 1144, 3, 2);
        put(b, base + 1146, 30, 2);
        scalar(b, base + 1148, .866f);
        text(1154, "leg");
        for (unsigned j = 0; j < 3; ++j)
            put(b, base + 1170 + j * 16, j == 1 ? 1 : 0, 2);
        put(b, base + 54, 1, 1);
        put(b, base + 52, 1240, 2);
        put(b, base + 1240, 100, 2);
        put(b, base + 1242, 1, 2);
        put(b, base + 1244, 20, 2);
        put(b, base + 1260, 0, 2);
        put(b, base + 1262, 1, 2);
        for (unsigned c = 0; c < 3; ++c)
            scalar(b, base + 1260 + 16 + c * 4, 1);
        put(b, base + 1288, 40, 2);
        put(b, base + 1290, 60, 2);
        text(1300, "head");
        text(1320, "metal");
        text(1340, "body");
        put(b, base + 168, 1360, 2);
        text(1360, "test { foo bar }");
        const size_t data = base + 384;
        put(b, data + (version < 7 ? 125 : 9), 5, 1);
        put(b, data + (version < 7 ? 126 : 10), 1400 - 384, 2);
        put(b, base + 1400, 1, 1);
        for (unsigned j = 0; j < 30; ++j)
            scalar(b, base + 1404 + j * 4, float(j));
        put(b, base + 166, 1530, 2);
        text(1530, "metal");
        put(b, base + 210, 1, 2);
        put(b, base + 212, 1540, 2);
        put(b, base + 1540, 1);
        put(b, base + 200, 1560, 2);
        text(1560, "rig_source");
        const auto profile = inspect_native_rig_profile(p, p.assets[0]);
        check(profile.native_export_blocker.empty() && profile.studio.size >= 1571,
              "Complete metadata graph was truncated or guarded");
        const auto output = export_model(p, p.assets[0]);
        check(output.files[0].bytes == Bytes(b.begin() + 128, b.begin() + 128 + profile.studio.size),
              "Native metadata byte preservation failed");
        const auto metadata = model_metadata(p, p.assets[0]);
        check(metadata.pose_parameters.size() == 1 && metadata.pose_parameters[0].name == "aim" &&
                  metadata.ik_chains.size() == 1 && metadata.ik_chains[0].links.size() == 3 &&
                  metadata.hitbox_sets.size() == 1 && metadata.hitbox_sets[0].boxes[0].name == "head" &&
                  metadata.keyvalues == "test { foo bar }" && metadata.bones[0].jiggle.has_value(),
              "Decoded compact QC metadata differs from native fixture");
    }
    // A classic rig remains natively exportable with an unresolved declared GUID.
    // The path-only RSON cannot name it, but references JSON must retain identity.
    Package p;
    p.format = "rpak";
    p.storage = rsr::fixture_storage(1024);
    p.segments = {{0, 1024}};
    Asset a;
    a.type = "arig";
    a.version = 4;
    a.guid = 0xabc;
    a.header = {0, 40};
    p.assets = {a};
    auto &b = rsr::fixture_bytes(p.storage);
    put(b, 4, 256);
    put(b, 12, 64);
    const char name[] = "animrig/unresolved.rrig";
    std::copy(std::begin(name), std::end(name), b.begin() + 64);
    put(b, 20, 1);
    put(b, 28, 112);
    put(b, 112, 0x123456, 8);
    put(b, 256, 0x54534449);
    put(b, 260, 54);
    put(b, 336, 548);
    put(b, 420, 548);
    const auto before = b;
    const auto output = export_model(p, p.assets[0]);
    check(output.files.size() == 3, "Classic native rig output missing");
    const std::string metadata(output.files[2].bytes.begin(), output.files[2].bytes.end());
    check(metadata.find("0x0000000000123456") != std::string::npos, "Classic unresolved GUID was dropped");
    check(b == before, "Classic native export changed source");
}
}
