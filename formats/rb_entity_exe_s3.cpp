#include "foundation/rb_entity_exe_s3.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

namespace rsr::map
{
namespace
{
using u8 = std::uint8_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

struct Section
{
    u64 va, size;
    std::size_t raw, raw_size;
    bool code, writable;
};

struct Image
{
    std::vector<u8> data;
    std::vector<Section> sections;
    std::vector<std::pair<u64, u64>> functions; // unwind table, ascending
    u64 base{};
    u32 timestamp{}, image_size{};

    template <class T> T file(std::size_t at) const
    {
        T v{};
        if (at > data.size() || data.size() - at < sizeof v)
            throw std::runtime_error("The game executable is truncated");
        std::memcpy(&v, data.data() + at, sizeof v);
        return v;
    }
    explicit Image(const std::filesystem::path &path)
    {
        std::ifstream f(path, std::ios::binary);
        if (!f)
            throw std::runtime_error("Cannot read the game executable");
        f.seekg(0, std::ios::end);
        data.resize(std::size_t(f.tellg()));
        f.seekg(0);
        f.read(reinterpret_cast<char *>(data.data()), std::streamsize(data.size()));
        const std::size_t pe = file<u32>(0x3c);
        if (file<std::uint16_t>(0) != 0x5a4d || file<u32>(pe) != 0x4550 || file<std::uint16_t>(pe + 24) != 0x20b)
            throw std::runtime_error("The game executable is not a 64-bit PE image");
        timestamp = file<u32>(pe + 8);
        base = file<u64>(pe + 24 + 24);
        image_size = file<u32>(pe + 24 + 56);
        const std::size_t table = pe + 24 + file<std::uint16_t>(pe + 20);
        for (std::size_t i = 0; i < file<std::uint16_t>(pe + 6); ++i)
        {
            const auto at = table + 40 * i;
            const u32 vsize = file<u32>(at + 8), rva = file<u32>(at + 12), rsize = file<u32>(at + 16),
                      raw = file<u32>(at + 20), flags = file<u32>(at + 36);
            if (raw > data.size())
                continue;
            sections.push_back({base + rva, std::max(vsize, rsize), raw, std::min<std::size_t>(rsize, data.size() - raw),
                                (flags & 0x20000000u) != 0, (flags & 0x80000000u) != 0});
        }
        const u64 unwind = base + file<u32>(pe + 24 + 112 + 3 * 8), bytes = file<u32>(pe + 24 + 112 + 3 * 8 + 4);
        for (u64 at = 0; at + 12 <= bytes; at += 12)
            if (const auto *p = at_va(unwind + at, 12))
            {
                u32 a, b;
                std::memcpy(&a, p, 4);
                std::memcpy(&b, p + 4, 4);
                if (a && b > a)
                    functions.emplace_back(base + a, base + b);
            }
        std::sort(functions.begin(), functions.end());
    }
    const Section *section(u64 va) const
    {
        for (const auto &s : sections)
            if (va >= s.va && va - s.va < s.size)
                return &s;
        return nullptr;
    }
    const u8 *at_va(u64 va, std::size_t n) const
    {
        const auto *s = section(va);
        const auto at = s ? va - s->va : 0;
        return s && at < s->raw_size && s->raw_size - at >= n ? data.data() + s->raw + at : nullptr;
    }
    bool code(u64 va) const
    {
        const auto *s = section(va);
        return s && s->code;
    }
    bool writable(u64 va) const
    {
        const auto *s = section(va);
        return s && s->writable && !s->code;
    }
    // End of the function holding va; fragments that follow without a gap belong to it.
    u64 function_end(u64 va) const
    {
        auto i = std::upper_bound(functions.begin(), functions.end(), std::pair{va, ~u64{}});
        if (i == functions.begin())
            return va;
        --i;
        auto end = i->second;
        if (va >= end)
            return va;
        while (++i != functions.end() && i->first == end)
            end = i->second;
        return end;
    }
};

struct Insn
{
    unsigned length{}, map{}, op{}, imm_at{}, imm_size{}; // map 0 = 1-byte opcodes, 1 = 0F, 2 = 0F38, 3 = 0F3A
    u8 rex{}, rep{};
    bool wide16{}, vex{}, has_modrm{}, memory{}, rip{};
    int mod{}, reg{}, rm{}, base{-1}, index{-1};
    std::int64_t disp{};
};

// Instruction boundaries and operands of 64-bit code. Returns false for bytes that are no instruction.
bool decode(const u8 *p, std::size_t n, Insn &i)
{
    i = {};
    std::size_t at = 0;
    for (; at < n; ++at)
    {
        const u8 c = p[at];
        if (c == 0x66)
            i.wide16 = true;
        else if (c == 0xf2 || c == 0xf3)
            i.rep = c;
        else if (c != 0x2e && c != 0x36 && c != 0x3e && c != 0x26 && c != 0x64 && c != 0x65 && c != 0xf0 && c != 0x67)
            break;
    }
    if (at + 1 > n)
        return false;
    if ((p[at] & 0xf0) == 0x40)
        i.rex = p[at++];
    if (at + 4 > n)
        return false;
    if (p[at] == 0xc5 || p[at] == 0xc4)
    {
        i.vex = true;
        i.map = p[at] == 0xc5 ? 1 : p[at + 1] & 0x1f;
        at += p[at] == 0xc5 ? 2 : 3;
        i.op = p[at++];
    }
    else if (p[at] == 0x0f)
    {
        i.map = p[at + 1] == 0x38 ? 2 : p[at + 1] == 0x3a ? 3 : 1;
        at += i.map > 1 ? 2 : 1;
        i.op = p[at++];
    }
    else
        i.op = p[at++];
    const unsigned op = i.op, full = i.wide16 ? 2 : 4;
    if (i.map == 0)
    {
        if (op < 0x40)
        {
            const auto low = op & 7;
            if (low > 5)
                return false;
            i.has_modrm = low < 4;
            i.imm_size = low == 4 ? 1 : low == 5 ? full : 0;
        }
        else if (op == 0x63 || (op >= 0x84 && op <= 0x8f) || (op >= 0xd0 && op <= 0xd3) || (op >= 0xd8 && op <= 0xdf) ||
                 op == 0xfe || op == 0xff || op == 0xf6 || op == 0xf7)
            i.has_modrm = true;
        else if (op == 0x69 || op == 0x81 || op == 0xc7)
            i.has_modrm = true, i.imm_size = full;
        else if (op == 0x6b || op == 0x80 || op == 0x83 || op == 0xc0 || op == 0xc1 || op == 0xc6)
            i.has_modrm = true, i.imm_size = 1;
        else if (op == 0x68 || op == 0xa9)
            i.imm_size = full;
        else if (op == 0xe8 || op == 0xe9)
            i.imm_size = 4;
        else if (op == 0x6a || (op >= 0x70 && op < 0x80) || op == 0xa8 || (op >= 0xb0 && op < 0xb8) || op == 0xcd ||
                 (op >= 0xe0 && op < 0xe8) || op == 0xeb)
            i.imm_size = 1;
        else if (op >= 0xb8 && op < 0xc0)
            i.imm_size = i.rex & 8 ? 8 : full;
        else if (op >= 0xa0 && op < 0xa4)
            i.imm_size = 8;
        else if (op == 0xc2 || op == 0xca)
            i.imm_size = 2;
        else if (op == 0xc8)
            i.imm_size = 3;
        else if (op == 0x60 || op == 0x61 || op == 0x62 || op == 0x82 || op == 0x9a || op == 0xce || op == 0xd4 ||
                 op == 0xd5 || op == 0xd6 || op == 0xea)
            return false;
    }
    else if (i.map == 1)
    {
        i.has_modrm = i.vex ? op != 0x77
                            : !(op == 0x05 || op == 0x06 || op == 0x08 || op == 0x09 || op == 0x0b ||
                                (op >= 0x30 && op < 0x38) || op == 0x77 || (op >= 0x80 && op < 0x90) || op == 0xa0 ||
                                op == 0xa1 || op == 0xa2 || op == 0xa8 || op == 0xa9 || op == 0xaa ||
                                (op >= 0xc8 && op < 0xd0));
        if (!i.vex && op >= 0x80 && op < 0x90)
            i.imm_size = 4;
        else if ((op >= 0x70 && op < 0x74) || op == 0xa4 || op == 0xac || op == 0xba || op == 0xc2 ||
                 (op >= 0xc4 && op < 0xc7))
            i.imm_size = 1;
    }
    else
        i.has_modrm = true, i.imm_size = i.map == 3 ? 1 : 0;
    if (i.has_modrm)
    {
        if (at >= n)
            return false;
        const u8 m = p[at++];
        i.mod = m >> 6;
        i.reg = ((m >> 3) & 7) | ((i.rex & 4) << 1);
        i.rm = m & 7;
        i.memory = i.mod != 3;
        if (!i.map && (op == 0xf6 || op == 0xf7) && ((m >> 3) & 7) < 2)
            i.imm_size = op == 0xf6 ? 1 : full;
        unsigned disp = i.mod == 1 ? 1 : i.mod == 2 ? 4 : 0;
        if (i.memory && i.rm == 4)
        {
            if (at >= n)
                return false;
            const u8 s = p[at++];
            const int index = ((s >> 3) & 7) | ((i.rex & 2) << 2);
            i.index = index == 4 ? -1 : index;
            if ((s & 7) == 5 && i.mod == 0)
                disp = 4;
            else
                i.base = (s & 7) | ((i.rex & 1) << 3);
        }
        else if (i.memory && i.rm == 5 && i.mod == 0)
            i.rip = true, disp = 4;
        else
            i.base = i.rm | ((i.rex & 1) << 3);
        if (at + disp > n)
            return false;
        if (disp == 1)
            i.disp = static_cast<std::int8_t>(p[at]);
        else if (disp == 4)
        {
            std::int32_t v;
            std::memcpy(&v, p + at, 4);
            i.disp = v;
        }
        at += disp;
    }
    i.imm_at = unsigned(at);
    i.length = unsigned(at + i.imm_size);
    return i.length <= n;
}

// Object under construction: an address range no image can occupy.
constexpr u64 object_base = 0x7000000000000000ull;

struct Machine
{
    const Image &image;
    struct Line
    {
        std::array<u8, 64> bytes{};
        u64 stored{}; // 1 bit per byte
    };
    std::unordered_map<u64, Line> written; // startup stores by 64-byte line, over the file contents
    bool alternative{};                    // replaying the other side of a branch: it only fills in what is missing
    std::unordered_map<u64, std::optional<u64>> returns; // functions that only return a constant
    struct ObjectStore
    {
        std::vector<u8> bytes;
        u64 function;
    };
    std::map<u64, ObjectStore> object; // offset -> value of the last function that stores there
    u64 object_size{};
    using Regs = std::array<std::optional<u64>, 16>;
    using Xmms = std::array<std::optional<std::array<u8, 16>>, 16>;
    struct Site
    {
        u64 at, object, classname, native;
    };
    std::vector<Site> sites;
    std::unordered_set<u64> active;

