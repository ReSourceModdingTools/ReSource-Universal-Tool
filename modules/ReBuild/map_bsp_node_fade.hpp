#pragma once

// Lump 0x27 word of a cell AABB tree node (lump 0x77) of rBSP v47, shared by every writer and checker.
//
//   word = min(65535, ceil((F + H) / sqrt(12)))
//   F = largest fade distance of any object in the node's subtree; a world mesh never fades (infinite)
//   H = half the diagonal of the node's box
// The engine never culls 0xFFFF and otherwise skips the node and its whole
// subtree by distance, so a parent's word is never below its largest child's. An empty root stores 0.

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace rsr::map::bsp
{
inline constexpr std::uint16_t NodeFadeNever = 0xFFFF;                               // u16 field: largest storable word
inline constexpr double NodeFadeInfinite = std::numeric_limits<double>::infinity(); // fade distance of a world mesh

template <class Low, class High> double node_box_half_diagonal(const Low &lo, const High &hi)
{
    double squared = 0.0;
    for (int k = 0; k < 3; ++k)
    {
        const double size = double(hi[k]) - double(lo[k]);
        squared += size * size;
    }
    return std::sqrt(squared) * 0.5;
}

// subtree_objects = number of object references in the node's subtree (lump 0x25 total).
inline std::uint16_t node_fade_word(std::size_t subtree_objects, double largest_fade, double half_diagonal)
{
    if (subtree_objects == 0)
        return 0;
    const double word = std::ceil((largest_fade + half_diagonal) / std::sqrt(12.0));
    return word < double(NodeFadeNever) ? std::uint16_t(word < 0.0 ? 0.0 : word) : NodeFadeNever;
}
} // namespace rsr::map::bsp
