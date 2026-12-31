#include "formats/efct.hpp"
#include "formats/efct_program_internal.hpp"
#include <cmath>
#include <cstring>
#include <functional>
#include <limits>
#include <set>
#include <variant>
#include <string_view>

namespace rsr
{
namespace
{
// Fixture: one native S3 EFCT2 element (finite burst defaults) with a small set of
// real operator records (prefix/payload bytes captured from shipped effects).
constexpr std::string_view BurstHeaderHex =
    "b901000068f90000ef6ae33a8cad6aa952d9cec5dadd44f500000000000000000000000000000000000000000000000000000000000000000100000000000000b901000018fb00002d0000000000000001000000000000002d00000000000000000020c1000020c1000020c10000204100002041000020410000000000000000b9010000a5f80000010000000000000001000000000000000100000000000000ffffffff0000a0406b9bfcff0000803f000000000000000000000000000000000000803f00000000000000000000000000000000cdcccc3d000000000000000000000000ffffffffffffffff0050c3470000000000000000000000410000000000010100080000000000000000000000000000000000000000000000286b6e4e0000000000010000000000000000000000000000000000000000484401000000";
struct Profile
{
    const char *name;
    std::size_t group;
    const char *prefix;
    const char *payload;
};
const Profile Profiles[] = {
    {"Radius Random", 0,
     "00001800000060007000900000000000fe93eb26eb9905546cca1ad4a0d60c200000000000000000000000000000000000000000000000000000000000000000000000000000803f0000803f000000000000803f0000803fffffffff0000000001000000000000000000000000000000",
     "0000fa440000fa440000803f00000000000000000000803f"},
    {"Lifetime Random", 0,
     "01000c0000006000700080000000000093d77d0adc7486cf9a5a7d46c45760560000000000000000000000000000000000000000000000000000000000000000000000000000803f0000803f000000000000803f0000803fffffffff0000000001000000000000000000000000000000",
     "cdcccc3dcdcccc3d0000803f"},
    {"Position Within Sphere Random", 0,
     "02005400000060007000d000000000005112abfd1037e5f55cd7d23628ddf2f90000000000000000000000000000000000000000000000000000000000000000000000000000803f0000803f000000000000803f0000803fffffffff0000000001000000000000000000000000000000",
     "00000000000000000000803f0000803f0000803f00000000000000000000000000000000ffffffff00000000000000000000803f0000000000000000000000000000000000000000000000000000000000000000"},
    {"Movement Basic", 1,
     "03001400000000006000800000000000876fc631fea610c873d8a78b972b539b0000000000000000000000000000000000000000000000000000000000000000000000000000803f0000803f000000000000803f0000803fffffffff00000000",
     "0000000000000000000000000000000003000000"},
    {"Lifespan Decay", 1,
     "04000100000000006000700000000000fba09736843898be1f19b85a3dccbbf50000000000000000000000000000000000000000000000000000000000000000000000000000803f0000803f000000000000803f0000803fffffffff00000000",
     "00"},
    {"render_animated_sprites", 2,
     "0500440060000000a000f00000000000b0576e09aab95ce8efb69def008cce840000000000000000000000000000000000000000000000000000000000000000000000000000803f0000803f000000000000803f0000803fffffffff00000000000000000000803f000000000000803f0000803f0000803f000000000000803f0000000000000000000000000000000001000000cdcc4c3effffffff00000000",
     "6666a63f0000000000000000000000000000803f0000000002000000000000000000c841ffffffff0000000000000000ffffffffffffffff00000000000100000000803f"},
    {"emit_instantaneously", 3,
     "060030000000000060009000000000001c8d7929baf284b6781c12eecd2f36280000000000000000000000000000000000000000000000000000000000000000000000000000803f0000803f000000000000803f0000803fffffffff00000000",
     "00000000000080bfffffffff01000000ffffffffffffffff000000000000000000000000000000000000000000000000"}};
Bytes hex(std::string_view s)
{
    Bytes b;
    for (std::size_t i = 0; i + 1 < s.size(); i += 2)
    {
        auto n = [](char c) {
            return c >= 'a' ? c - 'a' + 10 : c - '0';
        };
        b.push_back(static_cast<std::uint8_t>(n(s[i]) * 16 + n(s[i + 1])));
    }
    return b;
}
void put(Bytes &b, std::size_t at, std::uint64_t value, unsigned size = 8)
{
    for (unsigned i = 0; i < size; ++i)
        b.at(at + i) = static_cast<std::uint8_t>(value >> (8 * i));
}
void text(Bytes &b, std::size_t at, std::string_view s)
{
    std::copy(s.begin(), s.end(), b.begin() + at);
    b.at(at + s.size()) = 0;
}
void pointer(Bytes &b, std::size_t field, std::size_t offset)
{
    put(b, field, 1, 4);
    put(b, field + 4, offset, 4);
}
void check(bool condition, std::string_view reason)
{
    if (!condition)
        throw Error("EFCT selftest: " + std::string(reason));
}
template <class F> void rejects(F fn, std::string_view reason)
{
    bool failed = false;
    try
    {
        fn();
    }
    catch (const std::exception &)
    {
        failed = true;
    }
    check(failed, reason);
}
Package fixture()
{
    Package p;
    p.format = "rpak";
    p.version = 8;
    p.storage = rsr::fixture_storage(8192, std::uint8_t(0));
    p.segments = {{0, 16}, {16, 8176}};
    Asset a;
    a.type = "efct";
    a.version = 2;
    a.guid = 0xabc;
    a.header = {0, 16};
    p.assets.push_back(a);
    auto &b = rsr::fixture_bytes(p.storage);
    pointer(b, 0, 0);
    put(b, 8, 1);
    pointer(b, 16, 512);
    pointer(b, 24, 64);
    put(b, 32, 1);
    pointer(b, 40, 600);
    put(b, 48, 7);
    const auto header = hex(BurstHeaderHex);
    std::copy(header.begin(), header.end(), b.begin() + 80);
    pointer(b, 80, 512);
    put(b, 80 + 0x28, 0);
    put(b, 80 + 56, 1);
    pointer(b, 80 + 64, 544);
    pointer(b, 80 + 128, 576);
    text(b, 16 + 512, "test_effect");
    text(b, 16 + 544, "material/test.rpak");
    text(b, 16 + 576, "test_fallback");
    std::array<unsigned, 6> group_count{};
    unsigned index = 0;
    std::size_t op_at = 2048;
    for (const auto &profile : Profiles)
    {
        pointer(b, 16 + 600 + index * 8, 1024 + index * 64);
        text(b, 16 + 1024 + index * 64, profile.name);
        const auto prefix = hex(profile.prefix), payload = hex(profile.payload);
        const auto group = profile.group, table = 768 + group * 32;
        pointer(b, 80 + 0x140 + group * 16, table);
        pointer(b, 16 + table + group_count[group]++ * 8, op_at);
        std::copy(prefix.begin(), prefix.end(), b.begin() + 16 + op_at);
        std::copy(payload.begin(), payload.end(), b.begin() + 16 + op_at + prefix.size());
        put(b, 16 + op_at, index, 2);
        op_at += 256;
        ++index;
    }
    for (unsigned g = 0; g < 6; ++g)
        put(b, 80 + 0x148 + g * 16, group_count[g]);
    return p;
}
}
void test_efct()
{
    auto p = fixture();
    auto d = inspect_efct(p, p.assets[0]);
    check(d.name == "test_effect" && d.elements.size() == 1, "serialized page pointer inspection");
    check(d.elements[0].fallback == "test_fallback", "fallback effect name");
    check(d.elements[0].groups[0].size() == 3 && d.elements[0].groups[0][0].name == "Radius Random",
          "dictionary/group mapping");
    check(d.elements[0].groups[0][0].prefix.size() == 112 && d.elements[0].groups[0][0].payload.size() == 24,
          "prefix/payload exact boundaries");
    auto admitted = compile_efct(d);
    check(bool(admitted.program) && admitted.blocker.empty(),
          "known single-particle native profile reported partial or rejected");
    const auto info = efct_program_info(*admitted.program);
    check(!info.materials_resolved && info.layers.size() == 1 && info.layers[0].material == "material/test.rpak",
          "CPU compile falsely claimed material readiness");
    const auto state = sample_efct(*admitted.program, .05);
    check(state.particles.size() == 1, "known lifetime sample particle count");
    check(state.particles[0].radius == 2000 && state.particles[0].center == std::array<float, 3>{0, 0, 0},
          "sample mapping changed authored radius/position");
    check(sample_efct(*admitted.program, .2).particles.empty(), "expired particle remained alive");
    // A clock that adds up rounded frame times stands a hair after a tick; that rest is not a step of its own.
    for (const double rest : {2e-7, 9e-7})
    {
        const auto frame = EfctNative::Evaluate(*admitted.program->native, 6 * EfctNative::Step + rest, 0);
        check(frame.layers.size() == 1 && frame.layers[0].particles.size() == 1 &&
                  frame.layers[0].particles[0].currentDt > EfctNative::Step / 2,
              "the rounding of the clock became a step");
    }
    p.storage.reset();
    check(sample_efct(*admitted.program, .05).particles.size() == 1 && d.elements[0].name == "test_effect",
          "definition/program depend on package storage lifetime");
    rejects([&] { sample_efct(*admitted.program, -1); }, "negative sample time accepted");
    rejects([&] { sample_efct(*admitted.program, std::numeric_limits<double>::infinity()); },
            "nonfinite time accepted");
    const auto times = efct_sample_times(*admitted.program);
    check(!times.empty() && times.front() == 0 && std::is_sorted(times.begin(), times.end()),
          "deterministic bounded sample schedule");
    check(admitted.runtime == "native" && info.runtime == "native" && info.runtime_status.empty(),
          "single EFCT core is not the native runtime");
    // Names with no native class in their group: the engine loader skips the
    // record silently, so the runtime drops it at load (info count only, not partial).
    d.elements[0].groups[0][0].name = "unimplemented initializer";
    {
        const auto native = compile_efct(d);
        check(bool(native.program) && native.runtime == "native" && native.blocker.empty() &&
                  efct_program_info(*native.program).dropped_at_load == 1,
              "record without a native class was not dropped at load");
        check(efct_program_info(*native.program).runtime == "native" &&
                  efct_program_info(*native.program).layers.size() == 1,
              "partial program lost its sprite layer");
        check(sample_efct(*native.program, .05).particles.size() == 1,
              "partial program did not emit the authored particle");
    }
    d.elements[0].header.resize(8);
    check(!compile_efct(d).program, "truncated public header admitted");
    for (const auto [at, value, size] : std::vector<std::array<unsigned, 3>>{{8, 2, 8},
                                                                             {32, 0, 8},
                                                                             {32, 1025, 8},
                                                                             {48, 65536, 8},
                                                                             {4, 8170, 4},
                                                                             {28, 8000, 4},
                                                                             {80 + 0x28, 16385, 8},
                                                                             {80 + 0x148, 65536, 8},
                                                                             {16 + 2048, 7, 2},
                                                                             {16 + 2048 + 8, 8, 2},
                                                                             {16 + 2048 + 10, 16, 2}})
    {
        auto q = fixture();
        put(rsr::fixture_bytes(q.storage), at, value, size);
        rejects([&] { inspect_efct(q, q.assets[0]); }, "malformed declared array, PagePtr or operator accepted");
    }
    {
        auto q = fixture();
        pointer(rsr::fixture_bytes(q.storage), 80 + 0x18, 4500);
        put(rsr::fixture_bytes(q.storage), 80 + 0x28, 1);
        put(rsr::fixture_bytes(q.storage), 16 + 4500, 0, 4);
        put(rsr::fixture_bytes(q.storage), 16 + 4508, 1, 4);
        rejects([&] { inspect_efct(q, q.assets[0]); }, "invalid child index accepted");
        put(rsr::fixture_bytes(q.storage), 16 + 4508, 0, 4);
        put(rsr::fixture_bytes(q.storage), 16 + 4500, 0x7fc00000, 4);
        rejects([&] { inspect_efct(q, q.assets[0]); }, "nonfinite child time accepted");
    }
    {
        auto q = fixture();
        pointer(rsr::fixture_bytes(q.storage), 16, 8172);
        std::fill(rsr::fixture_bytes(q.storage).end() - 4, rsr::fixture_bytes(q.storage).end(), std::uint8_t('x'));
        rejects([&] { inspect_efct(q, q.assets[0]); }, "unterminated page-boundary string accepted");
    }
}
}
