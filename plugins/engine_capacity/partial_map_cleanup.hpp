#pragma once
#include "tracker_storage.hpp"
#include <array>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <vector>
namespace resource::assettracker
{
// The native map destructor calls map->cubemapTexture (+0x178) even when
// CMapLoadHelper::Init failed before creating it. Preserve all remaining
// teardown and the native clear immediately following this single call.
class PartialMapCubemapCleanup
{
  public:
    static constexpr std::uintptr_t releaseCallRva = 0x2565a9;
    struct Patch
    {
        std::uintptr_t address;
        std::vector<unsigned char> before, after;
    };
    static void ReleaseIfPresent(void *texture)
    {
        if (texture)
        {
            using Release = void (*)(void *);
            auto **table = *reinterpret_cast<void ***>(texture);
            reinterpret_cast<Release>(table[0x78 / sizeof(void *)])(texture);
        }
    }
    // Nothing to guard in a program that was built without the release, as the dedicated server.
    std::optional<Patch> Prepare(std::uintptr_t host)
    {
        if (pointerSlot_ || published_)
            throw std::runtime_error("Map cubemap cleanup already prepared");
        constexpr std::array<unsigned char, 6> original = {0x48, 0x8b, 0x01, 0xff, 0x50, 0x78};
        auto *call = reinterpret_cast<unsigned char *>(host + releaseCallRva);
        constexpr std::array<unsigned char, 6> removed = {0x90, 0x90, 0x90, 0x90, 0x90, 0x90};
        if (!std::memcmp(call, removed.data(), removed.size()))
            return std::nullopt;
        if (std::memcmp(call, original.data(), original.size()))
            throw std::runtime_error("Map cubemap release differs from reviewed S3 profile");
        SYSTEM_INFO info{};
        GetSystemInfo(&info);
        const auto gran = std::uintptr_t(info.dwAllocationGranularity);
        const auto center = reinterpret_cast<std::uintptr_t>(call) & ~(gran - 1);
        for (std::uintptr_t delta = gran; !pointerSlot_ && delta < 0x70000000; delta += gran)
        {
            for (int sign : {1, -1})
            {
                auto address = sign > 0 ? center + delta : center - delta;
                if (address < gran)
                    continue;
                pointerSlot_ = VirtualAlloc(reinterpret_cast<void *>(address), sizeof(void *), MEM_RESERVE | MEM_COMMIT,
                                            PAGE_READWRITE);
                if (pointerSlot_)
                    break;
            }
        }
        if (!pointerSlot_)
            throw std::runtime_error("Cannot allocate nearby map cubemap callback slot");
        auto callback = &ReleaseIfPresent;
        std::memcpy(pointerSlot_, &callback, sizeof(callback));
        DWORD old = 0;
        if (!VirtualProtect(pointerSlot_, sizeof(void *), PAGE_READONLY, &old))
            throw std::runtime_error("Cannot protect map cubemap callback slot");
        const auto distance = static_cast<std::int64_t>(reinterpret_cast<std::uintptr_t>(pointerSlot_)) -
                              static_cast<std::int64_t>(host + releaseCallRva + 6);
        if (distance < INT32_MIN || distance > INT32_MAX)
            throw std::runtime_error("Map cubemap callback slot outside signed displacement");
        std::vector<unsigned char> after = {0xff, 0x15, 0, 0, 0, 0};
        auto displacement = static_cast<std::int32_t>(distance);
        std::memcpy(after.data() + 2, &displacement, 4);
        return Patch{host + releaseCallRva, {original.begin(), original.end()}, std::move(after)};
    }
    void Publish() { published_ = true; }
    void DiscardUnpublished()
    {
        if (pointerSlot_ && !published_)
            VirtualFree(pointerSlot_, 0, MEM_RELEASE);
        if (!published_)
            pointerSlot_ = nullptr;
    }

  private:
    void *pointerSlot_ = nullptr;
    bool published_ = false;
};
}
