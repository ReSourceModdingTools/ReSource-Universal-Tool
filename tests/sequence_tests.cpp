#include "foundation/core.hpp"
#include "formats/sequence.hpp"

namespace rsr
{
std::string sequence_blocker(const Package &, const Asset &);
ExportResult export_sequence(const Package &, const Asset &);
namespace
{
// 64-bit value: writing an 8-byte field shifts by up to 56 bits, which is undefined for a 32-bit operand.
void put(Bytes &b, std::size_t at, std::uint64_t value, unsigned size = 4)
{
    for (unsigned i = 0; i < size; ++i)
        b[at + i] = static_cast<std::uint8_t>(value >> (8 * i));
}
void text(Bytes &b, std::size_t at, std::string_view value)
{
    std::copy(value.begin(), value.end(), b.begin() + at);
    b[at + value.size()] = 0;
}
void check(bool ok, std::string_view reason)
{
    if (!ok)
        throw Error("Sequence selftest: " + std::string(reason));
}
template <class F> void rejects(F action, std::string_view reason)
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
    check(failed, reason);
}
Package fixture(unsigned mode = 0)
{
    Package p;
    p.format = "rpak";
    p.version = 8;
    p.storage = rsr::fixture_storage(1024, std::uint8_t(0));
    p.segments.push_back({0, 1024});
    Asset a;
    a.index = 0;
    a.guid = 0x1234;
    a.type = "aseq";
    a.version = 7;
    a.header = {0, 48};
    a.name = "animseq/test.rseq";
    p.assets.push_back(a);
    auto &b = rsr::fixture_bytes(p.storage);
    put(b, 0, 0);
    put(b, 4, 128);
    put(b, 8, 0);
    put(b, 12, 64);
    text(b, 64, a.name);
    constexpr std::size_t s = 128, anim = 216;
    put(b, s + 4, mode ? 320 : 280);
    put(b, s + 56, 1);
    put(b, s + 60, 212);
    put(b, s + 68, 1);
    put(b, s + 72, 1);
    put(b, s + 156, 208);
    put(b, s + 184, 212);
    put(b, s + 208, 0x3f800000);
    put(b, s + 212, anim);
    put(b, s + anim + 4, 52);
    put(b, s + anim + 8, 0x41f00000);
    put(b, s + anim + 16, 1);
    text(b, s + 268, "take");
    if (mode)
    {
        put(b, s + anim + 12, 0x20000);
        put(b, s + anim + 32, 60);
        b[s + 276] = 1;
        if (mode == 1)
        {
            put(b, s + 278, 8, 2);
        }
        else
        {
            put(b, s + 278, 0x800e, 2);
            put(b, s + 284, 0x8004, 2);
            b[s + 288] = 0;
            b[s + 289] = 1;
            put(b, s + 290, 123, 2);
        }
    }
    text(b, s + (mode ? 320 : 280), "sequence");
    std::fill(b.begin() + s + (mode ? 332 : 292), b.end(), std::uint8_t(0xa5));
    return p;
}
}
void test_sequence()
{
    {
        auto p = fixture();
        auto &b = rsr::fixture_bytes(p.storage);
        std::fill(b.begin() + 128 + 292, b.end(), 0);
        const unsigned a = 128 + 216, r = 128 + 420, t = 128 + 556, section = 128 + 568;
        put(b, a + 16, 5);
        put(b, a + 36, 1);
        put(b, a + 40, r - a);
        put(b, r + 84, 1);
        put(b, r + 88, t + 8 - r);
        put(b, r + 92, 3);
        put(b, r + 100, 0x3f400000);
        put(b, r + 112, 0x3e800000);
        for (unsigned i = 0; i < 3; ++i)
            put(b, t + i * 4, section - r);
        put(b, section, 12, 2);
        put(b, section + 12, 0, 1);
        put(b, section + 13, 2, 1);
        put(b, section + 14, 731, 2);
        put(b, section + 16, 731, 2);
        check(sequence_blocker(p, p.assets[0]).empty(), "bounded S3 signed IK table and two-sample channel");
        const auto out = export_sequence(p, p.assets[0]);
        check(out.files[0].bytes.size() >= 586, "signed IK channel included in native extent");
        put(b, r + 88, 4);
        rejects([&] { export_sequence(p, p.assets[0]); }, "signed table cannot overlap header or precede buffer");
    }
    for (unsigned mode = 0; mode < 3; ++mode)
    {
        auto p = fixture(mode);
        const auto &a = p.assets[0];
        check(sequence_blocker(p, a).empty(), "valid declared graph blocked");
        const auto result = export_sequence(p, a);
        check(result.files.size() == 1 && result.files[0].path == a.name, "native route/one file");
        const auto expected = mode ? 332u : 292u;
        check(result.files[0].bytes.size() == expected, "reachable extent excludes unrelated page tail");
        check(std::equal(result.files[0].bytes.begin(), result.files[0].bytes.end(),
                         rsr::fixture_bytes(p.storage).begin() + 128),
              "relative offsets and native data bytes preserved");
    }
    {
        auto p = fixture();
        auto &b = rsr::fixture_bytes(p.storage);
        std::fill(b.begin() + 128 + 292, b.end(), std::uint8_t(0));
        put(b, 128 + 216 + 4, 184);
        text(b, 128 + 400, "later_animation_name");
        const auto result = export_sequence(p, p.assets[0]);
        check(result.files[0].bytes.size() == 424, "animation name after sequence label included");
    }
    {
        auto p = fixture();
        put(rsr::fixture_bytes(p.storage), 128 + 216, 0x260000);
        put(rsr::fixture_bytes(p.storage), 128 + 216 + 12, 0x20);
        put(rsr::fixture_bytes(p.storage), 128 + 216 + 48, 0x69746e61);
        check(sequence_blocker(p, p.assets[0]).empty(),
              "Unused baked base word and ANIM_ALLZEROS section bytes are not external animation ownership");
        check(!export_sequence(p, p.assets[0]).files.empty(), "Packed neutral descriptor must export");
    }
    {
        auto p = fixture();
        put(rsr::fixture_bytes(p.storage), 128 + 212, 0);
        check(sequence_blocker(p, p.assets[0]).empty(),
              "Zero blend offset is a native descriptorless sequence, not an animdesc at offset0");
        const auto native = export_sequence(p, p.assets[0]);
        check(!native.files.empty() && native.warnings.size() > 1,
              "Descriptorless native metadata is preserved with explicit playback limitation");
    }
    for (auto [offset, value] : std::vector<std::pair<unsigned, unsigned>>{{128 + 4, 0},
                                                                           {128 + 56, 2},
                                                                           {128 + 68, 0},
                                                                           {128 + 184, 207},
                                                                           {128 + 60, 1000},
                                                                           {128 + 216 + 16, 0},
                                                                           {128 + 216 + 20, 1},
                                                                           {128 + 64, 1}})
    {
        auto p = fixture();
        put(rsr::fixture_bytes(p.storage), offset, value);
        check(!sequence_blocker(p, p.assets[0]).empty(), "malformed graph accepted");
        rejects([&] { export_sequence(p, p.assets[0]); }, "malformed graph exported");
    }
    {
        auto p = fixture();
        rsr::fixture_bytes(p.storage).at(128 + 289) = 1;
        const auto output = export_sequence(p, p.assets[0]).files[0].bytes;
        check(output[289] == 0 && output[290] == 0 && output[291] == 0,
              "unclaimed package padding copied into standalone file");
    }
    {
        auto p = fixture();
        p.segments[0].size = 128 + 289;
        const auto output = export_sequence(p, p.assets[0]).files[0].bytes;
        check(output.size() == 292 && output.back() == 0, "standalone padding incorrectly requires package tail bytes");
    }
    {
        auto p = fixture(2);
        put(rsr::fixture_bytes(p.storage), 128 + 278, 0x8000, 2);
        rejects([&] { export_sequence(p, p.assets[0]); }, "zero-size bone record accepted");
    }
    {
        auto p = fixture(2);
        rsr::fixture_bytes(p.storage).at(128 + 289) = 0;
        rejects([&] { export_sequence(p, p.assets[0]); }, "zero-coverage RLE accepted");
    }
    {
        auto p = fixture(2);
        put(rsr::fixture_bytes(p.storage), 128 + 284, 0x8010, 2);
        rejects([&] { export_sequence(p, p.assets[0]); }, "RLE pointer outside record accepted");
    }
    {
        auto p = fixture();
        p.assets[0].header.size = 56;
        const auto native = export_sequence(p, p.assets[0]);
        check(native.files.size() == 1 && native.files[0].path == "animseq/test.rseq",
              "Proven ASEQ7.1 header56 with empty extension must export neutral metadata");
        p.assets[0].header.size = 55;
        rejects([&] { export_sequence(p, p.assets[0]); }, "Unknown ASEQ7 header size accepted");
    }
    {
        auto p = fixture();
        p.assets[0].streaming_offset = 4096;
        rejects([&] { export_sequence(p, p.assets[0]); }, "external stream silently omitted");
    }
    {
        auto p = fixture();
        text(rsr::fixture_bytes(p.storage), 64, "../escape.rseq");
        rejects([&] { export_sequence(p, p.assets[0]); }, "unsafe route accepted");
    }
    {
        auto p = fixture();
        auto foreign = p.assets[0];
        foreign.guid++;
        rejects([&] { export_sequence(p, foreign); }, "foreign asset identity accepted");
    } // Native later headers remain their actual versions; extension bytes and
    // contextual allocations must never be inferred from arbitrary page tails.
    for (unsigned version : {7u, 8u, 10u})
    {
        auto p = fixture();
        auto &a = p.assets[0];
        a.version = version;
        a.header.size = version == 7 ? 56 : 64;
        auto &b = rsr::fixture_bytes(p.storage);
        std::fill(b.begin() + 128 + 268, b.begin() + 128 + 360, 0);
        put(b, 128 + 4, 340);
        text(b, 128 + 340, "sequence");
        put(b, 128 + 216 + 4, 92);
        text(b, 128 + 308, "take");
        put(b, 28, 8);
        put(b, version == 7 ? 52 : 60, 800);
        for (unsigned i = 0; i < 8; ++i)
            b[800 + i] = std::uint8_t(i + 1);
        auto out = export_sequence(p, a);
        check(out.files.size() == 2 && out.files[1].path == "animseq/test.rseq_extn" &&
                  out.files[1].bytes == Bytes({1, 2, 3, 4, 5, 6, 7, 8}),
              "later legacy native extension not preserved");
        put(b, version == 7 ? 52 : 60, 1020);
        rejects([&] { export_sequence(p, a); }, "extension crossed owning page");
    }
    {
        auto p = fixture(2);
        auto &a = p.assets[0];
        auto &b = rsr::fixture_bytes(p.storage);
        put(b, 128 + 184, 0); // Native writer omits the empty activity-modifier array.
        rejects([&] { export_sequence(p, a); }, "unbound absent modifier list guessed weight count");
        SequenceExportContext context;
        context.bone_count = 1;
        check(!export_sequence(p, a, context).files[0].bytes.empty(),
              "declared rig context failed with absent modifiers");
        put(b, 128 + 184, 400); // Other arrays may intervene after the weight list.
        check(!export_sequence(p, a, context).files[0].bytes.empty(),
              "weight extent incorrectly derived from modifier offset");
        context.bone_count = 65536;
        rejects([&] { export_sequence(p, a, context); }, "unbounded contextual bone count accepted");
        context.bone_count = 1;
        put(b, 128 + 156, 1020);
        rejects([&] { export_sequence(p, a, context); }, "contextual weights crossed Studio bounds");
    }
    {
        auto p = fixture(2);
        put(rsr::fixture_bytes(p.storage), 128 + 184, 0);
        Asset rig;
        rig.index = 1;
        rig.guid = 0x5678;
        rig.type = "arig";
        rig.version = 4;
        rig.header = {512, 40};
        p.assets.push_back(rig);
        auto &b = rsr::fixture_bytes(p.storage);
        put(b, 512, 0);
        put(b, 516, 600);
        put(b, 532, 1);
        put(b, 536, 0);
        put(b, 540, 900);
        put(b, 600, 0x54534449);
        put(b, 604, 54);
        put(b, 760, 1);
        put(b, 900, 0x1234, 8);
        check(!export_sequence(p, p.assets[0]).files[0].bytes.empty(),
              "local ARIG reference failed to supply weight count");
        put(b, 760, 65536);
        rejects([&] { export_sequence(p, p.assets[0]); }, "invalid owning rig bone count accepted");
    }
    for (unsigned version : {11u, 12u, 13u, 14u, 16u})
    {
        auto p = fixture();
        auto &a = p.assets[0];
        a.version = version;
        a.header.size = 64;
        auto &b = rsr::fixture_bytes(p.storage);
        std::fill(b.begin() + 128, b.end(), 0);
        constexpr unsigned s = 128;
        put(b, s, 192, 2);
        text(b, s + 192, "compact");
        put(b, s + 40, 1, 2);
        put(b, s + 42, 124, 2);
        put(b, s + 82, 116, 2);
        b[s + 84] = b[s + 85] = 1;
        put(b, s + 96, 120, 2);
        put(b, s + 124, 128, 2);
        put(b, s + 128 + 8, 1);
        put(b, s + 128 + 12, 56, 2);
        text(b, s + 184, "take");
        auto out = export_sequence(p, a);
        check(out.files.size() == 1 && out.files[0].bytes.size() == 200,
              "compact descriptor exact reachable metadata extent");
        check(out.files[0].bytes[0] == 192, "compact data relabeled as legacy descriptor");
        put(b, s + 82, 1, 2);
        rejects([&] { export_sequence(p, a); }, "sentinel weight list guessed without rig");
        SequenceExportContext c;
        c.bone_count = 1;
        c.studio_allocation = {s, 200};
        check(export_sequence(p, a, c).files[0].bytes.size() == 200,
              "contextual rig/declared native allocation rejected");
        c.studio_allocation = {s + 1, 200};
        rejects([&] { export_sequence(p, a, c); }, "contextual allocation does not start at native pointer");
    }
}
}
