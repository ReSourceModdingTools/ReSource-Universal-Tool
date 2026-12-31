#include "formats/animation_preview.hpp"
#include <bit>
#include <cmath>
namespace rsr
{
namespace
{
void write_later(Bytes &b, std::size_t at, std::uint32_t value, unsigned count = 4)
{
    for (unsigned i = 0; i < count; ++i)
        b.at(at + i) = std::uint8_t(value >> (i * 8));
}
void string_later(Bytes &b, std::size_t at, std::string_view value)
{
    std::copy(value.begin(), value.end(), b.begin() + at);
    b.at(at + value.size()) = 0;
}
Bytes dp_positions(std::initializer_list<unsigned> values)
{
    Bytes payload{std::uint8_t(values.size()), std::uint8_t(values.size())};
    for (auto value : values)
    {
        payload.push_back(std::uint8_t(value));
        for (unsigned i = 0; i < 7; ++i)
            payload.push_back(0);
    }
    payload.resize(payload.size() + values.size() * 3, 0);
    Bytes block{1, 0, std::uint8_t(payload.size() + 2), 0};
    block.insert(block.end(), payload.begin(), payload.end());
    return block;
}
Package later_fixture(unsigned version)
{
    Package p;
    p.format = "rpak";
    p.version = 8;
    p.storage = rsr::fixture_storage(1024, std::uint8_t(0));
    p.segments = {{0, 1024}};
    Asset a;
    a.index = 0;
    a.guid = 123;
    a.type = "aseq";
    a.version = version;
    a.name = "animseq/stall_external.rseq";
    a.header = {0, version == 7 ? 56u : 64u};
    p.assets = {a};
    auto &b = rsr::fixture_bytes(p.storage);
    write_later(b, 4, 128);
    write_later(b, 12, 64);
    string_later(b, 64, a.name);
    write_later(b, 28, 64);
    write_later(b, version == 7 ? 52 : 60, 800);
    constexpr unsigned s = 128, anim = 216;
    write_later(b, s + 4, 420);
    write_later(b, s + 56, 1);
    write_later(b, s + 60, 212);
    write_later(b, s + 68, 1);
    write_later(b, s + 72, 1);
    write_later(b, s + 156, 208);
    write_later(b, s + 184, 212);
    write_later(b, s + 208, 0x3f800000);
    write_later(b, s + 212, anim);
    write_later(b, s + anim + 4, 184);
    write_later(b, s + anim + 8, std::bit_cast<std::uint32_t>(1.f));
    write_later(b, s + anim + 12, 0x220000);
    write_later(b, s + anim + 16, 5);
    write_later(b, s + anim + 44, 84);
    write_later(b, s + anim + 48, 1);
    write_later(b, s + anim + 52, 2);
    write_later(b, s + 300, 124);
    write_later(b, s + 304, UINT32_MAX);
    write_later(b, s + 308, UINT32_MAX - 32);
    auto zero = dp_positions({0}), one = dp_positions({1, 2}), two = dp_positions({3, 4});
    std::copy(zero.begin(), zero.end(), b.begin() + s + 340);
    std::copy(one.begin(), one.end(), b.begin() + 800);
    std::copy(two.begin(), two.end(), b.begin() + 832);
    string_later(b, s + 400, "stall_take");
    string_later(b, s + 420, "stall_sequence");
    return p;
}
}
void test_later_animation_profiles()
{
    ModelPreview rig;
    rig.name = "native_stall_rig";
    PreviewBone bone;
    bone.name = "root";
    bone.rotation = {0, 0, 0, 1};
    bone.scale = {1, 1, 1};
    bone.local = bone.world = bone.inverse_bind = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    rig.bones = {bone};
    for (unsigned version : {7u, 8u, 10u})
    {
        auto p = later_fixture(version);
        auto info = inspect_animation(p, p.assets.front());
        if (info.frames != 5 || info.fps != 1)
            throw Error("Later ASEQ metadata descriptor differs");
        auto clip = load_animation(p, p.assets.front(), rig);
        for (double time : {0., .5, 1., 1.5, 2., 2.5, 3., 3.5, 4.})
        {
            auto pose = sample_animation(*clip, time, false);
            if (std::abs(pose.local.front().position[0] - float(time)) > .0001f)
                throw Error("Later ASEQ stall/external section playback differs");
        }
        write_later(rsr::fixture_bytes(p.storage), 128 + 308, UINT32_MAX - 80);
        bool rejected = false;
        try
        {
            load_animation(p, p.assets.front(), rig);
        }
        catch (const Error &)
        {
            rejected = true;
        }
        if (!rejected)
            throw Error("Later ASEQ external section escaped declared extension");
    }
}
}
namespace rsr
{
namespace
{
Package compact_fixture(unsigned version, bool dp)
{
    Package p;
    p.format = "rpak";
    p.version = 8;
    p.storage = rsr::fixture_storage(1024, std::uint8_t(0));
    p.segments = {{0, 1024}};
    p.source_header.resize(128);
    Asset a;
    a.index = 0;
    a.guid = 321;
    a.type = "aseq";
    a.version = version;
    a.name = "animseq/compact_local.rseq";
    a.header = {0, 64};
    p.assets = {a};
    auto &b = rsr::fixture_bytes(p.storage);
    write_later(b, 4, 128);
    write_later(b, 12, 64);
    string_later(b, 64, a.name);
    constexpr unsigned s = 128, anim = 128;
    write_later(b, s, 300, 2);
    write_later(b, s + 40, 1, 2);
    write_later(b, s + 42, 124, 2);
    write_later(b, s + 82, 116, 2);
    b[s + 84] = b[s + 85] = 1;
    write_later(b, s + 96, 120, 2);
    write_later(b, s + 116, 0x3f800000);
    write_later(b, s + 124, anim, 2);
    write_later(b, s + anim, std::bit_cast<std::uint32_t>(1.f));
    write_later(b, s + anim + 4, dp ? 0x220000 : 0x20000);
    write_later(b, s + anim + 8, 5);
    write_later(b, s + anim + 12, 52, 2);
    write_later(b, s + anim + 16, 72);
    string_later(b, s + 180, "compact_take");
    string_later(b, s + 300, "compact_sequence");
    if (dp)
    {
        const Bytes data{9, 0, 13, 0, 2, 0, 0x3c, 0, 4, 0, 0, 0, 127, 0, 0};
        std::copy(data.begin(), data.end(), b.begin() + s + 200);
    }
    else
    {
        const Bytes data{1, 0, 8, 0, 0, 0x40, 0, 0, 0, 0};
        std::copy(data.begin(), data.end(), b.begin() + s + 200);
    }
    write_later(b, s + 12, 1, 2);
    write_later(b, s + 14, 340, 2);
    write_later(b, s + 344, 7);
    write_later(b, s + 348, 1024);
    write_later(b, s + 356, 36, 2);
    write_later(b, s + 358, 44, 2);
    string_later(b, s + 376, "option");
    string_later(b, s + 384, "event");
    write_later(b, s + 78, 1, 2);
    write_later(b, s + 80, 400, 2);
    write_later(b, s + 400, 1234);
    write_later(b, s + 416, std::bit_cast<std::uint32_t>(.2f));
    write_later(b, s + 420, std::bit_cast<std::uint32_t>(.4f));
    write_later(b, s + 424, std::bit_cast<std::uint32_t>(.6f));
    write_later(b, s + 428, std::bit_cast<std::uint32_t>(.8f));
    return p;
}
}
void test_compact_animation_profiles()
{
    ModelPreview rig;
    rig.name = "compact_local_rig";
    PreviewBone b;
    b.name = "root";
    b.rotation = {0, 0, 0, 1};
    b.scale = {1, 1, 1};
    b.local = b.world = b.inverse_bind = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    rig.bones = {b};
    for (unsigned version : {11u, 12u})
        for (bool dp : {false, true})
        {
            auto p = compact_fixture(version, dp);
            auto info = inspect_animation(p, p.assets.front());
            if (info.frames != 5 || info.name != "compact_sequence")
                throw Error("Compact ASEQ native metadata decode differs");
            auto clip = load_animation(p, p.assets.front(), rig);
            for (double time : {0., 1., 2.5, 4.})
            {
                auto pose = sample_animation(*clip, time, false);
                if (std::abs(pose.local.front().position[0] - (dp ? float(time) / 4 : 2.f)) > .0001f)
                    throw Error("Compact ASEQ native local track playback differs");
            }
            auto events = animation_events(*clip);
            auto layers = animation_autolayers(*clip);
            if (events.size() != 1 || events.front().name != "event" || events.front().options != "option" ||
                layers.size() != 1 || layers.front().sequence_guid != 1234)
                throw Error("Compact ASEQ metadata used legacy field offsets");
            write_later(rsr::fixture_bytes(p.storage), 128 + 128 + 16, 1000);
            bool rejected = false;
            try
            {
                load_animation(p, p.assets.front(), rig);
            }
            catch (const Error &)
            {
                rejected = true;
            }
            if (!rejected)
                throw Error("Compact ASEQ animation pointer escaped native extent");
        }
    auto late = compact_fixture(12, true);
    write_later(late.source_header, 8, 0x05C28000);
    write_later(late.source_header, 12, 0x01DC1DF8);
    bool rejected = false;
    try
    {
        load_animation(late, late.assets.front(), rig);
    }
    catch (const Error &)
    {
        rejected = true;
    }
    if (!rejected)
        throw Error("ASEQ12.1 silently treated as early compact profile");
}
}
namespace rsr
{
namespace
{
Package compact_section_fixture(unsigned version, bool dp, bool external)
{
    auto p = compact_fixture(version, dp);
    auto &b = rsr::fixture_bytes(p.storage);
    constexpr unsigned s = 128, anim = 128;
    write_later(b, s + anim + 34, 112, 2);
    write_later(b, s + anim + 36, 1, 2);
    write_later(b, s + anim + 38, 2, 2);
    auto block = [&](unsigned value) {
        if (dp)
            return dp_positions({value, value + 1});
        Bytes data{1, 0, 8, 0, 0, 0, 0, 0, 0, 0};
        write_later(data, 4, value == 1 ? 0x3c00 : value == 2 ? 0x4000 : value == 3 ? 0x4200 : 0, 2);
        return data;
    };
    auto initial = dp ? dp_positions({0}) : block(0);
    std::fill(b.begin() + s + 200, b.begin() + s + 230, std::uint8_t(0));
    std::copy(initial.begin(), initial.end(), b.begin() + s + 200);
    write_later(b, s + 240, 72);
    unsigned count = dp ? 2 : 3;
    for (unsigned i = 0; i < count; ++i)
    {
        const unsigned position = external ? 800 + i * 32 : s + 440 + i * 32;
        auto data = dp ? dp_positions({1 + i * 2, 2 + i * 2}) : block(i + 1);
        std::copy(data.begin(), data.end(), b.begin() + position);
        write_later(b, s + 244 + i * 4, external ? UINT32_MAX - i * 32 : 440 + i * 32 - anim);
    }
    if (external)
    {
        write_later(b, 28, dp ? 64 : 96);
        write_later(b, 60, 800);
    }
    return p;
}
}
void test_compact_section_animation()
{
    ModelPreview rig;
    rig.name = "compact_section_rig";
    PreviewBone bone;
    bone.name = "root";
    bone.rotation = {0, 0, 0, 1};
    bone.scale = {1, 1, 1};
    bone.local = bone.world = bone.inverse_bind = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    rig.bones = {bone};
    for (unsigned version : {11u, 12u})
        for (bool dp : {false, true})
            for (bool external : {false, true})
            {
                auto p = compact_section_fixture(version, dp, external);
                auto clip = load_animation(p, p.assets.front(), rig);
                for (unsigned frame = 0; frame < 5; ++frame)
                {
                    const auto pose = sample_animation(*clip, frame, false);
                    const float expected = dp           ? float(frame)
                                           : frame == 0 ? 0.f
                                           : frame < 3  ? 1.f
                                           : frame == 3 ? 2.f
                                                        : 3.f;
                    if (std::abs(pose.local.front().position[0] - expected) > .0001f)
                        throw Error("Compact native local/external section sample differs");
                }
                if (external)
                {
                    write_later(rsr::fixture_bytes(p.storage), 128 + 248, UINT32_MAX - 100);
                    bool rejected = false;
                    try
                    {
                        load_animation(p, p.assets.front(), rig);
                    }
                    catch (const Error &)
                    {
                        rejected = true;
                    }
                    if (!rejected)
                        throw Error("Compact external section pointer escaped declared extension");
                }
            }
    for (unsigned sentinel : {1u, 3u})
    {
        auto p = compact_section_fixture(12, true, true);
        write_later(rsr::fixture_bytes(p.storage), 128 + 82, sentinel, 2);
        bool no_context = false;
        try
        {
            inspect_animation(p, p.assets.front());
        }
        catch (const Error &)
        {
            no_context = true;
        }
        if (!no_context)
            throw Error("Compact sentinel weights inferred bones without rig");
        auto clip = load_animation(p, p.assets.front(), rig);
        if (animation_info(*clip).bones != 1 ||
            std::abs(sample_animation(*clip, 4, false).local.front().position[0] - 4) > .0001f)
            throw Error("Explicit compact rig context did not resolve sentinel weight count");
    }
}
}
namespace rsr
{
namespace
{
Package asqd_playback_fixture(unsigned version, bool dp)
{
    auto p = compact_fixture(version, dp);
    auto &b = rsr::fixture_bytes(p.storage);
    b.resize(4096);
    p.segments[0].size = 4096;
    if (version == 12)
    {
        write_later(p.source_header, 8, 0x05C28000);
        write_later(p.source_header, 12, 0x01DC1DF8);
    }
    constexpr unsigned s = 128, anim = 128;
    std::fill(b.begin() + s + anim + 16, b.begin() + s + anim + 48, std::uint8_t(0));
    write_later(b, s + 82, 3, 2);
    write_later(b, s + anim + 24, 0x77);
    write_later(b, s + anim + 42, 112, 2);
    write_later(b, s + anim + 44, 1, 2);
    write_later(b, s + anim + 46, 2, 2);
    for (unsigned i = 0; i < (dp ? 2u : 3u); ++i)
        write_later(b, s + 240 + i * 4, 32 + i * 32);
    write_later(b, 24, 1, 2);
    write_later(b, 36, 896);
    write_later(b, 896, 0x55);
    p.assets.front().dependencies = {0x77};
    Asset rig;
    rig.index = 1;
    rig.guid = 0x55;
    rig.type = "arig";
    rig.version = 4;
    rig.header = {800, 40};
    p.assets.push_back(rig);
    write_later(b, 804, 1024);
    write_later(b, 812, 880);
    string_later(b, 880, "rig");
    write_later(b, 820, 1);
    write_later(b, 828, 888);
    write_later(b, 888, std::uint32_t(p.assets.front().guid));
    Asset data;
    data.index = 2;
    data.guid = 0x77;
    data.type = "asqd";
    data.version = 1;
    data.header = {840, 8};
    p.assets.push_back(data);
    write_later(b, 844, 2048);
    constexpr unsigned r = 1024;
    write_later(b, r, 0x54534449);
    write_later(b, r + 4, 54);
    write_later(b, r + 80, 800);
    write_later(b, r + 160, 1);
    write_later(b, r + 164, 548);
    write_later(b, r + 548, 202);
    write_later(b, r + 552, UINT32_MAX);
    write_later(b, r + 548 + 56, 0x3f800000);
    for (unsigned i = 0; i < 3; ++i)
        write_later(b, r + 548 + 72 + i * 4, 0x3f800000);
    for (unsigned i : {0u, 5u, 10u})
        write_later(b, r + 548 + 84 + i * 4, 0x3f800000);
    string_later(b, r + 750, "root");
    auto block = [&](unsigned value) {
        if (dp)
            return value ? dp_positions({value, value + 1}) : dp_positions({0});
        Bytes out{1, 0, 8, 0, 0, 0, 0, 0, 0, 0};
        write_later(out, 4, value == 1 ? 0x3c00 : value == 2 ? 0x4000 : value == 3 ? 0x4200 : 0, 2);
        return out;
    };
    for (unsigned i = 0; i < (dp ? 3u : 4u); ++i)
    {
        auto value = block(dp ? (i ? i * 2 - 1 : 0) : i);
        std::copy(value.begin(), value.end(), b.begin() + 2048 + i * 32);
    }
    return p;
}
}
void test_asqd_animation_playback()
{
    for (unsigned version : {12u, 13u, 14u, 16u})
        for (bool dp : {false, true})
        {
            auto p = asqd_playback_fixture(version, dp);
            auto rig = preview_rig(p, p.assets[1]);
            auto clip = load_animation(p, p.assets.front(), rig);
            for (unsigned frame = 0; frame < 5; ++frame)
            {
                const auto pose = sample_animation(*clip, frame, false);
                const float expected = dp ? float(frame) : frame == 0 ? 0.f : frame < 3 ? 1.f : 2.f;
                if (std::abs(pose.local.front().position[0] - expected) > .0001f)
                    throw Error("Native ASQD implicit-first/sectioned playback differs");
            }
            auto broken = p;
            broken.assets.pop_back();
            bool missing = false;
            try
            {
                load_animation(broken, broken.assets.front(), rig);
            }
            catch (const Error &)
            {
                missing = true;
            }
            if (!missing)
                throw Error("Missing ASQD dependency was silently sampled");
            if (version >= 13)
            {
                rsr::fixture_bytes(p.storage).at(2048) = 17;
                bool unknown = false;
                try
                {
                    load_animation(p, p.assets.front(), rig);
                }
                catch (const Error &)
                {
                    unknown = true;
                }
                if (!unknown)
                    throw Error("Unknown optimized six-bit flags were guessed");
            }
        }
}
}
namespace rsr
{
namespace
{
void compact_auxiliary_fixture(Package &p, bool dp)
{
    auto &b = rsr::fixture_bytes(p.storage);
    constexpr unsigned s = 128, anim = 128;
    write_later(b, s + 112, 760, 2);
    write_later(b, s + 114, 1, 2);
    write_later(b, s + 760, 1);
    write_later(b, s + 764, 3);
    write_later(b, s + anim + 20, 1, 2);
    write_later(b, s + anim + 22, 332, 2);
    write_later(b, s + 466, 5, 2);
    write_later(b, s + 492, 112, 2);
    write_later(b, s + 498, 160, 2);
    write_later(b, s + 572, 116, 2);
    write_later(b, s + 576, 12, 2);
    b[s + 588] = 0;
    b[s + 589] = 5;
    for (unsigned i = 0; i < 5; ++i)
        write_later(b, s + 590 + i * 2, i, 2);
    string_later(b, s + 620, "foot");
    write_later(b, s + anim + 4, dp ? 0x260000 : 0x60000);
    write_later(b, s + anim + 14, 532, 2);
    write_later(b, s + 660, std::bit_cast<std::uint32_t>(1.f));
    write_later(b, s + 672, std::bit_cast<std::uint32_t>(1.f));
    write_later(b, s + 676, 5);
    if (!dp)
    {
        write_later(b, s + 680, 22, 2);
        write_later(b, s + 682, 8, 2);
        write_later(b, s + 688, 22, 2);
        for (unsigned at : {690u, 704u})
        {
            b[s + at] = 0;
            b[s + at + 1] = 5;
            for (unsigned i = 0; i < 5; ++i)
                write_later(b, s + at + 2 + i * 2, at == 690 ? i : i * 10, 2);
        }
    }
    else
    {
        write_later(b, s + 682, 5, 2);
        write_later(b, s + 684, 5, 2);
        for (unsigned i = 0; i < 5; ++i)
            write_later(b, s + 686 + i * 8, i, 2);
        write_later(b, s + 741, 5, 2);
        const unsigned halves[] = {0, 0x4900, 0x4d00, 0x4f80, 0x5100};
        for (unsigned i = 0; i < 5; ++i)
            write_later(b, s + 743 + i * 2, halves[i], 2);
    }
}
}
void test_animation_auxiliary_tracks()
{
    ModelPreview rig;
    rig.name = "aux_rig";
    PreviewBone bone;
    bone.name = "root";
    bone.rotation = {0, 0, 0, 1};
    bone.scale = {1, 1, 1};
    bone.local = bone.world = bone.inverse_bind = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    rig.bones = {bone};
    for (bool dp : {false, true})
    {
        auto p = compact_fixture(12, dp);
        compact_auxiliary_fixture(p, dp);
        auto clip = load_animation(p, p.assets.front(), rig);
        const auto origin = sample_animation_origin(*clip, 2, false);
        if (!origin.present || std::abs(origin.position[0] - 2) > .0001f || std::abs(origin.yaw_degrees - 20) > .0001f)
            throw Error("Compact native root movement sampler differs");
        const auto pose = sample_animation(*clip, 2, false);
        if (std::abs(pose.local.front().position[0] - (dp ? 2.5f : 4.f)) > .0001f ||
            std::abs(pose.local.front().rotation[2] - std::sin(20.f * 3.14159265359f / 360)) > .0001f)
            throw Error("Frame movement did not compose into existing root pose");
        const auto still = sample_animation(*clip, 2, false, false);
        if (std::abs(still.local.front().position[0] - (dp ? .5f : 2.f)) > .0001f ||
            std::abs(still.local.front().rotation[2]) > .0001f)
            throw Error("A pose without movement does not stay in place");
        auto ranges = animation_no_interp_ranges(*clip);
        if (ranges.size() != 1 || ranges.front().first != 1 || ranges.front().last != 3)
            throw Error("Native no-interp metadata pair differs");
        write_later(rsr::fixture_bytes(p.storage), 128 + 572, 1000, 2);
        bool rejected = false;
        try
        {
            load_animation(p, p.assets.front(), rig);
        }
        catch (const Error &)
        {
            rejected = true;
        }
        if (!rejected)
            throw Error("Compact IK error section escaped native page");
    }
    auto legacy = later_fixture(7);
    auto &b = rsr::fixture_bytes(legacy.storage);
    write_later(b, 128 + 216 + 20, 1);
    write_later(b, 128 + 216 + 24, 384);
    write_later(b, 128 + 600, 4);
    write_later(b, 128 + 608, std::bit_cast<std::uint32_t>(4.f));
    write_later(b, 128 + 612, std::bit_cast<std::uint32_t>(4.f));
    write_later(b, 128 + 616, std::bit_cast<std::uint32_t>(90.f));
    write_later(b, 128 + 620, std::bit_cast<std::uint32_t>(1.f));
    write_later(b, 128 + 632, std::bit_cast<std::uint32_t>(4.f));
    auto clip = load_animation(legacy, legacy.assets.front(), rig);
    const auto origin = sample_animation_origin(*clip, 2, false);
    const auto pose = sample_animation(*clip, 2, false);
    if (std::abs(origin.position[0] - 2) > .0001f || std::abs(origin.yaw_degrees - 45) > .0001f ||
        std::abs(pose.local.front().position[0] - 4) > .0001f)
        throw Error("Native legacy movement array was rejected or not composed");
    if (std::abs(sample_animation(*clip, 2, false, false).local.front().position[0] - 2) > .0001f)
        throw Error("A pose without legacy movement does not stay in place");
}
}
