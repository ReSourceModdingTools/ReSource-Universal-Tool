#pragma once
#include "tracker_storage.hpp"
#include <vector>
#include <cstring>
#include <stdexcept>
namespace resource::assettracker
{
struct Migration
{
    NativeFixedArray pool;
    NativeHash hash;
    std::uint32_t freeCount = 0, oldHead = 0, oldTail = 0, oldUsed = 0;
};
inline Migration PrepareMigration(const NativeFixedArray &old, const NativeHash &hash, Storage &storage)
{
    auto need = [](bool ok, const char *why) {
        if (!ok)
            throw std::runtime_error(why);
    };
    need(old.capacity == stockCapacity && old.stride == trackerStride,
         "Unrecognized stock tracker pool capacity/stride");
    need(old.head <= stockCapacity && old.highWater <= stockCapacity && old.used <= stockCapacity,
         "Stock tracker pool metadata out of range");
    need(hash.capacity == stockCapacity && hash.count <= stockCapacity && hash.firstUnused <= stockCapacity,
         "Unrecognized stock tracker hash metadata");
    need(old.buffer && hash.items && hash.buckets && hash.bucketMask == 0x3ffff, "Missing stock tracker/hash backing");
    need(storage.capacity == expandedCapacity && storage.trackers && storage.hashItems,
         "Expanded tracker storage unavailable");
    std::memcpy(storage.trackers, old.buffer, stockCapacity * trackerStride);
    std::memcpy(storage.hashItems, hash.items, stockCapacity * sizeof(std::uint32_t));
    std::memset(storage.hashItems + stockCapacity, 0, (expandedCapacity - stockCapacity) * sizeof(std::uint32_t));
    std::vector<unsigned char> seen(stockCapacity, 0);
    std::uint32_t cursor = old.head, last = stockCapacity, count = 0;
    constexpr std::uint32_t oldMask = stockCapacity * 2 - 1;
    while (cursor != stockCapacity)
    {
        need(cursor < stockCapacity && !seen[cursor], "Invalid or cyclic native tracker free chain");
        seen[cursor] = 1;
        std::uint32_t word;
        auto *record = storage.trackers + cursor * trackerStride;
        std::memcpy(&word, record, 4);
        const std::uint32_t next = word & oldMask;
        need(next <= stockCapacity, "Native tracker free chain link exceeds stock sentinel");
        // Only free-record generation bits move. Live tracker bytes and their indices
        // remain untouched. Existing sentinel N now links to first new free slot N.
        const std::uint32_t encoded = next | ((word & ~oldMask) << 1);
        std::memcpy(record, &encoded, 4);
        last = cursor;
        cursor = next;
        ++count;
    }
    need(count == stockCapacity - old.used, "Native free chain count does not match live tracker count");
    need(old.highWater == (count ? last : stockCapacity), "Native tracker FIFO tail does not match free chain");
    for (std::uint32_t i = stockCapacity; i < expandedCapacity; ++i)
    {
        const std::uint32_t next = i + 1;
        std::memcpy(storage.trackers + i * trackerStride, &next, 4);
    }
    Migration result{old, hash, count, old.head, old.highWater, old.used};
    result.pool.buffer = storage.trackers;
    result.pool.capacity = expandedCapacity;
    result.pool.highWater = expandedCapacity - 1;
    result.hash.items = storage.hashItems;
    result.hash.capacity = expandedCapacity;
    return result;
}
} // namespace
