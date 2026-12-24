#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <array>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <vector>

namespace resource::assettracker
{
// The server keeps one record for every sound event of every loaded bank. The game gives the records a fixed block of
// 100000 and starts the bucket heads directly behind it. The loader never compares the two, so the first record past
// the block overwrites bucket heads and the next lookup of such a sound reads a wild address.
//
// Here the game reads the address of the table from a pointer, the bucket heads lie in front of the records, and the
// table grows before each bank by the number of events the bank says it has. Record numbers stay native 32-bit values.
class ServerSoundRegistry
{
  public:
    struct Patch
    {
        std::uintptr_t address;
        std::vector<unsigned char> before, after;
    };
    using ReportFn = void (*)(const char *);
    using ErrorFn = void (*)(int, const char *, ...);
    static constexpr std::uintptr_t registryRva = 0x25e58260, errorRva = 0x1eaf50;
    static constexpr std::size_t countOffset = 0x408, recordsOffset = 0x410, headsOffset = 0x24a310;
    static constexpr std::size_t recordBytes = 24, headBytes = 0x2000 * sizeof(std::uint32_t);
    static constexpr std::size_t stockRecords = (headsOffset - recordsOffset) / recordBytes;

    std::vector<Patch> Prepare(std::uintptr_t host, ReportFn report)
    {
        Need(!near_, "Server sound registry already prepared");
        host_ = host;
        report_ = report;
        const auto *stock = reinterpret_cast<const unsigned char *>(host + registryRva);
        const auto used = Used();
        Need(used <= stockRecords, "Server sound registry already exceeded its original block; restart required");
        std::vector<Patch> patches;
        for (const auto rva : baseLoads)
        {
            Patch patch{host + rva, Code(host + rva, 7), {}};
            const auto &b = patch.before;
            // lea reg,[rip+x]: only the register differs between the sites.
            Need((b[0] == 0x48 || b[0] == 0x4c) && b[1] == 0x8d && (b[2] & 0xc7) == 0x05 &&
                     host + rva + 7 + Read32(b.data() + 3) == host + registryRva,
                 "Server sound registry address load differs");
            patches.push_back(std::move(patch));
        }
        for (const auto &site : headOperands)
        {
            Patch patch{host + site.rva, Code(host + site.rva, site.size), {}};
            const auto operand = site.size - sizeof(std::int32_t);
            Need(Read32(patch.before.data() + operand) == std::int32_t(headsOffset),
                 "Server sound bucket operand differs");
            patch.after = patch.before;
            const auto value = headsDisplacement;
            std::memcpy(patch.after.data() + operand, &value, sizeof(value));
            patches.push_back(std::move(patch));
        }
        // mov r14,<hash seed>: runs once for every bank with events, after its header was checked and before the
        // first record is written. r8d holds the number of events of the bank.
        Patch bank{host + bankRva, Code(host + bankRva, 10), {}};
        const unsigned char seed[] = {0x49, 0xbe, 0x25, 0x23, 0x22, 0x84, 0xe4, 0x9c, 0xf2, 0xcb};
        Need(!std::memcmp(bank.before.data(), seed, sizeof(seed)), "Server sound bank loop differs");

        near_ = AllocateNear(host);
        Need(near_ != nullptr, "Could not allocate the server sound registry pointer near the game code");
        const auto stub = BuildStub(host + bankRva + sizeof(seed));
        std::memcpy(near_ + stubOffset, stub.data(), stub.size());
        DWORD old = 0;
        Need(VirtualProtect(near_ + stubOffset, stubOffset, PAGE_EXECUTE_READ, &old) != 0,
             "Could not publish the server sound registry stub");
        FlushInstructionCache(GetCurrentProcess(), near_ + stubOffset, stubOffset);
        for (std::size_t i = 0; i < std::size(baseLoads); ++i)
        {
            // mov reg,[rip+x]: same length and register as the lea it replaces.
            patches[i].after = patches[i].before;
            patches[i].after[1] = 0x8b;
            Put32(patches[i].after.data() + 3, Address(near_) - std::int64_t(patches[i].address + 7));
        }
        bank.after.assign(sizeof(seed), 0x90);
        bank.after[0] = 0xe9;
        Put32(bank.after.data() + 1, Address(near_ + stubOffset) - std::int64_t(bank.address + 5));
        patches.push_back(std::move(bank));

        Need(Grow(stockRecords), "Could not allocate the server sound registry");
        std::memcpy(Records(), stock + recordsOffset, used * recordBytes);
        std::memcpy(block_, stock + headsOffset, headBytes);
        return patches;
    }
    void Publish()
    {
        current_ = this;
        published_ = true;
    }
    void DiscardUnpublished()
    {
        if (published_)
            return;
        if (block_)
            VirtualFree(block_, 0, MEM_RELEASE);
        if (near_)
            VirtualFree(near_, 0, MEM_RELEASE);
        block_ = near_ = nullptr;
        capacity_ = 0;
    }
    std::size_t Capacity() const { return capacity_; }
    bool Active() const { return published_ && Base() == block_ + headBytes - recordsOffset; }

