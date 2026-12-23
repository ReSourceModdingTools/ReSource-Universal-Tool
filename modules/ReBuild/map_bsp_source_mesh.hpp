#pragma once
#include "modules/ReBuild/map_water_candidate_validate.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
namespace rsr::map::bsp
{
// S3 mesh byte +0x0B for a TF|2 mesh byte. S3 addresses rows 0 to 62 of lump 0x2A; everything above means
// "no cubemap" and is stored as 255, the way retail maps write it.
constexpr std::uint8_t source_mesh_cubemap(std::uint8_t source)
{
    return source < mesh_cubemap_none ? source : std::uint8_t(0xff);
}
// True when the lump 0x4F rows [first, next) hold exactly one mesh: its triangles and, for an odd count, optionally the
// extra triangle that repeats the last index. Analysis stages leave that triangle out; the batch merge adds it.
inline bool mesh_owns_index_rows(std::span<const std::uint8_t> indices, std::size_t first, std::size_t triangles,
                                 std::size_t next)
{
    const auto end = first + triangles * 3;
    if (!triangles || next > indices.size() / 2 || next < end)
        return false;
    if (next == end)
        return true;
    if (next != first + mesh_index_rows(triangles))
        return false;
    const auto last = indices.subspan((end - 1) * 2, 2);
    for (auto row = end; row < next; ++row)
        if (!std::ranges::equal(indices.subspan(row * 2, 2), last))
            return false;
    return true;
}
}
