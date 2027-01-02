// A ray over the navmesh that is walked to its end even when the caller has no room for the polygons it crosses.
#pragma once

#include <algorithm>
#include <cfloat>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace nav
{
struct RayHit
{
    std::uint32_t *path = nullptr; // room for the polygons on the way, or nothing
    float t = 0.0f;                // where the ray hits a wall, FLT_MAX when it is free
    float normal[3] = {};
    std::int32_t path_count = 0, max_path = 0;
    float path_cost = 0.0f;
    std::uint32_t start = 0;
};
static_assert(sizeof(RayHit) == 0x28);
static_assert(offsetof(RayHit, path_count) == 0x18);
static_assert(offsetof(RayHit, start) == 0x24);

using RayFn = std::uint32_t (*)(void *query, std::uint32_t start, const float *from, const float *to, void *filter, RayHit *hit);

constexpr std::uint32_t SUCCESS = 1u << 30, BUFFER_TOO_SMALL = 1u << 4, PARTIAL = 1u << 6;

// The game's own ray notes a full list and goes on to the end. The ray of the SDK stops there and calls the answer
// partial. The callers in the game give no list at all, so for them every ray ended at the first polygon. Such a ray
// runs again with a list that grows until it is long enough, and the caller gets what the game's own ray would say.
// `went_on` tells that the first answer was such a cut one and the caller got another.
inline std::uint32_t whole_ray(RayFn ray, void *query, std::uint32_t start, const float *from, const float *to, void *filter,
                               RayHit *hit, bool *went_on = nullptr)
{
    const RayHit given = *hit;
    const std::uint32_t first = ray(query, start, from, to, filter, hit);
    const auto cut = [](std::uint32_t status) { return (status & BUFFER_TOO_SMALL) && (status & PARTIAL); };
    if (!cut(first))
        return first;
    std::vector<std::uint32_t> path((std::max<std::size_t>)(64, static_cast<std::size_t>((std::max)(given.max_path, 0)) * 2));
    for (;; path.resize(path.size() * 2))
    {
        RayHit whole = given;
        whole.path = path.data();
        whole.max_path = static_cast<std::int32_t>(path.size());
        const std::uint32_t status = ray(query, start, from, to, filter, &whole);
        const auto count = static_cast<std::size_t>(std::clamp(whole.path_count, 0, whole.max_path));
        if (cut(status))
        {
            // A straight line crosses a polygon once. One that comes back would never end.
            std::vector<std::uint32_t> seen(path.begin(), path.begin() + static_cast<std::ptrdiff_t>(count));
            std::sort(seen.begin(), seen.end());
            if (count < path.size() || std::adjacent_find(seen.begin(), seen.end()) != seen.end())
                return first;
            continue;
        }
        const auto kept = (std::min)(count, static_cast<std::size_t>(given.path ? (std::max)(given.max_path, 0) : 0));
        std::copy_n(path.begin(), kept, given.path);
        whole.path = given.path;
        whole.max_path = given.max_path;
        whole.path_count = static_cast<std::int32_t>(kept);
        *hit = whole;
        if (went_on)
            *went_on = true;
        return kept < count ? status | BUFFER_TOO_SMALL : status;
    }
}
}
