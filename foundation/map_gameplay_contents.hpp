#pragma once
#include <cstdint>
namespace rsr::map
{
// Authored movement restrictions only. SOLID is a compiler transport concern,
// separate from these CONTENTS bits and from legacy Face::flags/SURF values.
enum class GameplayContents : std::uint32_t
{
    None = 0,
    NoGrapple = 0x800,
    NoClimb = 0x100000
};
constexpr std::uint32_t gameplay_contents_bits(GameplayContents value)
{
    return static_cast<std::uint32_t>(value);
}
constexpr GameplayContents operator|(GameplayContents a, GameplayContents b)
{
    return static_cast<GameplayContents>(gameplay_contents_bits(a) | gameplay_contents_bits(b));
}
constexpr GameplayContents operator&(GameplayContents a, GameplayContents b)
{
    return static_cast<GameplayContents>(gameplay_contents_bits(a) & gameplay_contents_bits(b));
}
constexpr bool valid_gameplay_contents(GameplayContents value)
{
    return (gameplay_contents_bits(value) & ~0x100800u) == 0;
}
void test_map_gameplay_collision();
}
