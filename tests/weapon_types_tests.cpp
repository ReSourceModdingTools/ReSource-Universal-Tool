// Weapon types above 255: the game's own code that takes a slot of the mod inventory apart and puts it together, before
// and after the patch, for every weapon type. The executable is mapped, never started.
// Usage: weapon_types_tests <r5apex.exe>
#include "../plugins/engine_capacity/weapon_types.hpp"
#include <algorithm>
#include <cstdio>
#include <iterator>
#include <string>
#include <utility>
using resource::assettracker::WeaponTypes;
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
enum Register { rax, rcx, rdx, rbx, rsp, rbp, rsi, rdi, r8, r9, r10, r11, r12, r13, r14, r15 };
// The registers before and after a piece of the game's code, and the 32 bits it reads at [rsp+80].
struct State
{
    std::uint64_t reg[16];
    std::uint32_t slot, exit;
};
// Runs game code from any instruction to one of the exits. An exit is where the piece ends.
class Runner
{
  public:
    explicit Runner(std::uintptr_t host) : host_(host), page_(native::AllocateNear(host, size)), code_(page_, size)
    {
        native::Need(page_ != nullptr, "no memory near the image");
        DWORD old;
        native::Need(VirtualProtect(page_, size, PAGE_EXECUTE_READWRITE, &old) != 0, "VirtualProtect");
        code_.Bytes({0x53, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x81, 0xec});
        code_.U32(0x208);
        code_.Bytes({0x48, 0x89, 0x94, 0x24, 0x00, 0x01, 0x00, 0x00}); // mov [rsp+100],rdx: state
        code_.Bytes({0x48, 0x89, 0x8c, 0x24, 0x10, 0x01, 0x00, 0x00}); // mov [rsp+110],rcx: entry
        code_.Bytes({0x8b, 0x82, 0x80, 0x00, 0x00, 0x00});             // mov eax,[rdx+80]
        code_.Bytes({0x89, 0x84, 0x24, 0x80, 0x00, 0x00, 0x00});       // mov [rsp+80],eax
        code_.Bytes({0x48, 0x89, 0xd0});                               // mov rax,rdx
        All(0x8b);
        code_.Bytes({0x48, 0x8b, 0x00});                               // mov rax,[rax]
        code_.Bytes({0xff, 0xa4, 0x24, 0x10, 0x01, 0x00, 0x00});       // jmp [rsp+110]
    }
    void Exit(std::uintptr_t rva)
    {
        unsigned char jump[5] = {0xe9};
        const auto value = native::Relative(code_.Here(), host_ + rva + 5);
        std::memcpy(jump + 1, &value, 4);
        write(host_ + rva, jump, 5);
        code_.Bytes({0x48, 0x89, 0x84, 0x24, 0x08, 0x01, 0x00, 0x00}); // mov [rsp+108],rax
        code_.Bytes({0x48, 0x8b, 0x84, 0x24, 0x00, 0x01, 0x00, 0x00}); // mov rax,[rsp+100]
        All(0x89);
        code_.Bytes({0x48, 0x8b, 0x8c, 0x24, 0x08, 0x01, 0x00, 0x00}); // mov rcx,[rsp+108]
        code_.Bytes({0x48, 0x89, 0x08});                               // mov [rax],rcx
        code_.Bytes({0xc7, 0x80, 0x84, 0x00, 0x00, 0x00});             // mov dword[rax+84],<exit>
        code_.U32(std::uint32_t(rva));
        code_.Bytes({0x48, 0x81, 0xc4});
        code_.U32(0x208);
        code_.Bytes({0x41, 0x5f, 0x41, 0x5e, 0x41, 0x5d, 0x41, 0x5c, 0x5f, 0x5e, 0x5d, 0x5b, 0xc3});
    }
    void Run(std::uintptr_t rva, State &state) const
    {
        reinterpret_cast<void (*)(std::uintptr_t, State *)>(page_)(host_ + rva, &state);
    }

