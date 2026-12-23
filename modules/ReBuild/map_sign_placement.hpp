#pragma once
// Finds a free place for a standing sign: beside what it describes, on the ground, and out of everything drawn.
#include "formats/map_prop_seating.hpp"
#include <cstddef>
#include <vector>
namespace rsr::map
{
struct SignBox
{
    Vec3 low, high;
};
struct SignScene
{
    std::vector<SignBox> solid;                // everything drawn that a sign must stay out of
    std::vector<ScatterSurfaceTriangle> land;  // sculpted ground, which a sign stands on
    double floor{};                            // height of the ground where there is no land
};
// A sign turns to its reader, so it needs the square around the circle it turns in. Heights are above the ground.
struct SignPanel
{
    double width{}, bottom{}, top{};
    double reach{}; // distance it is read from
    double sunk{};  // how far it goes on below `bottom`, hidden while the ground is there
};
// The ground under the whole square of a sign at (x, y): its highest point.
double sign_ground(const SignScene &, const SignPanel &, double x, double y);
// What a sign standing at `at` cuts into; positions in scene.solid.
std::vector<std::size_t> sign_overlaps(const SignScene &, const SignPanel &, Vec3 at);
// Whether any land reaches into the sign.
bool sign_buried(const SignScene &, const SignPanel &, Vec3 at);
// Where to stand it: the free place nearest to the middle of the near (low y) side of `content`, where players come
// from; else the nearest one on any side; else on top of the content. `reach` bounds the first two.
Vec3 place_sign_at(const SignScene &, const SignPanel &, const SignBox &content);
} // namespace rsr::map