  private:
    struct HeadOperand
    {
        std::uint32_t rva;
        unsigned size;
    };
    // The bucket heads lie right in front of the records, wherever the table is.
    static constexpr std::int32_t headsDisplacement = std::int32_t(recordsOffset) - std::int32_t(headBytes);
    static constexpr std::uint32_t bankRva = 0x103dfba;
    static constexpr std::size_t stubOffset = 0x1000;
    static constexpr std::uint32_t baseLoads[] = {0xcbdcde,  0xdfe477,  0x103de59, 0x103e27c, 0x103e35c, 0x103ed57,
                                                  0x103f5b7, 0x103f875, 0x103fbca, 0x103fcac, 0x103feaf, 0x10409bf,
                                                  0x1040e67, 0x1041207, 0x10419cf, 0x1044838};
    static constexpr HeadOperand headOperands[] = {
        {0xcbdcea, 7},  {0xdfe483, 7},  {0x103e01e, 8}, {0x103e07d, 8}, {0x103e0a7, 8}, {0x103e288, 8},
        {0x103e368, 8}, {0x103ed63, 7}, {0x103f5c3, 7}, {0x103f884, 7}, {0x103fbd9, 7}, {0x103fcb8, 7},
        {0x103febb, 7}, {0x10409cb, 7}, {0x1040e73, 7}, {0x1041213, 7}, {0x10419db, 7}, {0x1044847, 8}};