  private:
    void All(unsigned char opcode)
    {
        for (unsigned i = 1; i < 16; ++i)
            if (i != rsp)
            {
                code_.Bytes({static_cast<unsigned char>(0x48 | (i >> 3) << 2), opcode,
                             static_cast<unsigned char>(0x80 | (i & 7) << 3)});
                code_.U32(i * 8);
            }
    }
    static constexpr std::size_t size = 0x4000;
    std::uintptr_t host_;
    unsigned char *page_;
    native::Code code_;
};
std::uint64_t pointer(const void *p) { return native::Address(p); }

struct Slot
{
    std::uint32_t value;
    unsigned count() const { return value >> 24; }
};
constexpr unsigned any = 0xffffffff; // "no weapon", whatever its number is
struct Game
{
    const Runner &run;
    unsigned none;
    unsigned number(unsigned weapon) const { return weapon == any ? none : weapon; }

    // AddMod: true when the slot took it
    bool add(Slot &slot, unsigned mod, unsigned weapon) const
    {
        State s{};
        s.reg[rcx] = pointer(&slot);
        s.reg[r8] = mod;
        s.reg[r15] = number(weapon);
        s.reg[rdx] = slot.count();
        run.Run(slot.count() ? 0xdc68c7 : 0xdc690b, s);
        return s.exit == 0xdc6917;
    }
    Slot set(unsigned mod, unsigned weapon, unsigned count) const
    {
        static unsigned char player[0x6000];
        State s{};
        s.reg[r13] = pointer(player);
        s.reg[r8] = 7;
        s.reg[rsi] = mod;
        s.reg[r14] = number(weapon);
        s.reg[rdi] = count;
        s.reg[rbx] = 0x1234;
        run.Run(0xdc6fe0, s);
        Slot slot;
        std::memcpy(&slot, player + 0x5f2c + 7 * 4, 4);
        slot.value |= count << 24; // written after the exit
        native::Need(s.reg[rcx] == 0x1234 && s.reg[rbx] == 0x1234, "a register is lost in SetInventory");
        return slot;
    }
    // What script or a save gets: the mod, and the weapon, or `any` when none is written
    std::pair<unsigned, unsigned> get(Slot slot, bool client) const
    {
        const std::uintptr_t mod = client ? 0x85f499 : 0xbe86c2, weapon = client ? 0x85f4c0 : 0xbe86ef;
        const std::uintptr_t skip = client ? 0x85f515 : 0xbe8744;
        State s{};
        s.reg[rbx] = std::uint64_t(std::int64_t(std::int32_t(slot.value)));
        s.reg[rax] = pointer(names);
        run.Run(mod, s);
        const auto name = unsigned(s.reg[rdx]);
        State w{};
        w.slot = slot.value;
        w.reg[r14] = slot.value >> 16;
        run.Run(weapon, w);
        return {name, w.exit == skip ? any : unsigned(w.reg[rdx])};
    }
    std::pair<unsigned, unsigned> save(Slot slot) const
    {
        State s{};
        s.reg[rdi] = pointer(&slot);
        s.reg[rbx] = 0x1234;
        run.Run(0xd8f6f3, s);
        native::Need(s.reg[rcx] == 0x1234, "a register is lost in Save");
        const auto name = unsigned(s.reg[rax]);
        State w{};
        w.reg[rdi] = pointer(&slot);
        run.Run(0xd8f70f, w);
        return {name, w.exit == 0xd8f734 ? any : unsigned(w.reg[rdx])};
    }
    Slot restore(unsigned mod, unsigned weapon, unsigned count) const
    {
        Slot slot{0xcccccccc};
        State s{};
        s.reg[rbx] = pointer(&slot);
        s.reg[rbp] = 0x7fff;
        s.reg[rax] = count;
        run.Run(0xd8f79d, s);
        native::Need(unsigned(s.reg[rax]) == count, "the count is lost in Restore");
        s.reg[r9] = mod;
        run.Run(0xd8f843, s);
        if (weapon != any)
        {
            s.reg[rax] = weapon;
            run.Run(0xd8f87f, s);
        }
        return slot;
    }
    static inline std::uint64_t names[0x8000];
};
// Places in the whole program that still take weapon 255 for "no weapon" in the weapon field of an object: a comparison
// or a store with the number in the instruction, or with a register that got it shortly before.
std::string left(std::uintptr_t host)
{
    constexpr std::uint32_t fields[] = {0x11fc, 0x1590, 0x16a0, 0x1310, 0x12f8}; // loot and weapon: server, client
    constexpr std::uint32_t old = WeaponTypes::stockTypes - 1;
    constexpr std::size_t reach = 64;
    const auto at = [&](std::size_t offset) { return reinterpret_cast<const unsigned char *>(host + offset); };
    const auto u32 = [&](std::size_t offset) {
        std::uint32_t value;
        std::memcpy(&value, at(offset), 4);
        return value;
    };
    const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(at(u32(0x3c)));
    const auto text = *IMAGE_FIRST_SECTION(nt);
    std::string found;
    for (std::size_t i = text.VirtualAddress + reach, end = i + text.Misc.VirtualSize - 2 * reach; i < end; ++i)
    {
        const auto field = u32(i + 2);
        if (at(i)[1] >> 6 != 2 || std::find(std::begin(fields), std::end(fields), field) == std::end(fields))
            continue;
        const auto code = at(i)[0];
        bool bad = (code == 0x81 || code == 0xc7) && u32(i + 6) == old;
        if ((code == 0x39 || code == 0x3b || code == 0x89) && at(i)[-1] == 0x66)
            for (std::size_t back = i - reach; back < i; ++back)
                bad |= at(back)[0] == (0xb8 | (at(i)[1] >> 3 & 7)) && u32(back + 1) == old;
        if (bad)
        {
            char where[16];
            std::snprintf(where, sizeof(where), " %zx", i);
            found += where;
        }
    }
    return found;
}
// Every way through a slot gives back what went in.
unsigned wrong(const Game &game, unsigned weapons)
{
    unsigned bad = 0;
    const auto one = [&](unsigned mod, unsigned weapon) {
        const auto expected = std::make_pair(mod, weapon);
        const auto same = [&](Slot slot, unsigned count) {
            bad += slot.count() != count;
            bad += game.get(slot, false) != expected;
            bad += game.get(slot, true) != expected;
            bad += game.save(slot) != expected;
        };
        Slot slot{};
        bad += !game.add(slot, mod, weapon);
        same(slot, 1);
        bad += !game.add(slot, mod, weapon);
        same(slot, 2);
        // another weapon or mod does not go in the same slot
        for (const unsigned other : {0u, 1u, weapon ^ 1, weapon ^ 0x80, weapon ^ 0x100, any})
            if (other != weapon && (other < weapons || other == any))
                bad += game.add(slot, mod, other);
        bad += game.add(slot, mod ^ 1, weapon);
        same(slot, 2);
        same(game.set(mod, weapon, 3), 3);
        same(game.restore(mod, weapon, 4), 4);
    };
    for (unsigned mod : {0u, 1u, 255u, 256u, 4000u, 0x7ffdu})
    {
        for (unsigned weapon = 0; weapon < weapons; ++weapon)
            one(mod, weapon);
        one(mod, any);
    }
    return bad;
}
}
int main(int argc, char **argv)
try
{
    if (argc < 2)
        return 2;
    const auto host = native::Address(LoadLibraryExA(argv[1], nullptr, DONT_RESOLVE_DLL_REFERENCES));
    native::Need(host != 0, "cannot map the executable");
    // The game sets up the network fields when it starts, so the mapped file has none.
    struct Field
    {
        std::uintptr_t rva;
        std::uint32_t offset;
        const char *name;
    };
    const Field fields[] = {{0x2a35c110, 0x1590, "m_weaponNameIndex"},
                            {0x2a354a70, 0x1200, "m_weaponClassIndex"},
                            {0x2a356368, 0x34, "m_weaponClassIndex"}};
    static WeaponTypes weapons;
    const auto refused = [&] {
        try
        {
            weapons.Prepare(host);
        }
        catch (const std::exception &)
        {
            weapons.DiscardUnpublished();
            return true;
        }
        return false;
    };
    const auto number = [&](const Field &field, std::size_t at, std::int32_t value) {
        write(host + field.rva + at, &value, 4);
    };
    check(refused(), "fields that are not set up are refused");
    for (auto &field : fields)
    {
        number(field, 0, 0);
        number(field, 4, 8);
        write(host + field.rva + 0x40, &field.name, 8);
        number(field, 0x48, 4);
        number(field, 0x78, field.offset);
        number(field, 0x80, -1);
    }
    number(fields[2], 0x80, 12);
    check(refused(), "a field that the game already counted is refused");
    number(fields[2], 0x80, -1);
    // Another executable: 1 changed byte in any place is enough, and nothing is written.
    const auto places = weapons.Prepare(host);
    weapons.DiscardUnpublished();
    unsigned accepted = 0, bytes = 0;
    for (auto &place : places)
        for (std::size_t i = 0; i < place.before.size(); ++i, ++bytes)
        {
            const unsigned char other = place.before[i] ^ 1;
            write(place.address + i, &other, 1);
            accepted += !refused();
            weapons.DiscardUnpublished();
            write(place.address + i, &place.before[i], 1);
        }
    check(!accepted, "other code is refused: " + std::to_string(bytes) + " bytes in " + std::to_string(places.size()) +
                         " places");

    for (unsigned i = 0; i < 0x8000; ++i)
        Game::names[i] = i;
    Runner run(host);
    const auto patches = weapons.Prepare(host);
    for (const std::uintptr_t rva : {0xdc6917, 0xdc68dd, 0xdc6ff4, 0xbe86ca, 0xbe8705, 0xbe8744, 0x85f4a1, 0x85f4d6,
                                     0x85f515, 0xd8f6fa, 0xd8f722, 0xd8f734, 0xd8f7a7, 0xd8f84c, 0xd8f814})
        run.Exit(rva);
    const Game stock{run, 0xff};
    check(!wrong(stock, 255), "unpatched: 255 weapon types");
    check(wrong(stock, 256) != 0, "unpatched: not the 256th");
    check(!left(host).empty(), "unpatched: weapon 255 is \"no weapon\"");
    for (auto &patch : patches)
        write(patch.address, patch.after.data(), patch.after.size());
    weapons.Publish();
    check(weapons.Active(), "patch is in place");
    const auto places255 = left(host);
    check(places255.empty(), "patched: nothing in the program takes weapon 255 for \"no weapon\"" + places255);
    const Game more{run, WeaponTypes::none};
    check(!wrong(more, WeaponTypes::none), "patched: " + std::to_string(WeaponTypes::none) + " weapon types");
    const Slot empty{*reinterpret_cast<const std::uint32_t *>(host + 0xd8f895)};
    check(empty.count() == 0 && more.get(empty, false) == std::make_pair(0x7fffu, any), "an empty slot has no weapon");
    unsigned bits = 0;
    for (auto &field : fields)
        bits += *reinterpret_cast<const int *>(host + field.rva + 4);
    check(bits == 27, "the 3 network fields have 9 bits");
    std::printf(failures ? "%d failed\n" : "all passed\n", failures);
    return failures != 0;
}
catch (const std::exception &e)
{
    std::printf("FAIL %s\n", e.what());
    return 1;
}
