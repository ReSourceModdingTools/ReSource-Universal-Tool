#pragma once
// What stands between a noise and an ear: how many walls, how thick, and of what. Engine-free.
#include "../../../foundation/ai_spatial/sources.hpp"

#include <string>
#include <vector>

namespace npci
{
struct Wall
{
    float thickness = 0; // units along the line
    std::string surface; // the game's name of what the sound meets first
};

// In the order the sound meets them. 1 line there and 1 back per wall: where the way back enters a wall the way there
// leaves it. What overlaps is 1 wall.
std::vector<Wall> walls_between(spatial::TraceSource& traces, const Vec3& from, const Vec3& to);
} // namespace npci
