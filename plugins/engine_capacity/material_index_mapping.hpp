#pragma once
#include "material_allocator.hpp"
#include <vector>
#include <initializer_list>

namespace resource::assettracker
{
// Two native material-variant cache operations encode pool positions in 16 bits.
// Keep existing positions stable and assign overflow positions after slot31999.
// These leaf stubs change only registers overwritten by the replaced instructions.
class MaterialIndexMapping
{
  public:
    struct Patch
    {
        std::uintptr_t address;
        std::vector<unsigned char> before, after;
    };
    std::vector<Patch> Prepare(std::uintptr_t host, const MaterialAllocatorExtension &pool)
    {
        if (code_)
            throw std::runtime_error("Material index mapping already prepared");
        auto patches = std::vector<Patch>{
            {host + 0x3b4810,
             {0x48, 0x8d, 0x0d, 0x79, 0x31, 0x21, 0x23, 0x48, 0x69, 0xc0, 0x30, 0x01, 0, 0, 0x48, 0x03, 0xc1},
             {}},
            {host + 0x3b5146,
             {0x48, 0x8d, 0x05, 0x43, 0x28, 0x21, 0x23, 0x49, 0x8b, 0xcc, 0x48, 0x2b, 0xc8, 0x48,
              0xb8, 0x1b, 0xca, 0x6b, 0x28, 0xaf, 0xa1, 0xbc, 0x06, 0x48, 0xf7, 0xe9, 0x48, 0xc1,
              0xfa, 0x03, 0x48, 0x8b, 0xc2, 0x48, 0xc1, 0xe8, 0x3f, 0x48, 0x03, 0xd0},
             {}}};
        for (const auto &p : patches)
            if (std::memcmp(reinterpret_cast<void *>(p.address), p.before.data(), p.before.size()))
                throw std::runtime_error("Material index mapping native bytes differ");
        // Build first: a rejected capacity must not leave an unpublished allocation behind.
        auto bytes = Build(reinterpret_cast<std::uintptr_t>(pool.OriginalData()),
                           reinterpret_cast<std::uintptr_t>(pool.OverflowData()), pool.Capacity(), host + 0x3b4821,
                           host + 0x3b516e);
        code_ = VirtualAlloc(nullptr, bytes.size(), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (!code_)
            throw std::runtime_error("Could not allocate material index mapping stubs");
        std::memcpy(code_, bytes.data(), bytes.size());
        DWORD old = 0;
        if (!VirtualProtect(code_, bytes.size(), PAGE_EXECUTE_READ, &old))
        {
            DiscardUnpublished();
            throw std::runtime_error("Could not publish executable material index mapping stubs");
        }
        FlushInstructionCache(GetCurrentProcess(), code_, bytes.size());
        for (std::size_t i = 0; i < patches.size(); ++i)
        {
            Writer jump;
            jump.absolute(reinterpret_cast<std::uintptr_t>(code_) + (i ? reverseOffset : 0));
            patches[i].after = jump.data;
            patches[i].after.resize(patches[i].before.size(), 0x90);
        }
        return patches;
    }
    void Publish() { published_ = true; }
    void DiscardUnpublished()
    {
        if (code_ && !published_)
        {
            VirtualFree(code_, 0, MEM_RELEASE);
            code_ = nullptr;
        }
    }
    // Exposed for the focused native-stub boundary test; no game process required.
    static constexpr std::size_t reverseOffset = 256;
    static std::vector<unsigned char> Build(std::uintptr_t original, std::uintptr_t overflow, std::uint32_t capacity,
                                            std::uintptr_t forwardReturn, std::uintptr_t reverseReturn)
    {
        if (capacity <= 32000 || capacity > 65534)
            throw std::runtime_error("Material index range conflicts with reserved sentinels");
        Writer w;
        w.emit({0x3d});
        w.u32(32000);
        auto old = w.branch(0x82); // cmp eax,32000; jb
        w.emit({0x3d});
        w.u32(capacity);
        auto invalid = w.branch(0x83);
        w.emit({0x2d});
        w.u32(32000);
        w.emit({0x48, 0xb9});
        w.u64(overflow);
        auto calc = w.branch();
        w.target(old);
        w.emit({0x48, 0xb9});
        w.u64(original);
        w.target(calc);
        w.emit({0x48, 0x69, 0xc0, 0x30, 0x01, 0, 0, 0x48, 0x03, 0xc1});
        w.absolute(forwardReturn);
        w.target(invalid);
        w.emit({0x33, 0xc0});
        w.absolute(forwardReturn);
        w.data.resize(reverseOffset, 0xcc);
        auto difference = [&](std::uintptr_t base) {
            w.emit({0x49, 0x8b, 0xcc, 0x48, 0xb8});
            w.u64(base);
            w.emit({0x48, 0x2b, 0xc8});
        };
        difference(original);
        w.emit({0x48, 0x81, 0xf9});
        w.u32(32000 * 304);
        auto oldDivide = w.branch(0x82);
        difference(overflow);
        w.emit({0x48, 0x81, 0xf9});
        w.u32((capacity - 32000) * 304);
        auto badRange = w.branch(0x83);
        // rax=delta/304; rdx=remainder. Misaligned pointers become native sentinel.
        auto divide = [&]() {
            w.emit({0x48, 0x8b, 0xc1, 0x33, 0xd2, 0xb9});
            w.u32(304);
            w.emit({0x48, 0xf7, 0xf1, 0x48, 0x85, 0xd2});
            return w.branch(0x85);
        };
        auto badOverflow = divide();
        w.emit({0x48, 0x8b, 0xd0, 0x81, 0xc2});
        w.u32(32000);
        w.absolute(reverseReturn);
        w.target(oldDivide);
        auto badOriginal = divide();
        w.emit({0x48, 0x8b, 0xd0});
        w.absolute(reverseReturn);
        w.target(badRange);
        w.target(badOverflow);
        w.target(badOriginal);
        w.emit({0xba});
        w.u32(0xffff);
        w.absolute(reverseReturn);
        return w.data;
    }

  private:
    struct Writer
    {
        std::vector<unsigned char> data;
        void emit(std::initializer_list<unsigned char> b) { data.insert(data.end(), b); }
        void u32(std::uint32_t x)
        {
            auto p = reinterpret_cast<unsigned char *>(&x);
            data.insert(data.end(), p, p + 4);
        }
        void u64(std::uint64_t x)
        {
            auto p = reinterpret_cast<unsigned char *>(&x);
            data.insert(data.end(), p, p + 8);
        }
        std::size_t branch(unsigned char condition = 0)
        {
            if (condition)
                emit({0x0f, condition});
            else
                emit({0xe9});
            auto at = data.size();
            u32(0);
            return at;
        }
        void target(std::size_t at)
        {
            auto displacement = static_cast<std::int32_t>(data.size() - at - 4);
            std::memcpy(data.data() + at, &displacement, 4);
        }
        void absolute(std::uintptr_t p)
        {
            emit({0xff, 0x25, 0, 0, 0, 0});
            u64(p);
        }
    };
    void *code_ = nullptr;
    bool published_ = false;
};
}
