#pragma once
#include "formats/map_document.hpp"
#include <cstdint>

namespace rsr::map::bsp
{
// TF2 collision packets encode physical NPC surfaces with PHYSICSCLIP,
// MONSTERCLIP and optical contents, without the legacy solid bits.
// Actor-only clips must remain exclusions, never walkable ground.
constexpr bool navigation_reverse_winding(std::uint32_t mask) noexcept
{
    // Full player/NPC/titan clip with NOCLIMB describes the collision
    // envelope, including its enormous ceiling and underside. Keep it
    // on the clip-only path even when optical contents are present.
    constexpr std::uint32_t actor_shell = 0x10000u | 0x20000u | 0x200000u | 0x100000u;
    return (mask & actor_shell) != actor_shell && !(mask & 0x400bu) && (mask & 0x20200u) == 0x20200u && (mask & 0xc0u);
}
constexpr bool navigation_surface(std::uint32_t mask) noexcept
{
    return (mask & 0x400bu) || navigation_reverse_winding(mask);
}
// Clip made of these outward triangles that NPCs climb: it stops NPCs and slopes gently enough to stand on, as a ramp
// over stairs does. Clips with only level tops stay exclusions, like the actor shells.
constexpr bool navigation_climbs(std::uint32_t mask) noexcept
{
    constexpr std::uint32_t actor_shell = 0x10000u | 0x20000u | 0x200000u | 0x100000u;
    return !navigation_surface(mask) && (mask & 0x20000u) && (mask & actor_shell) != actor_shell;
}
inline bool navigation_slope(Vec3 a, Vec3 b, Vec3 c, double min_floor_normal) noexcept
{
    const auto normal = cross(b - a, c - a);
    const double size = length(normal);
    return size > 1e-8 && min_floor_normal > 0 && normal.z >= min_floor_normal * size && normal.z < .9999 * size;
}
static_assert(navigation_climbs(0xa30000u) && !navigation_climbs(1u) && !navigation_climbs(0xfb0280u));
static_assert(navigation_surface(1u) && !navigation_reverse_winding(1u));
static_assert(navigation_reverse_winding(0xeb0280u) && navigation_reverse_winding(0xe30240u));
static_assert(!navigation_surface(0xfb0280u));
static_assert(!navigation_surface(0xa30000u) && !navigation_surface(0xc80280u));
}
