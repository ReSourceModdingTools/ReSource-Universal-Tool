// Walking on a navigation mesh: finding the polygon under a point, straight walks, wall runs, floods and paths
// whose cost is time in seconds plus what being seen on the way is worth. Engine-free.
#pragma once

#include <functional>
#include <limits>
#include <map>
#include <unordered_map>
#include <vector>

#include "sources.hpp"

namespace npci::spatial
{
struct Place
{
    PolyKey polygon = kNoPolygon;
    Vec3 position;
};

// The polygon under or next to a point. `reach` is how far to the side and `height` how far up or down it may be.
bool locate(const NavSource& nav, const Vec3& point, float reach, float height, Place& out);
// The nearest point of a polygon, its height taken from the polygon.
Vec3 closest_on_polygon(const Vec3& point, const NavPolygon& polygon);

struct Walk
{
    bool blocked = false;
    Place end;
    Vec3 wall; // direction along the wall that stopped the walk
};
// A straight walk over plain links.
Walk walk(const NavSource& nav, const Place& from, const Vec3& to);

// 1 wall edge of a polygon and where the wall goes on.
struct WallEdge
{
    PolyKey polygon = kNoPolygon;
    std::size_t edge = 0;
};
// The wall edge that starts where this one ends (forward) or ends where it starts. False at an open end.
// `slack` joins corners whose copies in 2 tiles differ a little.
bool next_wall(const NavSource& nav, const WallEdge& from, bool forward, float slack, WallEdge& out);

// How a person moves. A clip that would be faster than running counts as running, so a path estimate never lies.
struct Mover
{
    float speed = 0; // units per second
    std::uint32_t traverses = 0; // bit per traverse type the person can use
    std::map<std::uint8_t, float> traverse_seconds;
    // What a second on a zipline costs him, 1 is as much as a second on foot. 0: he takes none.
    float rides = 0;
    float ride_speed = 0; // the most ground any ride makes good in a second
};
// False when the mover cannot take the link.
bool link_seconds(const Mover& mover, std::uint8_t traverse, float length, float& out);

struct Reached
{
    float seconds = 0;
    Vec3 at;
    PolyKey from = kNoPolygon;
    std::uint8_t traverse = kWalk;
};
using Flood = std::unordered_map<PolyKey, Reached>;
// Whether somebody would set foot on a polygon. Empty: on all of them.
using Usable = std::function<bool(PolyKey, const NavPolygon&)>;
// Everything within `limit` seconds. `open` is set when time ran out first.
Flood flood(const NavSource& nav, const Place& from, const Mover& mover, float limit, const More& more, bool& open,
            const Usable& usable = {});

struct PathGoal
{
    Place place;
    float terminal = 0; // seconds a worse goal is worth, never below 0
};

struct PathQuery
{
    Place from;
    std::vector<PathGoal> goals;
    Mover mover;
    // Extra seconds per second in full view. 0: the shortest path.
    float exposure_weight = 0;
    // 0 hidden to 1 in full view. Asked once per polygon, only for polygons the search reaches.
    std::function<float(const NavPolygon&)> exposure;
    // The same for somebody on a zipline. Asked once per ride. Empty: nobody sees him.
    std::function<float(const Ride&)> ride_exposure;
    // Seconds added for entering a polygon at a time from the start; infinity closes it. Below 0 counts as 0.
    std::function<float(const NavPolygon&, float)> extra;
    // Seconds added for walking straight between 2 points, such as through a closed door; infinity forbids it.
    std::function<float(const Vec3&, const Vec3&)> barrier;
    More more;
};

struct PathStep
{
    PolyKey polygon = kNoPolygon;
    std::uint8_t traverse = kWalk; // of the link into this polygon
    float arrival = 0;             // seconds from the start
    float exposure = 0;
    std::shared_ptr<const Ride> ride; // the link into this polygon, when it is one
    float ride_exposure = 0;
};

struct Path
{
    bool found = false;
    bool open = false; // time ran out before the answer was proven
    std::size_t goal = 0;
    std::vector<PathStep> corridor;
    std::vector<Vec3> points; // the walked line, pulled tight
    float seconds = 0;
    float cost = 0;
    float exposed_seconds = 0;         // weighted by how exposed
    float longest_exposed_seconds = 0; // the longest stretch without a hidden polygon
};
Path find_path(const NavSource& nav, const PathQuery& query);
// Fills in the exposed seconds from the corridor and the seconds of a path.
void sum_exposure(Path& path);
} // namespace npci::spatial
