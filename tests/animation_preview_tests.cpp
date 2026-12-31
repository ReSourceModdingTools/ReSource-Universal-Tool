#include "formats/animation_preview.hpp"
#include "formats/cast_export.hpp"
#include "formats/rmax_export.hpp"
#include <bit>
#include <cmath>
#include <iostream>
namespace rsr
{
namespace
{
void check(bool ok, std::string_view message)
{
    if (!ok)
        throw Error("animation test: " + std::string(message));
}
void put(Bytes &b, std::size_t p, std::uint64_t value, unsigned n = 4)
{
    for (unsigned i = 0; i < n; ++i)
        b.at(p + i) = std::uint8_t(value >> (i * 8));
}
void string(Bytes &b, std::size_t p, std::string_view s)
{
    for (char c : s)
        b.at(p++) = std::uint8_t(c);
    b.at(p) = 0;
}
void f32(Bytes &b, std::size_t p, float x)
{
    put(b, p, std::bit_cast<std::uint32_t>(x));
}
ModelPreview rig()
{
    ModelPreview m;
    m.name = "test";
    PreviewBone bone;
    bone.name = "root";
    bone.parent = -1;
    bone.position = {3, 4, 5};
    bone.scale = {1, 1, 1};
    bone.rotation = {0, 0, 0, 1};
    bone.inverse_bind = {1, 0, 0, -3, 0, 1, 0, -4, 0, 0, 1, -5};
    m.bones.push_back(bone);
    PreviewVertex v;
    v.position = {4, 4, 5};
    v.normal = {1, 0, 0};
    v.influences.push_back({0, 1});
    m.vertices.push_back(v);
    return m;
}
Bytes fixture(unsigned code = 0)
{
    Bytes b(512);
    put(b, 4, 360);
    put(b, 56, 1);
    put(b, 60, 212);
    put(b, 68, 1);
    put(b, 72, 1);
    put(b, 156, 208);
    put(b, 184, 212);
    f32(b, 208, 1);
    put(b, 212, 216);
    put(b, 220, 52);
    f32(b, 224, 2);
    put(b, 228, 0x20000);
    put(b, 232, 3);
    put(b, 248, 64);
    string(b, 268, "take");
    string(b, 360, "sequence");
    b[280] = 1;
    put(b, 282, 0x8000 | 20, 2);
    f32(b, 284, 1);
    put(b, 288, 0x8004, 2);
    b[292] = std::uint8_t(code);
    b[293] = 3;
    put(b, 294, 0, 2);
    put(b, 296, 10, 2);
    put(b, 298, 20, 2);
    return b;
}
}
void test_animation_preview()
{
    const auto skeleton = rig();
    {
        auto bytes = fixture();
        auto clip = load_animation(bytes, skeleton);
        check(animation_info(*clip).frames == 3, "frames");
        check(std::abs(animation_info(*clip).duration - 1) < 1e-6, "duration");
        auto pose = sample_animation(*clip, .25, false);
        check(std::abs(pose.local[0].position[0] - 8) < 1e-5, "raw frame interpolation + bindposition");
        auto model = skin_model_preview(skeleton, pose);
        check(std::abs(model.vertices[0].position[0] - 9) < 1e-5, "bind inverse skinning");
        check(std::abs(sample_animation(*clip, 1.25, true).local[0].position[0] - 8) < 1e-5, "loop clock");
        check(std::abs(sample_animation(*clip, 4, false).local[0].position[0] - 23) < 1e-5, "end clamp");
    }
    {
        auto bytes = fixture();
        f32(bytes, 224, 0);
        auto clip = load_animation(bytes, skeleton);
        check(animation_info(*clip).duration == 0, "a still of 0 frames per second lasts no time");
        const auto first = sample_animation(*clip, 0, true).local[0].position;
        check(sample_animation(*clip, 3, true).local[0].position == first &&
                  sample_animation(*clip, 3, false).local[0].position == first,
              "a still keeps its first frame");
        BlenderTransferAsset still{"still", std::make_shared<ModelPreview>(skeleton), std::move(clip)};
        auto moving = still;
        moving.animation = load_animation(fixture(), skeleton);
        const auto bytes_of = [](const ExportResult &result) { return result.files.at(0).bytes; };
        const auto smd = bytes_of(export_blender_smd(still));
        const std::string text(smd.begin(), smd.end());
        check(text.find("time 0\n") != text.npos && text.find("time 1\n") == text.npos, "SMD holds the frame of a still");
        check(bytes_of(export_blender_cast(still)).size() < bytes_of(export_blender_cast(moving)).size() &&
                  bytes_of(export_blender_rmax(still)).size() < bytes_of(export_blender_rmax(moving)).size(),
              "CAST and RMAX hold the frame of a still");
        f32(bytes, 224, -1);
        bool rejected = false;
        try
        {
            load_animation(bytes, skeleton);
        }
        catch (const Error &)
        {
            rejected = true;
        }
        check(rejected, "a negative frame rate is refused");
    }
    {
        auto bytes = fixture();
        put(bytes, 216, 0x260000);
        put(bytes, 228, 0x20);
        put(bytes, 264, 0x69746e61);
        auto clip = load_animation(bytes, skeleton);
        check(sample_animation(*clip, .5, false).local[0].position == skeleton.bones[0].position,
              "neutral native descriptor ignores unused baked base/section words");
        put(bytes, 212, 0);
        bool rejected = false;
        try
        {
            load_animation(bytes, skeleton);
        }
        catch (const Error &e)
        {
            rejected = std::string(e.what()).find("missing animation descriptor") != std::string::npos;
        }
        check(rejected, "descriptorless native sequence must not fabricate playback");
    }

    {
        auto bytes = fixture(1);
        put(bytes, 294, 10, 2);
        bytes[296] = 3;
        bytes[297] = std::uint8_t(-4);
        auto clip = load_animation(bytes, skeleton);
        check(std::abs(sample_animation(*clip, .5, false).local[0].position[0] - 16) < 1e-5, "indexed signed delta");
        check(std::abs(sample_animation(*clip, 1, false).local[0].position[0] - 9) < 1e-5, "delta is not cumulative");
    }
    {
        auto bytes = fixture(3);
        put(bytes, 294, 10, 2);
        put(bytes, 296, 20, 2);
        auto clip = load_animation(bytes, skeleton);
        check(std::abs(sample_animation(*clip, .5, false).local[0].position[0] - 23) < 1e-5,
              "polynomial normalized time");
    }
    {
        auto bytes = fixture(8);
        put(bytes, 294, 10, 2);
        put(bytes, 296, 0b110100, 2);
        auto clip = load_animation(bytes, skeleton);
        check(std::abs(sample_animation(*clip, 0, false).local[0].position[0] - 10) < 1e-5, "2bit residual first");
        check(std::abs(sample_animation(*clip, .5, false).local[0].position[0] - 12) < 1e-5, "2bit residual middle");
        check(std::abs(sample_animation(*clip, 1, false).local[0].position[0] - 16) < 1e-5, "2bit residual last");
    }
    {
        auto bytes = fixture(14);
        put(bytes, 294, 10, 2);
        put(bytes, 296, 0xf80, 2);
        auto clip = load_animation(bytes, skeleton);
        check(std::abs(sample_animation(*clip, .5, false).local[0].position[0] - 14) < 1e-5, "4bit residual");
    }
    {
        auto bytes = fixture();
        bytes[280] = 2;
        put(bytes, 282, 0x4000 | 14, 2);
        put(bytes, 284, 0x2004, 2);
        bytes[286] = bytes[287] = 0;
        bytes[288] = 0;
        bytes[289] = 3;
        put(bytes, 290, 0, 2);
        put(bytes, 292, 8192, 2);
        put(bytes, 294, 16384, 2);
        auto clip = load_animation(bytes, skeleton);
        auto model = skin_model_preview(skeleton, sample_animation(*clip, .5, false));
        check(std::abs(model.vertices[0].position[0] - 3) < .001 && std::abs(model.vertices[0].position[1] - 5) < .001,
              "nativeEuler rotation factor");
    }
    {
        auto bytes = fixture();
        bytes[280] = 7;
        put(bytes, 282, 22, 2);
        put(bytes, 284, 0x4200, 2);
        put(bytes, 286, 0x4400, 2);
        put(bytes, 288, 0x4500, 2);
        put(bytes, 290, 0x100000ULL | (0x100000ULL << 21) | (0x100000ULL << 42), 8);
        for (unsigned i = 0; i < 3; ++i)
            put(bytes, 298 + i * 2, 0x3c00, 2);
        auto clip = load_animation(bytes, skeleton);
        auto pose = sample_animation(*clip, .4, false);
        check(std::abs(pose.local[0].position[0] - 3) < 1e-5 && std::abs(pose.local[0].position[1] - 4) < 1e-5,
              "packed halfvector");
        check(std::abs(pose.local[0].rotation[3] - 1) < 1e-5, "packedQuaternion64");
    }
    {
        auto bytes = fixture();
        put(bytes, 228, 0x20004);
        auto delta = load_animation(bytes, skeleton);
        auto absolute = load_animation(fixture(), skeleton);
        const auto base = sample_animation(*absolute, 0, false);
        auto zero = sample_animation_additive(*delta, .5, base, 0, false);
        check(zero.world == base.world && zero.skinning == base.skinning, "zero additive weight preserves exact base");
        auto changed = sample_animation_additive(*delta, .5, base, .5, false);
        check(std::abs(changed.local[0].position[0] - 8) < 1e-5, "weighted delta composes over selected base");
        check(std::abs(sample_animation(*delta, .5, false).local[0].position[0] - 13) < 1e-5,
              "reference base additive fallback");
    }
    {
        Bytes bytes(2048);
        put(bytes, 0, 0x54534449);
        put(bytes, 4, 53);
        put(bytes, 80, bytes.size());
        put(bytes, 160, 1);
        put(bytes, 164, 408);
        put(bytes, 184, 1);
        put(bytes, 188, 652);
        put(bytes, 192, 1);
        put(bytes, 196, 744);
        f32(bytes, 660, 1);
        put(bytes, 668, 3);
        put(bytes, 684, 1000 - 652);
        put(bytes, 800, 1);
        put(bytes, 804, 984 - 744);
        put(bytes, 812, 1);
        put(bytes, 816, 1);
        put(bytes, 900, 976 - 744);
        f32(bytes, 976, 1);
        f32(bytes, 1000, 2);
        bytes[1005] = 12;
        put(bytes, 1008, 0x100000ULL | (0x100000ULL << 21) | (0x100000ULL << 42), 8);
        put(bytes, 1016, 16, 2);
        for (unsigned a = 0; a < 3; ++a)
            put(bytes, 1022 + a * 2, 0x3c00, 2);
        bytes[1032] = 2;
        bytes[1033] = 3;
        put(bytes, 1036, 10, 2);
        auto entries = inspect_studio_animations(bytes);
        check(entries.size() == 1 && entries[0].blocker.empty(), "native TF2 sequence table");
        auto clip = load_studio_animation(bytes, skeleton, 0);
        check(std::abs(sample_animation(*clip, .5, false).local[0].position[0] - 13) < 1e-5,
              "native TF2 RLE interpolation and position scale");
        check(std::abs(sample_animation(*clip, 2, false).local[0].position[0] - 23) < 1e-5,
              "native TF2 RLE repeated run tail");
        bytes[1033] = 0;
        bool failed = false;
        try
        {
            load_studio_animation(bytes, skeleton, 0);
        }
        catch (const Error &)
        {
            failed = true;
        }
        check(failed, "native TF2 invalid run rejected");
    }
    {
        auto bytes = fixture();
        bytes.resize(1024);
        put(bytes, 24, 1);
        put(bytes, 28, 400);
        f32(bytes, 400, .5f);
        string(bytes, 412, "reload_sound");
        put(bytes, 668, 700 - 400);
        string(bytes, 700, "AE_CL_PLAYSOUND");
        auto clip = load_animation(bytes, skeleton);
        const auto events = animation_events(*clip);
        check(events.size() == 1 && events[0].name == "AE_CL_PLAYSOUND" && events[0].options == "reload_sound" &&
                  events[0].cycle == .5f,
              "native sequence event fields");
        ModelPreview companion = skeleton;
        companion.bones[0].name = "ROOT";
        auto bound = bind_animation_model(*clip, companion);
        auto source = sample_animation(*clip, .5, false), pose = sample_animation(*bound, .5, false);
        check(source.skinning == pose.skinning, "companion shared-clock named binding");
        PreviewAttachment attachment;
        attachment.name = "muzzle";
        attachment.local = {1, 0, 0, 2, 0, 1, 0, 0, 0, 0, 1, 0};
        companion.attachments.push_back(attachment);
        auto posed = posed_attachments(companion, pose);
        check(std::abs(posed[0].world[3] - pose.world[0][3] - 2) < 1e-5, "attachment follows animated parent");
    }
    {
        Bytes bytes(1024);
        put(bytes, 56, 2);
        put(bytes, 60, 212);
        put(bytes, 68, 2);
        put(bytes, 72, 1);
        put(bytes, 76, 0);
        f32(bytes, 84, 0);
        f32(bytes, 92, 1);
        put(bytes, 156, 208);
        put(bytes, 184, 212);
        f32(bytes, 208, 1);
        put(bytes, 212, 256);
        put(bytes, 216, 308);
        for (unsigned variant = 0; variant < 2; ++variant)
        {
            const unsigned anim = 256 + variant * 52, data = 512 + variant * 32;
            f32(bytes, anim + 8, 2);
            put(bytes, anim + 12, 0x20000);
            put(bytes, anim + 16, 3);
            put(bytes, anim + 32, data - anim);
            bytes[data] = 1;
            put(bytes, data + 2, 0x8000 | 20, 2);
            f32(bytes, data + 4, 1);
            put(bytes, data + 8, 0x8004, 2);
            bytes[data + 13] = 3;
            for (unsigned frame = 0; frame < 3; ++frame)
                put(bytes, data + 14 + frame * 2, variant * 20 + frame * 10, 2);
        }
        std::vector<std::shared_ptr<const AnimationClip>> variants{load_animation(bytes, skeleton, 0),
                                                                   load_animation(bytes, skeleton, 1)};
        auto grid = animation_blend_grid(*variants[0]);
        check(grid.axes[0].count == 2, "authored uniform grid metadata");
        auto pose = sample_animation_grid(variants, {.5f, 0}, .5);
        check(std::abs(pose.local[0].position[0] - 23) < 1e-5, "authored pose grid shared-cycle bilinear sample");
        put(bytes, 160, 800);
        auto nonuniform = load_animation(bytes, skeleton);
        bool failed = false;
        try
        {
            animation_blend_grid(*nonuniform);
        }
        catch (const Error &)
        {
            failed = true;
        }
        check(failed, "nonuniform pose keys guarded");
    }
    {
        Bytes bytes(2048);
        put(bytes, 0, 0x54534449);
        put(bytes, 4, 52);
        put(bytes, 76, bytes.size());
        put(bytes, 156, 1);
        put(bytes, 160, 408);
        put(bytes, 180, 1);
        put(bytes, 184, 624);
        put(bytes, 188, 1);
        put(bytes, 192, 724);
        f32(bytes, 408 + 72, 2);
        f32(bytes, 632, 1);
        put(bytes, 640, 3);
        put(bytes, 680, 1000 - 624);
        put(bytes, 780, 1);
        put(bytes, 784, 944 - 724);
        put(bytes, 792, 1);
        put(bytes, 796, 1);
        put(bytes, 880, 936 - 724);
        f32(bytes, 936, 1);
        bytes[1001] = 4;
        put(bytes, 1004, 6, 2);
        bytes[1010] = 2;
        bytes[1011] = 3;
        put(bytes, 1014, 10, 2);
        auto entries = inspect_studio_animations(bytes);
        check(entries.size() == 1 && entries[0].blocker.empty(), "native TF1 seq212/anim100 profile");
        auto clip = load_studio_animation(bytes, skeleton, 0);
        check(std::abs(sample_animation(*clip, .5, false).local[0].position[0] - 13) < 1e-5 &&
                  std::abs(sample_animation(*clip, 2, false).local[0].position[0] - 23) < 1e-5,
              "native TF1 classic RLE position scale/interpolation");
        put(bytes, 636, 0x40);
        check(!inspect_studio_animations(bytes)[0].blocker.empty(),
              "TF1 frame compression blocked entry preserves geometry");
        put(bytes, 636, 0);
        put(bytes, 676, 1);
        check(!inspect_studio_animations(bytes)[0].blocker.empty(),
              "TF1 external ANI blocked entry preserves geometry");
    }
    {
        // The rig supplies the bone count when no modifier table ends the weight list, as in older Blender exports.
        auto bytes = fixture();
        put(bytes, 184, 0);
        check(inspect_animation(bytes).bones == 0, "unknown bone count is not guessed");
        auto clip = load_animation(bytes, skeleton);
        check(animation_info(*clip).bones == 1, "bone count from the rig");
        check(std::abs(sample_animation(*clip, .25, false).local[0].position[0] - 8) < 1e-5, "same pose");
        // Another table between the weights and the modifiers.
        put(bytes, 184, 400);
        check(animation_info(*load_animation(bytes, skeleton)).bones == 1, "closest table ends the weight list");
        auto larger = skeleton;
        larger.bones.push_back(skeleton.bones[0]);
        for (const unsigned modifiers : {0u, 212u, 400u})
        {
            put(bytes, 184, modifiers);
            bool rejected = false;
            try
            {
                (void)load_animation(bytes, larger);
            }
            catch (const Error &e)
            {
                rejected = std::string(e.what()).find("different bone counts") != std::string::npos;
            }
            check(rejected, "a rig with more bones than the weight list is rejected");
        }
    }
    // DP is now covered by native section/runtime fixtures; it is no longer an unsupported-profile rejection.
    for (unsigned mutation = 0; mutation < 3; ++mutation)
    {
        auto bytes = fixture();
        if (mutation == 0)
            bytes[293] = 0;
        if (mutation == 1)
            put(bytes, 282, 0x8000 | 2, 2);
        if (mutation == 2)
            put(bytes, 288, 0x9fff, 2);
        bool rejected = false;
        try
        {
            (void)load_animation(bytes, skeleton);
        }
        catch (const Error &)
        {
            rejected = true;
        }
        check(rejected, "invalid record/profile rejected");
    }
}
}
#ifdef RSR_ANIMATION_TEST_MAIN
int main(int argc, char **argv)
{
    try
    {
        rsr::test_animation_preview();
        std::cout << "animation fixtures PASS\n";
        if (argc > 1)
        {
            auto package = rsr::open_rpak(rsr::path_utf8(argv[1]));
            for (const auto &asset : package.assets)
                if (asset.type == "mdl_" && asset.version == 10 && asset.native_export)
                {
                    auto model = rsr::preview_model(package, asset);
                    if (model.bones.size() < 2)
                        continue;
                    for (const auto &sequence : package.assets)
                        if (sequence.type == "aseq" && sequence.version == 7)
                        {
                            try
                            {
                                auto info = rsr::inspect_animation(package, sequence);
                                if (info.bones != model.bones.size() || info.delta || info.frames < 2)
                                    continue;
                                auto clip = rsr::load_animation(package, sequence, model);
                                auto first = rsr::sample_animation(*clip, 0, false);
                                auto later = rsr::sample_animation(*clip, std::min(.25, info.duration * .5), false);
                                double motion = 0;
                                for (std::size_t i = 0; i < first.world.size(); ++i)
                                    for (unsigned c = 0; c < 12; ++c)
                                        motion =
                                            std::max(motion, double(std::abs(first.world[i][c] - later.world[i][c])));
                                if (motion < .00001)
                                    continue;
                                std::cout << "genuine=" << info.name << " model=" << model.name
                                          << " bones=" << info.bones << " frames=" << info.frames << " fps=" << info.fps
                                          << " motion=" << motion << "\n";
                                return 0;
                            }
                            catch (const rsr::Error &)
                            {
                            }
                        }
                }
            throw rsr::Error("No matching moving representative found");
        }
        return 0;
    }
    catch (const std::exception &e)
    {
        std::cerr << e.what() << "\n";
        return 1;
    }
}
#endif
