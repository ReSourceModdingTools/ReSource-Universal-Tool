#include "formats/model_metadata.hpp"
#include "formats/studio_model.hpp"
#include <bit>
#include <cstring>
namespace rsr
{
namespace
{
void put(Bytes &b, size_t at, uint64_t value, unsigned n = 4)
{
    for (unsigned i = 0; i < n; ++i)
        b.at(at + i) = uint8_t(value >> (i * 8));
}
void scalar(Bytes &b, size_t at, float value)
{
    put(b, at, std::bit_cast<uint32_t>(value));
}
void text(Bytes &b, size_t at, const char *value)
{
    std::copy(value, value + strlen(value) + 1, b.begin() + at);
}
void require(bool ok, const char *why)
{
    if (!ok)
        throw Error(std::string("Intermediate metadata test: ") + why);
}
}
void test_intermediate_model_metadata()
{
    struct Layout
    {
        unsigned header, version, asset_header, ik, pose, locks, mass, includes, illum;
    };
    const Layout layouts[] = {
        {520, 12, 104, 272, 288, 308, 316, 324, 416}, {524, 12, 104, 272, 288, 308, 316, 324, 420},
        {532, 12, 104, 272, 288, 308, 316, 324, 420}, {536, 12, 104, 272, 288, 308, 316, 324, 420},
        {532, 13, 128, 272, 288, 308, 316, 324, 420}, {544, 14, 128, 280, 296, 316, 324, 332, 428},
        {544, 15, 128, 280, 296, 316, 324, 332, 428}, {548, 10, 120, 292, 308, 328, 336, 344, 400}};
    for (const auto &l : layouts)
    {
        Bytes studio(2048);
        put(studio, 0, 0x54534449);
        put(studio, 4, 54);
        text(studio, 16, "metadata_fixture");
        put(studio, 80, studio.size());
        if (l.version == 12 && l.asset_header == 104)
            put(studio, l.header == 520 ? 404 : 408, l.header);
        put(studio, 160, 1);
        put(studio, 164, 560);
        const unsigned stride = l.header == 548 ? 184 : 180;
        (void)stride;
        put(studio, 560, 1040);
        put(studio, 560 + 148, 8);
        put(studio, 560 + 152, 5);
        put(studio, 560 + 156, 640);
        put(studio, 560 + 164, 890);
        put(studio, 560 + 168, 1);
        text(studio, 1600, "root");
        text(studio, 1450, "metal");
        put(studio, 1200, 1, 1);
        for (unsigned j = 0; j < 30; ++j)
            scalar(studio, 1204 + j * 4, float(j));
        put(studio, l.ik, 1);
        put(studio, l.ik + 4, 760);
        put(studio, 760, 740);
        put(studio, 768, 3);
        put(studio, 772, 40);
        scalar(studio, 776, .866f);
        text(studio, 1500, "leg");
        put(studio, l.pose, 1);
        put(studio, l.pose + 4, 880);
        put(studio, 880, 640);
        scalar(studio, 888, -1);
        scalar(studio, 892, 1);
        scalar(studio, 896, 360);
        text(studio, 1520, "aim");
        put(studio, l.pose + 8, 1460);
        text(studio, 1460, "concrete");
        put(studio, l.pose + 12, 1540);
        text(studio, 1540, "key { val 1 }");
        put(studio, l.pose + 16, 14);
        put(studio, l.locks, 1);
        put(studio, l.locks + 4, 1080);
        scalar(studio, 1084, .5f);
        scalar(studio, 1088, .75f);
        put(studio, 1092, 2);
        scalar(studio, l.mass, 12.5f);
        put(studio, l.mass + 4, 1);
        put(studio, l.includes, 1);
        put(studio, l.includes + 4, 1020);
        put(studio, 1024, 520); // include path at 1020+520=1540
        // Keep include string separate from keyvalues.
        put(studio, 1024, 660);
        text(studio, 1680, "models/include.mdl");
        put(studio, l.illum, 1);
        put(studio, 176, 1);
        put(studio, 180, 920);
        put(studio, 920, 700);
        text(studio, 1620, "default");
        put(studio, 924, 1);
        put(studio, 928, 40);
        put(studio, 960 + 4, 1);
        for (unsigned c = 0; c < 3; ++c)
            scalar(studio, 960 + 20 + c * 4, 1);
        put(studio, 992, 680);
        text(studio, 1640, "head"); // actual relative name is 960+680=1640
        put(studio, 992, 680);
        put(studio, 996, 1);
        put(studio, 1000, 700);
        text(studio, 1660, "armor");
        Asset a;
        a.type = "mdl_";
        a.guid = 0x123;
        a.version = l.version;
        a.header = {0, l.asset_header};
        const auto profile = native_model_profile(a, studio);
        require(profile.studio_header == l.header, "Native profile selection differs");
        const auto metadata = inspect_model_metadata(studio, profile);
        require(metadata.bones.size() == 1 && metadata.bones[0].jiggle && metadata.pose_parameters.size() == 1 &&
                    metadata.pose_parameters[0].name == "aim" && metadata.ik_chains.size() == 1 &&
                    metadata.ik_chains[0].links.size() == 3 && metadata.ik_locks.size() == 1 &&
                    metadata.ik_locks[0].flags == 2 && metadata.hitbox_sets[0].boxes[0].name == "head" &&
                    metadata.surface == "concrete" && metadata.mass == 12.5f && metadata.illumination_attachment == 1,
                "Decoded native metadata does not match profile fixture");
        Package p;
        p.format = "rpak";
        p.storage = rsr::fixture_storage(256 + studio.size());
        p.segments = {{0, p.storage->size()}};
        p.assets = {a};
        put(rsr::fixture_bytes(p.storage), 4, 256);
        std::copy(studio.begin(), studio.end(), rsr::fixture_bytes(p.storage).begin() + 256);
        const auto packaged = model_metadata(p, p.assets[0]);
        require(packaged.pose_parameters[0].name == "aim" && packaged.includes[0] == "models/include.mdl",
                "Cheap native package metadata route differs");
        put(studio, 928, INT32_MAX);
        bool rejected = false;
        try
        {
            (void)inspect_model_metadata(studio, profile);
        }
        catch (const Error &)
        {
            rejected = true;
        }
        require(rejected, "Malformed metadata span was accepted");
    }
}
}
