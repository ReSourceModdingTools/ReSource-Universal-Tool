// ReSource S3 asset tracker sidecar storage; native patch profile supplied separately.
// This header does not find a process, patch code, or install a hook.
#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <limits>
namespace resource::assettracker
{
constexpr std::uint32_t stockCapacity = 0x20000, expandedCapacity = 0x40000;
constexpr std::size_t trackerStride = 24;
constexpr std::uint32_t stockMaterialSlots = 32768, materialSlots = 65536;
struct NativeFixedArray
{
    std::uint32_t head, highWater, stride, capacity;
    void *buffer;
    std::uint32_t used, padding;
};
static_assert(sizeof(NativeFixedArray) == 32 && offsetof(NativeFixedArray, buffer) == 16);
struct NativeHash
{
    std::uint32_t count, capacity;
    std::uint32_t *items;
    std::int32_t *buckets;
    std::uint32_t firstReusable, firstUnused;
    std::int32_t itemToAdd;
    std::uint32_t bucketToAdd, bucketMask;
};
static_assert(sizeof(NativeHash) == 48 && offsetof(NativeHash, bucketMask) == 40);
// Keep stock global layout and loadedAssets array in place. These allocations
// remain alive through all pak jobs and plugin shutdown, until process exit.
struct Storage
{
    void *allocation = nullptr;
    std::uint8_t *trackers = nullptr;
    std::uint32_t *hashItems = nullptr;
    std::uintptr_t *materialPointers = nullptr;
    std::uint16_t *feedbackEntries = nullptr;
    std::uint32_t capacity = 0;
    std::int32_t foldedTrackerBias = 0;
    bool AllocateNear(std::uintptr_t nativeGlobal, std::uint32_t count = expandedCapacity)
    {
        if (allocation || count <= stockCapacity || (count & (count - 1)))
            return false;
        SYSTEM_INFO info{};
        GetSystemInfo(&info);
        const std::size_t gran = info.dwAllocationGranularity;
        const std::size_t need =
            count * trackerStride + 24 + count * sizeof(std::uint32_t) + materialSlots * sizeof(std::uintptr_t) +
            materialSlots * sizeof(std::uint16_t);
        const std::uintptr_t center = nativeGlobal & ~std::uintptr_t(gran - 1);
        const int signs[] = {1, -1};
        for (std::uintptr_t delta = gran; delta < 0x70000000; delta += gran)
        {
            for (int sign : signs)
            {
                const auto candidate = sign > 0 ? center + delta : center - delta;
                if (candidate < gran)
                    continue;
                auto *raw = static_cast<std::uint8_t *>(
                    VirtualAlloc(reinterpret_cast<void *>(candidate), need, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
                if (!raw)
                    continue;
                // Native folded access uses (index+bias)*3*8. Match its residue exactly,
                // allowing its existing imm32 bias to redirect only tracker accesses.
                std::uintptr_t p = reinterpret_cast<std::uintptr_t>(raw);
                p += (nativeGlobal + trackerStride - p % trackerStride) % trackerStride;
                const auto difference = static_cast<std::int64_t>(p) - static_cast<std::int64_t>(nativeGlobal);
                const auto bias = difference / static_cast<std::int64_t>(trackerStride);
                if (difference % trackerStride || bias < std::numeric_limits<std::int32_t>::min() ||
                    bias > std::numeric_limits<std::int32_t>::max())
                {
                    VirtualFree(raw, 0, MEM_RELEASE);
                    continue;
                }
                allocation = raw;
                trackers = reinterpret_cast<std::uint8_t *>(p);
                hashItems = reinterpret_cast<std::uint32_t *>(trackers + count * trackerStride);
                materialPointers = reinterpret_cast<std::uintptr_t *>(hashItems + count);
                // Starts as the engine starts its own: no material has an entry. Entries
                // left by an earlier readback are cleared by the engine before the next.
                feedbackEntries = reinterpret_cast<std::uint16_t *>(materialPointers + materialSlots);
                std::memset(feedbackEntries, 0xff, materialSlots * sizeof(std::uint16_t));
                capacity = count;
                foldedTrackerBias = static_cast<std::int32_t>(bias);
                return true;
            }
        }
        return false;
    }
    // Only for a rejected install before native pointers/patches are published.
    void DiscardUnpublished()
    {
        if (allocation)
            VirtualFree(allocation, 0, MEM_RELEASE);
        *this = {};
    }
};
// Required sequence for the owner of the verified native patch profile:
// 1. Pin DLL and verify executable hash + every before-byte site.
// 2. Require pre-init/empty state. Allocate sidecar and prepare every new rel32,
//    foldedTrackerBias, pool capacity/masks/init bounds and hash-item binding.
// 3. Acquire all writable pages, then commit the complete patch transaction.
// 4. Native initialization builds the new pool/free list and hash metadata;
//    do not guess free-slot generation encoding from a plain sequential list.
// 5. Original native buckets remain 0x40000; loadedAssets and its mask remain
//    unchanged. Verify hash.capacity == 0x40000 and hash.items==sidecar.hashItems.
// 6. Keep storage pinned until process exit, including reload and shutdown jobs.
} // namespace