    static void Need(bool condition, const char *why)
    {
        if (!condition)
            throw std::runtime_error(why);
    }
    static std::vector<unsigned char> Code(std::uintptr_t address, std::size_t size)
    {
        const auto *p = reinterpret_cast<const unsigned char *>(address);
        return {p, p + size};
    }
    static std::int32_t Read32(const unsigned char *p)
    {
        std::int32_t value;
        std::memcpy(&value, p, sizeof(value));
        return value;
    }
    static void Put32(unsigned char *p, std::int64_t wide)
    {
        Need(wide >= INT32_MIN && wide <= INT32_MAX, "Server sound registry pointer is out of reach");
        const auto value = std::int32_t(wide);
        std::memcpy(p, &value, sizeof(value));
    }
    static std::int64_t Address(const void *p) { return std::int64_t(reinterpret_cast<std::uintptr_t>(p)); }
    // Two pages: the pointer the game reads, then the stub. Every patched instruction must reach both.
    static unsigned char *AllocateNear(std::uintptr_t host)
    {
        SYSTEM_INFO info{};
        GetSystemInfo(&info);
        const std::uintptr_t gran = info.dwAllocationGranularity, start = host & ~(gran - 1);
        for (std::uintptr_t delta = gran; delta < std::uintptr_t(INT32_MAX) - bankRva - gran; delta += gran)
            for (int sign : {1, -1})
            {
                if (sign < 0 && delta >= start)
                    continue;
                if (auto *raw = VirtualAlloc(reinterpret_cast<void *>(sign > 0 ? start + delta : start - delta),
                                             stubOffset * 2, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE))
                    return static_cast<unsigned char *>(raw);
            }
        return nullptr;
    }
    static std::vector<unsigned char> BuildStub(std::uintptr_t back)
    {
        std::vector<unsigned char> code;
        auto emit = [&](std::initializer_list<unsigned char> b) { code.insert(code.end(), b); };
        auto u64 = [&](std::uint64_t x) {
            const auto *p = reinterpret_cast<const unsigned char *>(&x);
            code.insert(code.end(), p, p + 8);
        };
        emit({0x50, 0x51, 0x52, 0x41, 0x50, 0x41, 0x51, 0x41, 0x52, 0x41, 0x53}); // push rax,rcx,rdx,r8-r11
        emit({0x48, 0x83, 0xec, 0x28, 0x41, 0x8b, 0xc8, 0x48, 0xb8});             // sub rsp,28h; mov ecx,r8d; mov rax,
        u64(reinterpret_cast<std::uintptr_t>(&BeforeBank));
        emit({0xff, 0xd0, 0x4c, 0x8b, 0xf8, 0x48, 0x83, 0xc4, 0x28});             // call rax; mov r15,rax; add rsp,28h
        emit({0x41, 0x5b, 0x41, 0x5a, 0x41, 0x59, 0x41, 0x58, 0x5a, 0x59, 0x58}); // pop r11-r8,rdx,rcx,rax
        emit({0x49, 0xbe, 0x25, 0x23, 0x22, 0x84, 0xe4, 0x9c, 0xf2, 0xcb});       // mov r14,<hash seed>
        emit({0xff, 0x25, 0, 0, 0, 0});                                           // jmp [rip]
        u64(back);
        return code;
    }
    std::uint64_t &Used() const { return *reinterpret_cast<std::uint64_t *>(host_ + registryRva + countOffset); }
    unsigned char *Records() const { return block_ + headBytes; }
    unsigned char *Base() const { return *reinterpret_cast<unsigned char *volatile *>(near_); }
    // A lookup on another thread may still read the old table, so it stays allocated. Doubling keeps the sum of the
    // old tables below the size of the current one.
    bool Grow(std::uint64_t records)
    {
        if (records <= capacity_)
            return true;
        if (records > (std::numeric_limits<std::uint32_t>::max)())
            return false;
        const auto capacity = std::size_t(records > capacity_ * 2 ? records : capacity_ * 2);
        auto *block = static_cast<unsigned char *>(
            VirtualAlloc(nullptr, headBytes + capacity * recordBytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        if (!block)
            return false;
        if (block_)
            std::memcpy(block, block_, headBytes + capacity_ * recordBytes);
        block_ = block;
        capacity_ = capacity;
        InterlockedExchangePointer(reinterpret_cast<void *volatile *>(near_), block_ + headBytes - recordsOffset);
        return true;
    }
    static unsigned char *BeforeBank(std::uint32_t events) noexcept
    {
        auto &self = *current_;
        const auto before = self.capacity_;
        // An empty count means the game has cleared its registry. Record number 0 also marks the end of a chain, which
        // made the first sound of the first bank impossible to find, so that record stays empty.
        if (!self.Used())
        {
            std::memset(self.block_, 0, headBytes + before * recordBytes);
            self.Used() = 1;
        }
        const auto used = self.Used();
        if (!self.Grow(used + events))
        {
            reinterpret_cast<ErrorFn>(self.host_ + errorRva)(
                5, "Not enough memory for the %llu sounds of the loaded sound banks", used + events);
            return self.Base();
        }
        if (self.capacity_ != before)
        {
            char text[160];
            std::snprintf(text, sizeof(text), "Server sound registry grew %llu -> %llu records for %llu loaded sounds",
                          static_cast<unsigned long long>(before), static_cast<unsigned long long>(self.capacity_),
                          static_cast<unsigned long long>(used + events));
            self.report_(text);
        }
        return self.Base();
    }

    inline static ServerSoundRegistry *current_ = nullptr;
    std::uintptr_t host_ = 0;
    ReportFn report_ = nullptr;
    unsigned char *near_ = nullptr, *block_ = nullptr;
    std::size_t capacity_ = 0;
    bool published_ = false;
};
} // namespace resource::assettracker
