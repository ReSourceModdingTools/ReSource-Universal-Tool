#pragma once
// Invisible ramps over stairs. The game's maps lay a clip brush along a flight so players and NPCs glide up it instead
// of stepping from edge to edge, while bullets and grenades pass the clip and hit the steps.
#include "formats/map_compile.hpp"
#include <span>
#include <vector>

namespace rsr::map
{
// One clip brush (ID 0) per flight found in the boxes, or nothing when they form none. A flight is 2 or more boxes that
// rise along x or y by equal steps, each touching the next; its last box may be deeper, such as a landing or a wall.
// Every flight of a staircase with landings gets its own ramp. The ramp runs through the front edge of every step, so
// it starts 1 step in front of the first one. Flights too steep to stand on get none. walkable_steps is for boxes that
// were not made as stairs: it leaves out rises that nobody walks up without jumping, and rises that do not repeat.
std::vector<Brush> stair_ramps(std::span<const CompileBounds> boxes, bool walkable_steps = false);
}
