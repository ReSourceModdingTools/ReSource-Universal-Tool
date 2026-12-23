#pragma once
// Field widths the water compiler writes into BSP47 lumps. Counts not listed
// here are u32 and bounded by their lump bytes and free memory.
#include <cstdint>
#include <limits>
namespace rsr::map::water_format
{
// Mesh vertex/sort and material indices are u16 rows.
inline constexpr std::size_t u16_index_max = (std::numeric_limits<std::uint16_t>::max)();
inline constexpr std::size_t u16_rows = u16_index_max + 1;
// Sort keys carry the atlas page and water row as signed 16-bit values.
inline constexpr std::int32_t s16_max = (std::numeric_limits<std::int16_t>::max)();
inline constexpr std::int32_t s16_min = (std::numeric_limits<std::int16_t>::min)();
}
