#include "formats/datapoint_animation.hpp"
#include "formats/sequence.hpp"
#include <bit>
#include <cmath>
namespace rsr
{
namespace
{
void put_dp(Bytes &b, std::size_t at, std::uint32_t value, unsigned size = 4)
{
    for (unsigned i = 0; i < size; ++i)
        b.at(at + i) = std::uint8_t(value >> (8 * i));
}
void text_dp(Bytes &b, std::size_t at, std::string_view value)
{
    std::copy(value.begin(), value.end(), b.begin() + at);
    b.at(at + value.size()) = 0;
}
void require_dp(bool okay, const char *why)
{
    if (!okay)
        throw Error(std::string("DP runtime selftest: ") + why);
}
Package sectioned_dp_fixture()
{
    Package p;
    p.format = "rpak";
    p.version = 8;
    p.storage = rsr::fixture_storage(1024, std::uint8_t(0));
    p.segments = {{0, 1024}};
    Asset a;
    a.index = 0;
    a.type = "aseq";
    a.version = 7;
    a.guid = 0x7d09;
    a.name = "animseq/runtime_section_dp.rseq";
    a.header = {0, 48};
    p.assets = {a};
    auto &b = rsr::fixture_bytes(p.storage);
    put_dp(b, 4, 128);
    put_dp(b, 12, 64);
    text_dp(b, 64, a.name);
    constexpr unsigned s = 128, anim = 216;
    put_dp(b, s + 4, 380);
    put_dp(b, s + 56, 1);
    put_dp(b, s + 60, 212);
    put_dp(b, s + 68, 1);
    put_dp(b, s + 72, 1);
    put_dp(b, s + 156, 208);
    put_dp(b, s + 184, 212);
    put_dp(b, s + 208, 0x3f800000);
    put_dp(b, s + 212, anim);
    put_dp(b, s + anim + 4, 144);
    put_dp(b, s + anim + 8, std::bit_cast<std::uint32_t>(1.f));
    put_dp(b, s + anim + 12, 0x220000);
    put_dp(b, s + anim + 16, 5);
    put_dp(b, s + anim + 44, 60);
    put_dp(b, s + anim + 48, 3);
    put_dp(b, s + 276, 84);
    put_dp(b, s + 280, 104);
    // Section0: three frames, two sparse virtual-position datapoints at0 and2.
    const Bytes first{9, 0, 13, 0, 2, 0, 0x3c, 0, 2, 0, 0, 0, 127, 0, 0};
    std::copy(first.begin(), first.end(), b.begin() + s + 300);
    // Section1: two dense frames. The actual final frame is in this section;
    // there is no RLE-style trailing section descriptor or separate final block.
    const Bytes second{9, 0, 11, 0, 2, 0, 0x3c, 127, 0, 0, 129, 0, 0};
    std::copy(second.begin(), second.end(), b.begin() + s + 320);
    text_dp(b, s + 360, "dp_take");
    text_dp(b, s + 380, "section_dp");
    std::fill(b.begin() + s + 391, b.end(), std::uint8_t(0xa5));
    return p;
}
}
void test_datapoint_runtime()
{
    auto p = sectioned_dp_fixture();
    const auto &asset = p.assets.front();
    require_dp(sequence_blocker(p, asset).empty(), "native sectioned DP graph was rejected by structural exporter");
    const auto output = export_sequence(p, asset);
    require_dp(output.files.size() == 1 && output.files.front().path == asset.name, "native export identity");
    require_dp(output.files.front().bytes.size() == 392, "unrelated page tail was copied or native graph truncated");
    ModelPreview rig;
    rig.name = "dp_rig";
    PreviewBone bone;
    bone.name = "root";
    bone.position = {10, 0, 0};
    bone.rotation = {0, 0, 0, 1};
    bone.scale = {4, 5, 6};
    bone.parent = -1;
    bone.local = bone.world = {1, 0, 0, 10, 0, 1, 0, 0, 0, 0, 1, 0};
    bone.inverse_bind = {1, 0, 0, -10, 0, 1, 0, 0, 0, 0, 1, 0};
    rig.bones = {bone};
    auto clip = load_animation(output.files.front().bytes, rig);
    require_dp(animation_info(*clip).frames == 5, "native frame count changed");
    for (auto [time, x] : {std::pair{0., 10.f}, std::pair{1., 10.5f}, std::pair{2., 11.f}, std::pair{2.5, 11.f},
                           std::pair{3., 11.f}, std::pair{3.5, 10.f}, std::pair{4., 9.f}})
    {
        const auto pose = sample_animation(*clip, time, false);
        require_dp(pose.local.size() == 1 && std::abs(pose.local[0].position[0] - x) < .0001f,
                   "DP section boundary/final-frame motion differs");
        require_dp(pose.local[0].scale == PreviewVec3{1, 1, 1}, "native DP offset-scale semantics changed");
        require_dp(std::abs(pose.skinning[0][3] - (x - 10)) < .0001f, "sampled DP pose did not reach skinning palette");
    }
    auto malformed = output.files.front().bytes;
    malformed.at(322) = 255;
    bool rejected = false;
    try
    {
        load_animation(malformed, rig);
    }
    catch (const Error &)
    {
        rejected = true;
    }
    require_dp(rejected, "final DP section record escaped its declared buffer");
}
}
