// Particle effects above 1023 and 2047: the game's own code that writes a networked number and reads it back, with the
// bits of each field before and after the patch. The executable is mapped, never started.
// Usage: particle_effect_names_tests <r5apex.exe>
#include "../plugins/engine_capacity/particle_effect_names.hpp"
#include <cstdio>
#include <string>
using resource::assettracker::ParticleEffectNames;
namespace native = resource::assettracker::native;
namespace
{
int failures = 0;
void check(bool ok, const std::string &what)
{
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    failures += !ok;
}
void write(std::uintptr_t address, const void *data, std::size_t size)
{
    DWORD old;
    native::Need(VirtualProtect(reinterpret_cast<void *>(address), size, PAGE_EXECUTE_READWRITE, &old) != 0,
                 "VirtualProtect");
    std::memcpy(reinterpret_cast<void *>(address), data, size);
}
// The game's bit buffers, as far as the 2 functions use them
struct Writer
{
    std::uint32_t *data;
    std::int32_t bytes, bits, at;
    bool overflow;
};
struct Reader
{
    void *unused;
    bool overflow;
    std::uint64_t unused2[2];
    std::uint32_t word;
    std::int32_t left;
    const std::uint32_t *next, *end;
};
static_assert(offsetof(Writer, at) == 0x10 && offsetof(Reader, word) == 0x20 && offsetof(Reader, end) == 0x30);
// Sends an effect through a field and returns what arrives. `at`: the bit where the field starts in the message.
std::int32_t send(std::uintptr_t host, const unsigned char *prop, std::int32_t effect, int at)
{
    using Encode = std::int64_t (*)(int, int type, int flags, int bits, const void *value, const void *old, Writer *);
    using Decode = void (*)(void *, const void *prop, Reader *, std::int32_t *out);
    std::uint32_t data[8]{};
    Writer writer{data, sizeof(data), sizeof(data) * 8, at, false};
    const int bits = native::Read32(prop + 4);
    reinterpret_cast<Encode>(host + 0x3384e0)(0, native::Read32(prop), native::Read32(prop + 0x58), bits, &effect,
                                              nullptr, &writer);
    native::Need(writer.at == at + bits && !writer.overflow, "the game wrote another number of bits");
    Reader reader{};
    reader.word = data[0] >> at;
    reader.left = 32 - at;
    reader.next = data + 1;
    reader.end = data + std::size(data);
    std::int32_t out = -1;
    reinterpret_cast<Decode>(host + 0x216960)(nullptr, prop, &reader, &out);
    return out;
}
// The first effect that arrives as another one
std::int32_t firstWrong(std::uintptr_t host, const unsigned char *prop, std::int32_t count)
{
    for (std::int32_t effect = 0; effect < count; ++effect)
        for (int at = 0; at < 32; ++at)
            if (send(host, prop, effect, at) != effect)
                return effect;
    return count;
}
}
int main(int argc, char **argv)
try
{
    if (argc < 2)
        return 2;
    const auto host = native::Address(LoadLibraryExA(argv[1], nullptr, DONT_RESOLVE_DLL_REFERENCES));
    native::Need(host != 0, "cannot map the executable");
    static ParticleEffectNames effects;
    const auto refused = [&] {
        try
        {
            effects.Prepare(host);
        }
        catch (const std::exception &)
        {
            effects.DiscardUnpublished();
            return true;
        }
        effects.DiscardUnpublished();
        return false;
    };
    // The table that the server makes right there is the one with this name.
    const auto *load = reinterpret_cast<const unsigned char *>(host + 0xd587dd);
    const auto *lea = load - 14; // lea r8,[name]
    const bool named = lea[0] == 0x4c && lea[1] == 0x8d && lea[2] == 0x05 &&
                       !std::strcmp(reinterpret_cast<const char *>(lea + 7 + native::Read32(lea + 3)),
                                    "ParticleEffectNames");
    check(named, "the size belongs to ParticleEffectNames");

    // The game sets up the network fields when it starts, so the mapped file has none.
    check(refused(), "fields that are not set up are refused");
    const auto number = [&](const ParticleEffectNames::Field &field, std::size_t at, std::int32_t value) {
        write(host + field.rva + at, &value, 4);
    };
    for (auto &field : ParticleEffectNames::fields)
    {
        const char *name = field.name.data();
        number(field, 4, field.bits);
        write(host + field.rva + 0x40, &name, sizeof(name));
        number(field, 0x48, 4);
        number(field, 0x78, field.offset);
        number(field, 0x80, -1);
    }
    check(!refused(), "the game's own code and fields are accepted");
    for (auto &field : ParticleEffectNames::fields)
    {
        const std::string name(field.name);
        number(field, 0x80, 12);
        check(refused(), name + ": refused when the game already counted it");
        number(field, 0x80, -1);
        number(field, 4, field.bits + 1);
        check(refused(), name + ": refused with other bits");
        number(field, 4, field.bits);
        number(field, 0x58, 1);
        check(refused(), name + ": refused when it is unsigned");
        number(field, 0x58, 0);
    }
    // Another executable: 1 changed byte in any place is enough, and nothing is written.
    unsigned accepted = 0;
    for (const auto &[rva, size] : {std::pair{0xd587dd, 6}, {0x25e6e3, 5}, {0x25e78f, 6}})
        for (int i = 0; i < size; ++i)
        {
            const auto stock = *reinterpret_cast<const unsigned char *>(host + rva + i);
            const unsigned char other = stock ^ 1;
            write(host + rva + i, &other, 1);
            accepted += !refused();
            write(host + rva + i, &stock, 1);
        }
    check(!accepted, "other code is refused");

    // The game fills this when it starts: for a number of `bits` at bit `at` of a word, the bits around it.
    for (unsigned at = 0; at < 32; ++at)
        for (unsigned bits = 0; bits < 33; ++bits)
        {
            const auto keep = static_cast<std::uint32_t>(~(((std::uint64_t(1) << bits) - 1) << at));
            write(host + 0xd40d6a0 + (at * 33 + bits) * 4, &keep, 4);
        }
    constexpr auto names = std::int32_t(ParticleEffectNames::names);
    const auto prop = [&](const ParticleEffectNames::Field &field) {
        return reinterpret_cast<const unsigned char *>(host + field.rva);
    };
    for (auto &field : ParticleEffectNames::fields)
        check(firstWrong(host, prop(field), names) == 1 << (field.bits - 1),
              "unpatched " + std::string(field.name) + ": wrong effect from " +
                  std::to_string(firstWrong(host, prop(field), names)));
    const auto patches = effects.Prepare(host);
    for (auto &patch : patches)
        write(patch.address, patch.after.data(), patch.after.size());
    check(!effects.Active(), "not active before it is published");
    effects.Publish();
    check(effects.Active(), "patch is in place");
    check(native::Read32(load + 2) == names, "the table has room for " + std::to_string(names) + " names");
    for (auto &field : ParticleEffectNames::fields)
    {
        check(firstWrong(host, prop(field), names) == names,
              "patched " + std::string(field.name) + ": all " + std::to_string(names) + " effects arrive");
        check(send(host, prop(field), -1, 5) == -1, "patched " + std::string(field.name) + ": -1 stays -1");
    }
    std::printf(failures ? "%d failed\n" : "all passed\n", failures);
    return failures != 0;
}
catch (const std::exception &e)
{
    std::printf("FAIL %s\n", e.what());
    return 1;
}
