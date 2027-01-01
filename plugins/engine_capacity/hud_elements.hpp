#pragma once
#include "native_patch.hpp"
#include <algorithm>
#include <cstdio>
#include <map>
#include <mutex>
#include <string>

namespace resource::assettracker
{
// Every panel that a client or UI script asks for gets a script element. The manager of a script engine keeps them in
// an array of 8,000 inside itself. An element stays as long as its panel, because scripts keep what they asked for,
// so menus that are closed still count. Here each manager has an array of its own that grows with what the scripts
// ask for. The place of the stock array holds the address of the new one, so the code that walks the array only loads
// that address instead of computing it. The game counts the elements with a signed 32-bit number: that is the range
// reserved for the addresses, and memory is taken only for what is used.
class HudElements
{
  public:
    using Patch = native::Patch;
    using Log = void (*)(const char *);
    static constexpr std::int32_t stockElements = 0x1f40;
    static constexpr std::size_t elements = INT32_MAX;
    static constexpr std::size_t arrayAt = 0x18, countAt = 0xfa18;
    static_assert(arrayAt + stockElements * sizeof(void *) == countAt);

    std::vector<Patch> Prepare(std::uintptr_t host, Log log)
    {
        using namespace native;
        Need(!stubs_, "HUD elements already prepared");
        static constexpr const char *differs = "HUD element code differs";
        const auto code = [&](std::uint32_t rva, std::initializer_list<unsigned char> bytes) {
            return Expect(host + rva, bytes, differs);
        };
        // The 3 loops over all elements: "lea" of the array becomes "mov" of its address.
        auto forget = code(0x97a15f, {0x48, 0x8d, 0x75, 0x18}); // lea rsi,[rbp+18]
        auto find = code(0x98d9b6, {0x4c, 0x8d, 0x69, 0x18});   // lea r13,[rcx+18]
        auto sweep = code(0x98daf9, {0x49, 0x8d, 0x5f, 0x18});  // lea rbx,[r15+18]
        for (auto *loop : {&forget, &find, &sweep})
            loop->after[1] = 0x8b;
        // A new element: cmp dword [rcx+fa18],8000; jl
        auto room = code(0x98dbc8, {0x81, 0xb9, 0x18, 0xfa, 0x00, 0x00, 0x40, 0x1f, 0x00, 0x00, 0x7c, 0x19});
        code(0x98dc2e, {0x48, 0x63, 0x83, 0x18, 0xfa, 0x00, 0x00}); // movsxd rax,[rbx+fa18]
        auto append = code(0x98dc35, {0x48, 0x89, 0x7c, 0xc3, 0x18}); // mov [rbx+rax*8+18],rdi
        // An element that goes: the last one takes its place.
        auto moveLast = code(0x98e536, {0x48, 0x8b, 0x4c, 0xcf, 0x10, 0x48, 0x89, 0x4c, 0xf7, 0x18});
        auto last = code(0x98e584, {0x48, 0x8b, 0x5c, 0xdf, 0x10}); // mov rbx,[rdi+rbx*8+10]
        auto moveLastAll = code(0x98e623, {0x48, 0x8b, 0x4c, 0xc7, 0x18, 0x48, 0x89, 0x4c, 0xf7, 0x18});
        // The manager goes: its elements first, then itself.
        auto destroyLast = code(0x97ce06, {0x48, 0x8b, 0x54, 0xd3, 0x10}); // mov rdx,[rbx+rdx*8+10]
        auto destroyed = code(0x97ce1a, {0x48, 0x8d, 0x8b, 0x30, 0xfa, 0x00, 0x00}); // lea rcx,[rbx+fa30]

        stubs_ = AllocateNear(host, stubBytes);
        Need(stubs_ != nullptr, "Could not allocate the HUD element code near the game code");
        Code stubs(stubs_, stubBytes);
        const auto replace = [&](Patch &patch, std::initializer_list<unsigned char> bytes) {
            Jump(patch, stubs.Here());
            stubs.Bytes(bytes);
            stubs.JumpTo(patch.address + patch.before.size());
        };
        const auto call = [&](auto function) {
            stubs.Bytes({0x48, 0xb8}); // mov rax,<function>; call rax
            stubs.U64(reinterpret_cast<std::uint64_t>(function));
            stubs.Bytes({0xff, 0xd0});
        };
        Jump(room, stubs.Here());
        call(&Room);                 // rcx is the manager
        stubs.Bytes({0x84, 0xc0});   // test al,al
        stubs.JumpIf(5, host + 0x98dbed);
        stubs.JumpTo(host + 0x98dbd4); // out of memory: the message of the game

        Jump(destroyed, stubs.Here());
        stubs.Bytes({0x48, 0x8b, 0xcb}); // mov rcx,rbx
        call(&Release);
        stubs.Bytes({0x48, 0x8d, 0x8b, 0x30, 0xfa, 0x00, 0x00});
        stubs.JumpTo(host + 0x97ce21);

        replace(append, {0x48, 0x8b, 0x4b, 0x18,        // mov rcx,[rbx+18]
                         0x48, 0x89, 0x3c, 0xc1});      // mov [rcx+rax*8],rdi
        replace(moveLast, {0x48, 0x8b, 0x47, 0x18,        // mov rax,[rdi+18]
                           0x48, 0x8b, 0x4c, 0xc8, 0xf8,  // mov rcx,[rax+rcx*8-8]
                           0x48, 0x89, 0x0c, 0xf0});      // mov [rax+rsi*8],rcx
        replace(last, {0x48, 0x8b, 0x47, 0x18,            // mov rax,[rdi+18]
                       0x48, 0x8b, 0x5c, 0xd8, 0xf8});    // mov rbx,[rax+rbx*8-8]
        replace(moveLastAll, {0x48, 0x8b, 0x57, 0x18,     // mov rdx,[rdi+18]
                              0x48, 0x8b, 0x0c, 0xc2,     // mov rcx,[rdx+rax*8]
                              0x48, 0x89, 0x0c, 0xf2});   // mov [rdx+rsi*8],rcx
        replace(destroyLast, {0x48, 0x8b, 0x43, 0x18,     // mov rax,[rbx+18]
                              0x48, 0x8b, 0x54, 0xd0, 0xf8}); // mov rdx,[rax+rdx*8-8]
        DWORD old = 0;
        Need(VirtualProtect(stubs_, stubBytes, PAGE_EXECUTE_READ, &old) != 0, "Could not publish the HUD elements");
        FlushInstructionCache(GetCurrentProcess(), stubs_, stubBytes);
        log_ = log;
        patches_ = {forget,   find, sweep,       room,        append,
                    moveLast, last, moveLastAll, destroyLast, destroyed};
        return patches_;
    }
    void Publish() { published_ = true; }
    void DiscardUnpublished()
    {
        if (published_ || !stubs_)
            return;
        VirtualFree(stubs_, 0, MEM_RELEASE);
        stubs_ = nullptr;
    }
    bool Active() const
    {
        if (!published_)
            return false;
        for (const auto &patch : patches_)
            if (std::memcmp(reinterpret_cast<const void *>(patch.address), patch.after.data(), patch.after.size()))
                return false;
        return true;
    }
    // The elements of every script engine that has some now.
    static std::string Used()
    {
        std::lock_guard lock(mutex_);
        std::string text;
        for (const auto &[manager, array] : arrays_)
            text += (text.empty() ? "" : " + ") + std::to_string(Count(manager));
        return text.empty() ? "0" : text;
    }
    static std::int32_t Most() { return most_; }

