#pragma once
#include <bit>
#include <cstdint>
#include <cstring>
#include <span>
#include <type_traits>
#include <vector>

namespace rsr::world_index
{
// A page starts on a triangle boundary. Keep representatives as offsets into
// the source, so staging does not duplicate the full vertex and tangent data.
struct Page
{
    std::vector<std::uint32_t> corners, representatives;
};

template <class V, class T>
Page pack(std::span<const V> vertices, std::span<const T> frames, std::span<const std::uint32_t> boundaries,
          std::size_t base)
{
    static_assert(sizeof(V) == 64 && sizeof(T) == 8);
    static_assert(std::is_trivially_copyable_v<V> && std::is_trivially_copyable_v<T>);
    Page result;
    result.corners.reserve(vertices.size());
    result.representatives.reserve(vertices.size());
    // At most half full. Slots store one-based representative IDs. A new
    // object/material interval ignores all slots from preceding intervals.
    std::vector<std::uint32_t> slots(std::bit_ceil(vertices.size() * 2));
    const auto mask = slots.size() - 1;
    std::size_t start = 0;
    for (std::uint32_t i = 0; i < vertices.size(); ++i)
    {
        while (!boundaries.empty() && boundaries.front() <= base + i)
        {
            start = result.representatives.size();
            boundaries = boundaries.subspan(1);
        }
        std::uint64_t h = 0x9e3779b97f4a7c15ull;
        auto mix = [&](const void *p) {
            std::uint64_t word;
            std::memcpy(&word, p, 8);
            h = (h ^ word) * 0xff51afd7ed558ccdull;
            h ^= h >> 29;
        };
        for (std::size_t k = 0; k < sizeof(V); k += 8)
            mix(reinterpret_cast<const unsigned char *>(&vertices[i]) + k);
        if (!frames.empty())
            mix(&frames[i]);
        for (auto s = h & mask;; s = (s + 1) & mask)
        {
            auto &slot = slots[s];
            if (slot <= start)
            {
                result.representatives.push_back(i);
                slot = static_cast<std::uint32_t>(result.representatives.size());
            }
            else
            {
                const auto j = result.representatives[slot - 1];
                if (std::memcmp(&vertices[i], &vertices[j], sizeof(V)) ||
                    (!frames.empty() && std::memcmp(&frames[i], &frames[j], sizeof(T))))
                    continue;
            }
            result.corners.push_back(slot - 1);
            break;
        }
    }
    return result;
}
}
