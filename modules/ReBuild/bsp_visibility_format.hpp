#pragma once
// Field widths of the BSP visibility lumps (0x6a-0x7b), shared by the BSP37->47
// conversion and the portal loader. Everything not listed here is a u32 row
// count bounded only by its lump bytes.
#include <cstdint>
#include <limits>
namespace rsr::map::visibility_format
{
// Cell, door and edge references are u16 rows; 0xffff is the "none" sentinel.
inline constexpr std::uint32_t u16_none = (std::numeric_limits<std::uint16_t>::max)();
// Number of rows a u16 index (0..0xffff) can address.
inline constexpr std::uint32_t u16_rows = u16_none + 1u;
// Cell AABB tree words pack {first:22 bits at bit 8, count:8 bits} for both
// children and object references.
inline constexpr unsigned packed_index_bits = 22, packed_count_bits = 8;
inline constexpr std::uint32_t packed_index_rows = 1u << packed_index_bits;
inline constexpr std::uint32_t packed_count_max = (1u << packed_count_bits) - 1u;
// A packed range may run past its 22-bit first index by up to packed_count_max rows.
inline constexpr std::uint32_t packed_range_rows = packed_index_rows + packed_count_max;
}