    explicit Machine(const Image &i) : image(i) {}

    bool read(u64 va, void *out, std::size_t n) const
    {
        const auto *s = image.section(va);
        if (!s || va - s->va + n > s->size)
            return false;
        auto *o = static_cast<u8 *>(out);
        for (std::size_t k = 0; k < n; ++k)
        {
            const auto a = va + k;
            if (s->writable)
                if (const auto l = written.find(a / 64); l != written.end())
                {
                    o[k] = l->second.bytes[a % 64];
                    continue;
                }
            const auto at = a - s->va;
            o[k] = at < s->raw_size ? image.data[s->raw + at] : 0;
        }
        return true;
    }
    template <class T> T get(u64 va) const
    {
        T v{};
        read(va, &v, sizeof v);
        return v;
    }
    std::optional<std::string> text(u64 va) const
    {
        const auto *s = image.section(va);
        if (!s || s->code)
            return {};
        std::string out;
        for (const u8 *p; (p = image.at_va(va + out.size(), 1)) != nullptr; out.push_back(char(*p)))
        {
            if (!*p)
                return out;
            if (*p < 0x20 || *p > 0x7e)
                return {};
        }
        return {};
    }
    void store(u64 va, const u8 *v, std::size_t n, u64 function)
    {
        if (va >= object_base && va - object_base < object_size)
        {
            const auto at = va - object_base;
            if (alternative && object.contains(at))
                return;
            object.insert_or_assign(at, ObjectStore{{v, v + n}, function});
            return;
        }
        if (!image.writable(va) || !image.writable(va + n - 1))
            return;
        for (std::size_t k = 0; k < n; ++k)
        {
            const auto a = va + k;
            auto l = written.find(a / 64);
            if (l == written.end())
            {
                Line line;
                for (std::size_t b = 0; b < 64; ++b)
                    if (const auto *p = image.at_va(a / 64 * 64 + b, 1))
                        line.bytes[b] = *p;
                l = written.emplace(a / 64, line).first;
            }
            const u64 bit = u64{1} << a % 64;
            if (alternative && (l->second.stored & bit))
                continue;
            l->second.bytes[a % 64] = v[k];
            l->second.stored |= bit;
        }
    }
    // "lea rax, [address]; ret"
    std::optional<u64> returned(u64 function)
    {
        const auto [at, fresh] = returns.try_emplace(function);
        if (const auto *p = fresh ? image.at_va(function, 8) : nullptr; p && p[0] == 0x48 && p[1] == 0x8d && p[2] == 5 && p[7] == 0xc3)
        {
            std::int32_t rel;
            std::memcpy(&rel, p + 3, 4);
            at->second = function + 7 + u64(std::int64_t(rel));
        }
        return at->second;
    }
    // Straight-line replay of [from, to): constants, addresses and stores the compiler emits for initialisation.
    void run(u64 from, u64 to, Regs r, bool startup, bool allocates = false)
    {
        Xmms x;
        const u64 function = from;
        // The code a forward jump passes over is the other side of a branch; the two sides meet again at its target.
        u64 meet = 0;
        Regs at_meet;
        Xmms x_meet;
        const bool outer = alternative;
        struct Restore
        {
            bool &flag, value;
            ~Restore() { flag = value; }
        } restore{alternative, outer};
        for (u64 pc = from; pc < to;)
        {
            if (meet && pc >= meet)
            {
                r = at_meet, x = x_meet;
                meet = 0, alternative = outer;
            }
            const auto *p = image.at_va(pc, 1);
            Insn i;
            if (!p || !decode(p, std::size_t(to - pc), i))
            {
                ++pc;
                r = {};
                x = {};
                continue;
            }
            const u64 next = pc + i.length;
            const unsigned op = i.op;
            const std::size_t width = i.rex & 8 ? 8 : i.wide16 ? 2 : 4;
            const u64 mask = width == 8 ? ~u64{} : (u64{1} << (8 * width)) - 1;
            std::optional<u64> ea;
            if (i.memory && i.index < 0)
            {
                if (i.rip)
                    ea = next + u64(i.disp);
                else if (i.base >= 0 && r[i.base])
                    ea = *r[i.base] + u64(i.disp);
            }
            const int rm = i.has_modrm && !i.memory ? i.base : -1;
            auto imm = [&] {
                std::int64_t v = 0;
                if (i.imm_size == 1)
                    v = static_cast<std::int8_t>(p[i.imm_at]);
                else if (i.imm_size == 2)
                    v = std::int16_t(p[i.imm_at] | p[i.imm_at + 1] << 8);
                else if (i.imm_size == 4)
                {
                    std::int32_t t;
                    std::memcpy(&t, p + i.imm_at, 4);
                    v = t;
                }
                else if (i.imm_size == 8)
                    std::memcpy(&v, p + i.imm_at, 8);
                return u64(v);
            };
            auto save = [&](u64 v, std::size_t n) {
                if (ea)
                    store(*ea, reinterpret_cast<const u8 *>(&v), n, function);
            };
            auto forget = [&] {
                for (int k : {0, 1, 2, 8, 9, 10, 11})
                    r[k].reset();
                for (int k = 0; k < 6; ++k)
                    x[k].reset();
            };
            auto combine = [&](std::optional<u64> a, std::optional<u64> b, unsigned what) -> std::optional<u64> {
                if (!a || !b)
                    return {};
                switch (what)
                {
                case 0: return (*a + *b) & mask;
                case 1: return (*a | *b) & mask;
                case 4: return *a & *b & mask;
                case 5: return (*a - *b) & mask;
                case 6: return (*a ^ *b) & mask;
                default: return {};
                }
            };
            if (i.vex)
            {
                if (i.has_modrm)
                    x[i.reg].reset(), r[i.reg].reset();
            }
            else if (i.map == 0)
            {
                if (op == 0x8d)
                    r[i.reg] = ea ? std::optional(*ea & mask) : std::nullopt;
                else if (op == 0x89 || op == 0x88)
                {
                    if (rm >= 0)
                        r[rm] = op == 0x89 && r[i.reg] ? std::optional(*r[i.reg] & mask) : std::nullopt;
                    else if (r[i.reg] && (op == 0x89 || i.rex || i.reg < 4))
                        save(*r[i.reg], op == 0x88 ? 1 : width);
                }
                else if (op == 0x8b)
                {
                    if (rm >= 0)
                        r[i.reg] = r[rm] ? std::optional(*r[rm] & mask) : std::nullopt;
                    else
                    {
                        u64 v = 0;
                        // Only constants are known: writable data holds run-time state.
                        r[i.reg] = ea && image.section(*ea) && !image.section(*ea)->writable && read(*ea, &v, width)
                                       ? std::optional(v)
                                       : std::nullopt;
                    }
                }
                else if (op == 0x8a)
                    r[i.reg].reset();
                else if (op == 0xc7)
                {
                    if (rm >= 0)
                        r[rm] = imm() & mask;
                    else
                        save(imm(), width);
                }
                else if (op == 0xc6)
                {
                    if (rm >= 0)
                        r[rm].reset();
                    else
                        save(imm(), 1);
                }
                else if (op >= 0xb8 && op < 0xc0)
                    r[(op & 7) | ((i.rex & 1) << 3)] = imm() & mask;
                else if (op >= 0xb0 && op < 0xb8)
                    r[(op & 7) | ((i.rex & 1) << 3)] = imm() & 0xff;
                else if (op < 0x40 && i.has_modrm)
                {
                    const unsigned what = op >> 3, form = op & 7;
                    const int target = form & 2 ? i.reg : rm;
                    if (what != 7 && target >= 0)
                    {
                        const bool zero = (what == 6 || what == 5) && rm == i.reg;
                        r[target] = zero ? std::optional<u64>(0)
                                    : form & 1
                                        ? combine(r[target], form & 2 ? (rm >= 0 ? r[rm] : std::nullopt) : r[i.reg], what)
                                        : std::nullopt;
                    }
                }
                else if ((op == 0x83 || op == 0x81))
                {
                    if (rm >= 0 && (i.reg & 7) != 7)
                        r[rm] = combine(r[rm], imm(), i.reg & 7);
                }
                else if (op == 0xe9 || op == 0xeb)
                {
                    const u64 target = next + imm();
                    if (!meet && target > next && target < to)
                        meet = target, at_meet = r, x_meet = x, alternative = true;
                }
                else if (op == 0xe8)
                {
                    const u64 target = next + imm();
                    const bool clears = allocates && r[1] == object_base && r[2] == 0 && r[8] == object_size;
                    if (!startup && !clears && r[1] && *r[1] >= object_base && *r[1] - object_base < object_size &&
                        image.code(target) && active.insert(target).second)
                    {
                        Regs in;
                        in[1] = r[1], in[2] = r[2], in[8] = r[8], in[9] = r[9];
                        run(target, image.function_end(target), in, false);
                        active.erase(target);
                    }
                    const auto self = r[1];
                    forget();
                    // memset and constructors return the object they were given.
                    if (!startup && self && *self >= object_base)
                        r[0] = self;
                    else if (startup)
                        r[0] = returned(target);
                }
                else if (op == 0xff && ((i.reg & 7) == 2))
                {
                    if (startup && r[2] && r[8] && r[9])
                        sites.push_back({pc, *r[2], *r[8], *r[9]});
                    const bool allocation = allocates && r[2] == object_size;
                    forget();
                    if (allocation)
                        r[0] = object_base;
                }
                else if (op == 0x58 || (op > 0x58 && op < 0x60))
                    r[(op & 7) | ((i.rex & 1) << 3)].reset();
                else if (op == 0x63 || op == 0x69 || op == 0x6b)
                    r[i.reg].reset();
                else if (op == 0xf7 || op == 0xf6)
                    r[0].reset(), r[2].reset(), rm >= 0 ? r[rm].reset() : void();
                else if (op == 0x99)
                    r[2].reset();
                else if (op == 0x98)
                    r[0].reset();
                else if ((op == 0xff || op == 0xfe || op == 0xc0 || op == 0xc1 || (op >= 0xd0 && op < 0xd4) ||
                          op == 0x86 || op == 0x87) &&
                         rm >= 0)
                {
                    r[rm].reset();
                    if (op == 0x86 || op == 0x87)
                        r[i.reg].reset();
                }
            }
            else if (i.map == 1)
            {
                const bool load = op == 0x10 || op == 0x28 || op == 0x6f, put = op == 0x11 || op == 0x29 || op == 0x7f;
                const std::size_t size = (op == 0x10 || op == 0x11) && i.rep ? i.rep == 0xf3 ? 4 : 8 : 16;
                if (load && rm >= 0)
                    x[i.reg] = size == 16 ? x[rm] : std::nullopt;
                else if (load)
                {
                    std::array<u8, 16> v{};
                    x[i.reg] = ea && image.section(*ea) && !image.section(*ea)->writable && read(*ea, v.data(), size)
                                   ? std::optional(v)
                                   : std::nullopt;
                }
                else if (put && rm >= 0)
                    x[rm].reset();
                else if (put)
                {
                    if (ea && x[i.reg])
                        store(*ea, x[i.reg]->data(), size, function);
                }
                else if (op == 0x57 || op == 0xef)
                    x[i.reg] = rm == i.reg ? std::optional(std::array<u8, 16>{}) : std::nullopt;
                else if (op == 0x13 || op == 0x17 || op == 0xd6)
                {
                    if (ea && x[i.reg])
                        store(*ea, x[i.reg]->data() + (op == 0x17 ? 8 : 0), 8, function);
                }
                else if (op == 0x7e && !i.rep && rm >= 0)
                    r[rm].reset();
                else if (op == 0x6e)
                {
                    x[i.reg].reset();
                    if (rm >= 0 && r[rm])
                    {
                        std::array<u8, 16> v{};
                        std::memcpy(v.data(), &*r[rm], width == 8 ? 8 : 4);
                        x[i.reg] = v;
                    }
                }
                else if (op >= 0x90 && op < 0xa0)
                    rm >= 0 ? r[rm].reset() : void();
                else if (i.has_modrm)
                {
                    if ((op >= 0x40 && op < 0x50) || op == 0x2c || op == 0x2d || op == 0x50 || op == 0xaf ||
                        (op >= 0xb6 && op < 0xc0) || op == 0xd7)
                        r[i.reg].reset();
                    else
                        x[i.reg].reset();
                }
            }
            else if (i.map > 1)
                x[i.reg].reset();
            pc = next;
        }
    }
};

std::string number(float v)
{
    std::array<char, 64> b;
    const auto r = std::to_chars(b.data(), b.data() + b.size(), v == 0 ? 0.f : v, std::chars_format::fixed);
    return r.ec == std::errc{} ? std::string(b.data(), r.ptr) : std::string("0");
}

// Keyvalue text of an initial value by datamap field type (public/datamap.h numbering).
std::optional<std::string> value_text(u32 type, const std::vector<u8> &v)
{
    auto real = [&](std::size_t at) {
        float f;
        std::memcpy(&f, v.data() + at, 4);
        return f;
    };
    auto whole = [&](std::size_t n) {
        std::int64_t t = 0;
        std::memcpy(&t, v.data(), n);
        const int shift = int(64 - 8 * n);
        return std::to_string(std::int64_t(std::uint64_t(t) << shift) >> shift);
    };
    switch (type)
    {
    case 1: return v.size() >= 4 ? std::optional(number(real(0))) : std::nullopt;
    case 3:
        return v.size() >= 12 ? std::optional(number(real(0)) + " " + number(real(4)) + " " + number(real(8)))
                              : std::nullopt;
    case 5: return v.size() >= 4 ? std::optional(whole(4)) : std::nullopt;
    case 6: return !v.empty() ? std::optional(std::string(v[0] ? "1" : "0")) : std::nullopt;
    case 7: return v.size() >= 2 ? std::optional(whole(2)) : std::nullopt;
    case 8: return !v.empty() ? std::optional(whole(1)) : std::nullopt;
    case 9:
        return v.size() >= 4 ? std::optional(std::to_string(v[0]) + " " + std::to_string(v[1]) + " " +
                                             std::to_string(v[2]) + " " + std::to_string(v[3]))
                             : std::nullopt;
    default: return {};
    }
}
std::size_t value_size(u32 type)
{
    return type == 3 ? 12 : type == 6 || type == 8 ? 1 : type == 7 ? 2 : 4;
}
} // namespace

ExeEntityTable read_exe_entities(const std::filesystem::path &exe, const ExeDatamapLayout &l)
{
    const Image image(exe);
    Machine m(image);
    for (std::size_t i = 0; i < image.functions.size();)
    {
        const auto from = image.functions[i].first;
        auto end = image.functions[i].second;
        // Later fragments of a function continue where the one before stops, with its registers.
        while (++i < image.functions.size() && image.functions[i].first == end)
            end = image.functions[i].second;
        m.run(from, end, {}, true);
    }

    ExeEntityTable out;
    char id[64];
    std::snprintf(id, sizeof id, ":%08x:%08x", image.timestamp, image.image_size);
    const auto file_name = exe.filename().u8string();
    out.build_id = std::string(file_name.begin(), file_name.end()) + id;

    std::map<u64, std::size_t> index;
    std::vector<std::unordered_map<u64, u64>> offsets; // per map: descriptor -> object offset
    auto valid_map = [&](u64 va) {
        const auto name = m.text(m.get<u64>(va + l.map_name));
        const auto count = m.get<u32>(va + l.map_count);
        const auto rows = m.get<u64>(va + l.map_fields);
        return image.writable(va) && name && !name->empty() &&
               (!count || (image.section(rows) && image.section(rows + u64(count) * l.stride - 1)));
    };
    auto add_fields = [&](auto &&self, std::size_t to, u64 va, u64 at, std::vector<u64> &open) -> void {
        const auto declared = m.text(m.get<u64>(va + l.map_name)).value_or("");
        const auto rows = m.get<u64>(va + l.map_fields);
        for (u32 i = 0; i < m.get<u32>(va + l.map_count); ++i)
        {
            const u64 d = rows + u64(i) * l.stride;
            const auto type = m.get<u32>(d + l.type), flags = m.get<u32>(d + l.flags);
            const auto offset = at + u64(std::int64_t(m.get<std::int32_t>(d + l.offset)));
            const auto member = m.text(m.get<u64>(d + l.member));
            if (flags & l.named_flags)
                if (const auto name = m.text(m.get<u64>(d + l.name)); name && !name->empty())
                {
                    out.maps[to].fields.push_back({*name, member.value_or(""), declared, type, flags, d, {}, 0});
                    offsets[to].emplace(d, offset);
                }
            const auto inner = m.get<u64>(d + l.embedded);
            if (type == l.embedded_type && m.get<std::uint16_t>(d + l.count) == 1 && valid_map(inner) &&
                std::find(open.begin(), open.end(), inner) == open.end())
            {
                open.push_back(inner);
                self(self, to, inner, offset, open);
                open.pop_back();
            }
        }
    };
    auto add_map = [&](auto &&self, u64 va) -> std::size_t {
        if (const auto f = index.find(va); f != index.end())
            return f->second;
        const auto at = out.maps.size();
        index.emplace(va, at);
        out.maps.push_back({m.text(m.get<u64>(va + l.map_name)).value_or(""), va, -1, {}});
        offsets.emplace_back();
        std::vector<u64> open{va};
        add_fields(add_fields, at, va, 0, open);
        if (const auto parent = m.get<u64>(va + l.map_base); parent && valid_map(parent))
        {
            const auto p = self(self, parent);
            out.maps[at].parent = int(p);
        }
        return at;
    };

    // Factory object: its virtual table holds create, destroy, size ("mov eax, n; ret") and datamap
    // ("lea rax, [map]; ret") entries, and it is registered with a class name and a native name.
    struct Default
    {
        std::string value;
        u64 constructor;
        std::size_t distance; // classes between the constructed class and the one that declares the key
    };
    std::unordered_map<u64, Default> defaults; // by descriptor
    std::unordered_set<std::string> seen;
    for (const auto &site : m.sites)
    {
        if (!image.writable(site.object))
            continue;
        const auto table = m.get<u64>(site.object);
        if (!image.at_va(table, 32) || image.writable(table))
            continue;
        const auto create = m.get<u64>(table), size_fn = m.get<u64>(table + 16), map_fn = m.get<u64>(table + 24);
        const auto *s = image.at_va(size_fn, 6), *f = image.at_va(map_fn, 8);
        if (!image.code(create) || !image.code(size_fn) || !image.code(map_fn) || !s || !f || s[0] != 0xb8 ||
            s[5] != 0xc3 || f[0] != 0x48 || f[1] != 0x8d || f[2] != 0x05 || f[7] != 0xc3)
            continue;
        std::int32_t rel;
        std::memcpy(&rel, f + 3, 4);
        const u64 root = map_fn + 7 + u64(std::int64_t(rel));
        const auto a = m.text(site.classname), b = m.text(site.native);
        if (!a || !b || a->empty() || b->empty() || !valid_map(root) || !seen.insert(*a).second)
            continue;
        const auto map = add_map(add_map, root);
        out.factories.push_back({*a, *b, site.at, map});

        u32 size;
        std::memcpy(&size, s + 1, 4);
        m.object.clear();
        m.object_size = size;
        m.active = {create};
        m.run(create, image.function_end(create), {}, false, true);
        std::size_t steps = 0;
        for (int at = int(map); at >= 0 && steps < out.maps.size(); at = out.maps[at].parent, ++steps)
            for (const auto &field : out.maps[at].fields)
            {
                if (const auto d = defaults.find(field.descriptor); d != defaults.end() && d->second.distance <= steps)
                    continue;
                const auto offset = offsets[at].at(field.descriptor);
                std::vector<u8> bytes;
                u64 by = 0;
                // A value may be written in several stores, or by a wider store that starts before it.
                for (std::size_t k = 0; k < value_size(field.type); ++k)
                {
                    auto w = m.object.upper_bound(offset + k);
                    bool found = false;
                    for (int back = 0; back < 16 && w != m.object.begin() && !found; ++back)
                    {
                        --w;
                        if (offset + k - w->first < w->second.bytes.size())
                        {
                            bytes.push_back(w->second.bytes[offset + k - w->first]);
                            by = w->second.function;
                            found = true;
                        }
                    }
                    if (!found)
                        break;
                }
                if (bytes.size() == value_size(field.type))
                    if (const auto t = value_text(field.type, bytes))
                        defaults.insert_or_assign(field.descriptor, Default{*t, by, steps});
            }
    }
    for (auto &map : out.maps)
        for (auto &field : map.fields)
            if (const auto d = defaults.find(field.descriptor); d != defaults.end())
                field.default_value = d->second.value, field.constructor = d->second.constructor;
    return out;
}
} // namespace rsr::map
