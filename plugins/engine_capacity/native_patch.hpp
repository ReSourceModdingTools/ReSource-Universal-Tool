#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <stdexcept>
#include <vector>

// What every patch of a native table needs: checked reads of the original code, memory the game's 32-bit relative
// operands can reach, and small pieces of machine code.
namespace resource::assettracker::native
{
struct Patch
{
    std::uintptr_t address;
    std::vector<unsigned char> before, after;
};
inline void Need(bool condition, const char *why)
{
    if (!condition)
        throw std::runtime_error(why);
}
inline std::uintptr_t Address(const void *p) { return reinterpret_cast<std::uintptr_t>(p); }
inline std::int32_t Read32(const unsigned char *p)
{
    std::int32_t value;
    std::memcpy(&value, p, sizeof(value));
    return value;
}
// The distance from the end of an operand to its target.
inline std::int32_t Relative(std::uintptr_t target, std::uintptr_t next)
{
    const auto wide = std::int64_t(target) - std::int64_t(next);
    Need(wide >= INT32_MIN && wide <= INT32_MAX, "Relocated engine table is out of reach of the game code");
    return std::int32_t(wide);
}
// Starts a patch at code that must still hold exactly these bytes.
inline Patch Expect(std::uintptr_t address, std::initializer_list<unsigned char> bytes, const char *why)
{
    Patch patch{address, bytes, bytes};
    Need(!std::memcmp(reinterpret_cast<const void *>(address), patch.before.data(), patch.before.size()), why);
    return patch;
}
// Points the 32-bit rip-relative operand at `at` to another address. `size` is the length of the instruction, `start`
// where it begins inside the patch.
inline void Retarget(Patch &patch, std::size_t start, std::size_t at, std::size_t size, std::uintptr_t target)
{
    const auto value = Relative(target, patch.address + start + size);
    std::memcpy(patch.after.data() + start + at, &value, sizeof(value));
}
// Where that operand points now.
inline std::uintptr_t Target(const Patch &patch, std::size_t start, std::size_t at, std::size_t size)
{
    return patch.address + start + size + Read32(patch.before.data() + start + at);
}
// Replaces the whole patch by a jump, the rest by no-operations.
inline void Jump(Patch &patch, std::uintptr_t target)
{
    const auto value = Relative(target, patch.address + 5);
    patch.after.assign(patch.before.size(), 0x90);
    patch.after[0] = 0xe9;
    std::memcpy(patch.after.data() + 1, &value, sizeof(value));
}
// Memory that every instruction of the image reaches with a 32-bit relative operand.
inline unsigned char *AllocateNear(std::uintptr_t host, std::size_t bytes)
{
    const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(host);
    const auto image = reinterpret_cast<const IMAGE_NT_HEADERS *>(host + dos->e_lfanew)->OptionalHeader.SizeOfImage;
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    const std::uintptr_t gran = info.dwAllocationGranularity, start = host & ~(gran - 1);
    const std::uintptr_t reach = std::uintptr_t(INT32_MAX) - bytes - gran;
    for (std::uintptr_t delta = gran; delta < reach; delta += gran)
    {
        // Behind the image the first instruction is the farthest one, in front of it the last one.
        if (delta >= image)
            if (auto *raw = VirtualAlloc(reinterpret_cast<void *>(start + delta), bytes, MEM_RESERVE | MEM_COMMIT,
                                         PAGE_READWRITE))
                return static_cast<unsigned char *>(raw);
        if (delta < start && delta + image < reach)
            if (auto *raw = VirtualAlloc(reinterpret_cast<void *>(start - delta), bytes, MEM_RESERVE | MEM_COMMIT,
                                         PAGE_READWRITE))
                return static_cast<unsigned char *>(raw);
    }
    return nullptr;
}
// Machine code written straight to where it will run.
class Code
{
  public:
    Code(unsigned char *at, std::size_t room) : at_(at), end_(at + room) {}
    std::uintptr_t Here() const { return Address(at_); }
    void Bytes(std::initializer_list<unsigned char> bytes)
    {
        Need(std::size_t(end_ - at_) >= bytes.size(), "Engine table stubs do not fit");
        for (const auto b : bytes)
            *at_++ = b;
    }
    void U32(std::uint32_t value) { Raw(&value, sizeof(value)); }
    void U64(std::uint64_t value) { Raw(&value, sizeof(value)); }
    void JumpTo(std::uintptr_t target)
    {
        Bytes({0xe9});
        U32(std::uint32_t(Relative(target, Here() + 4)));
    }
    // 0f 8x: the condition is the low half of the second opcode byte, 6 is "below or equal".
    void JumpIf(unsigned char condition, std::uintptr_t target)
    {
        Bytes({0x0f, static_cast<unsigned char>(0x80 | condition)});
        U32(std::uint32_t(Relative(target, Here() + 4)));
    }

  private:
    void Raw(const void *data, std::size_t size)
    {
        Need(std::size_t(end_ - at_) >= size, "Engine table stubs do not fit");
        std::memcpy(at_, data, size);
        at_ += size;
    }
    unsigned char *at_, *end_;
};
} // namespace resource::assettracker::native
