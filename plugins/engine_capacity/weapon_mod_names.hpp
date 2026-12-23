#pragma once
#include <windows.h>
#include <cstdint>
#include <cstring>
#include <stdexcept>

namespace resource::assettracker
{
// S3 native mod IDs are signed 16-bit; 0x7fff is the invalid sentinel.
// This relocates data globals only. All native readers/interning remain intact.
class WeaponModNamePool
{
  public:
    static constexpr std::uintptr_t stateRva = 0x25c4d1b0;
    static constexpr std::uintptr_t stockArenaRva = 0x295075f0, stockTableRva = 0x295067d0;
    static constexpr std::uint32_t stockBytes = 0x1c00, stockSlots = 0x1c0;
    // Capacity comes from the native ID width: every ID below the 0x7fff sentinel is addressable.
    // The arena keeps the stock bytes-per-slot ratio so names and slots exhaust together as before.
    static constexpr std::uint32_t invalidModId = 0x7fff;
    static constexpr std::uint32_t expandedSlots = invalidModId;
    static constexpr std::uint32_t expandedBytes = expandedSlots * (stockBytes / stockSlots);
    struct State
    {
        char *arena;
        char **names;
        std::uint32_t bytes, slots;
    };
    static_assert(sizeof(State) == 24 && expandedSlots <= invalidModId && stockBytes % stockSlots == 0);
    void Prepare(std::uintptr_t host, bool client)
    {
        Need(!prepared_ && !published_, "Weapon mod-name storage already prepared");
        const auto currentState = client ? 0x24c7c970 : stateRva;
        const auto currentArena = client ? 0x2859e490 : stockArenaRva;
        const auto currentTable = client ? 0x2859d670 : stockTableRva;
        state_ = reinterpret_cast<State *>(host + currentState);
        before_ = *state_;
        Need(before_.arena == reinterpret_cast<char *>(host + currentArena) &&
                 before_.names == reinterpret_cast<char **>(host + currentTable) && before_.bytes == stockBytes &&
                 before_.slots == stockSlots,
             "Weapon mod-name storage differs from reviewed S3 layout");
        // Only the CRT initializer references the fixed backing directly; native
        // lookup, mod parsing and script readers dereference these four globals.
        // Verify the exact initialization contract as well as native ID encoding.
        const unsigned char init[] = {0x48, 0x83, 0xec, 0x28, 0x48, 0x8d, 0x0d, 0x35, 0x54, 0x3a,
                                      0x29, 0xc7, 0x44, 0x24, 0x14, 0xc0, 0x01, 0x00, 0x00};
        const unsigned char clientInit[] = {0x48, 0x83, 0xec, 0x28, 0x48, 0x8d, 0x0d, 0xc5, 0xde, 0x47,
                                            0x28, 0xc7, 0x44, 0x24, 0x14, 0xc0, 0x01, 0x00, 0x00};
        const unsigned char invalid[] = {0xbb, 0xff, 0x7f, 0x00, 0x00};
        Need(
            !std::memcmp(reinterpret_cast<void *>(host + (client ? 0x1205c0 : 0x1621b0)), client ? clientInit : init,
                         sizeof(init)) &&
                !std::memcmp(reinterpret_cast<void *>(host + (client ? 0x8e5218 : 0xc75c98)), invalid, sizeof(invalid)),
            "Weapon mod-name initializer or ID width differs from reviewed S3");
        owned_ = static_cast<unsigned char *>(VirtualAlloc(nullptr, expandedBytes + expandedSlots * sizeof(char *),
                                                           MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        Need(owned_ != nullptr, "Could not allocate expanded native mod-name storage");
        after_ = {reinterpret_cast<char *>(owned_), reinterpret_cast<char **>(owned_ + expandedBytes), expandedBytes,
                  expandedSlots};
        std::memcpy(after_.arena, before_.arena, stockBytes);
        std::size_t next = 0;
        bool freeFound = false;
        for (std::uint32_t i = 0; i < stockSlots; ++i)
        {
            const auto ptr = before_.names[i];
            if (freeFound)
            {
                Need(ptr == nullptr, "Unexpected occupied mod-name entry after free slot");
                continue;
            }
            Need(ptr == before_.arena + next && next < stockBytes,
                 "Native mod-name arena packing is invalid or exhausted");
            after_.names[i] = after_.arena + next;
            const auto *end = static_cast<const char *>(std::memchr(ptr, 0, stockBytes - next));
            Need(end != nullptr, "Native mod-name entry is not terminated within its arena");
            if (end == ptr)
            {
                freeFound = true;
                used_ = i;
                usedBytes_ = static_cast<std::uint32_t>(next);
            }
            else
                next = std::size_t(end - before_.arena) + 1;
        }
        Need(freeFound, "Native mod-name slot table already exhausted; restart required");
        prepared_ = true;
    }
    void Verify() const
    {
        Need(prepared_ && !std::memcmp(state_, &before_, sizeof(State)),
             "Native mod-name metadata changed during migration");
        Need(!std::memcmp(before_.arena, after_.arena, stockBytes), "Native mod-name arena changed during migration");
        for (std::uint32_t i = 0; i < stockSlots; ++i)
        {
            auto *expected = after_.names[i] ? before_.arena + (after_.names[i] - after_.arena) : nullptr;
            Need(before_.names[i] == expected, "Native mod-name table changed during migration");
        }
    }
    void Publish() noexcept
    {
        *state_ = after_;
        published_ = true;
    }
    void DiscardUnpublished()
    {
        if (!published_ && owned_)
        {
            VirtualFree(owned_, 0, MEM_RELEASE);
            owned_ = nullptr;
            prepared_ = false;
        }
    }
    bool Active() const { return published_ && !std::memcmp(state_, &after_, sizeof(State)); }
    std::uint32_t Used() const { return used_; }
    std::uint32_t UsedBytes() const { return usedBytes_; }

  private:
    static void Need(bool condition, const char *why)
    {
        if (!condition)
            throw std::runtime_error(why);
    }
    State *state_ = nullptr;
    State before_{}, after_{};
    unsigned char *owned_ = nullptr;
    std::uint32_t used_ = 0, usedBytes_ = 0;
    bool prepared_ = false, published_ = false;
};
class WeaponModNameStorage
{
  public:
    void Prepare(std::uintptr_t host)
    {
        server_.Prepare(host, false);
        client_.Prepare(host, true);
    }
    void Verify() const
    {
        server_.Verify();
        client_.Verify();
    }
    void Publish() noexcept
    {
        server_.Publish();
        client_.Publish();
    }
    void DiscardUnpublished()
    {
        server_.DiscardUnpublished();
        client_.DiscardUnpublished();
    }
    bool Active() const { return server_.Active() && client_.Active(); }
    std::uint32_t Used() const { return server_.Used() + client_.Used(); }
    std::uint32_t UsedBytes() const { return server_.UsedBytes() + client_.UsedBytes(); }

  private:
    WeaponModNamePool server_, client_;
};
}