  private:
    struct Array
    {
        void **first;
        std::size_t committed;
        bool told;
    };
    static std::int32_t &Count(unsigned char *manager)
    {
        return *reinterpret_cast<std::int32_t *>(manager + countAt);
    }
    // Before an element is added: the array of this manager has room for it. The address never changes, because the
    // loops of the game keep it.
    static bool Room(unsigned char *manager) noexcept
    try
    {
        std::lock_guard lock(mutex_);
        const auto used = std::size_t(Count(manager));
        if (used >= elements)
            return false;
        auto found = arrays_.find(manager);
        if (found == arrays_.end())
        {
            auto *first = VirtualAlloc(nullptr, elements * sizeof(void *), MEM_RESERVE, PAGE_READWRITE);
            if (!first)
                return false;
            found = arrays_.emplace(manager, Array{static_cast<void **>(first), 0, false}).first;
        }
        auto &array = found->second;
        if (used >= array.committed)
        {
            const auto more = std::min(std::size_t(stockElements), elements - array.committed);
            if (!VirtualAlloc(array.first + array.committed, more * sizeof(void *), MEM_COMMIT, PAGE_READWRITE))
                return false;
            array.committed += more;
        }
        std::memcpy(manager + arrayAt, &array.first, sizeof(array.first));
        most_ = std::max(most_, std::int32_t(used + 1));
        if (used >= std::size_t(stockElements) && !array.told && log_)
        {
            array.told = true;
            char text[160];
            std::snprintf(text, sizeof(text), "HUD elements of a script engine passed the %d of the game; room for %zu now",
                          stockElements, array.committed);
            log_(text);
        }
        return true;
    }
    catch (const std::bad_alloc &)
    {
        return false;
    }
    static void Release(unsigned char *manager) noexcept
    {
        std::lock_guard lock(mutex_);
        const auto found = arrays_.find(manager);
        if (found == arrays_.end())
            return;
        VirtualFree(found->second.first, 0, MEM_RELEASE);
        arrays_.erase(found);
    }

    static constexpr std::size_t stubBytes = 0x1000;
    static inline std::mutex mutex_;
    static inline std::map<unsigned char *, Array> arrays_;
    static inline std::int32_t most_ = 0;
    static inline Log log_ = nullptr;
    unsigned char *stubs_ = nullptr;
    std::vector<Patch> patches_;
    bool published_ = false;
};
} // namespace resource::assettracker
