// Doorways and the rooms behind them: where a team stacks up, how it looks around the frame slice by slice, which
// corners stay hidden, where each person stands inside and which part of the room is theirs. Engine-free.
#pragma once

#include <vector>

#include "cover.hpp"

namespace npci::spatial
{
struct ClearingSettings
{
    float widest = 0;       // a wider opening is no threshold
    float room_radius = 0;  // how far a region is followed
    float pie_distance = 0; // from the frame while looking in
    float corner_step = 0;  // distance between the points of a room that have to be seen
    float sector_overlap = 0; // degrees 2 neighbours may share
};

struct Threshold
{
    std::uint64_t id = 0;
    Vec3 a, b;           // the 2 ends on the mesh
    Vec3 centre;
    float width = 0;     // between the walls, the mesh margin added back
    float height = 0;    // clear height, 0: open above what was looked at
    int bodies = 1;      // how many walk through side by side
    PolyKey polygon = kNoPolygon;
    Vec3 through;        // level, points to one side; the other side is its opposite
    Handle door = kNoHandle; // an entity that stands in it now
};
// Every narrow place within the radius. With `only` just those that begin at a wall of that polygon; the radius then
// has to reach `widest` past it.
std::vector<Threshold> find_thresholds(const NavSource& nav, TraceSource& traces, const Vec3& centre, float radius,
                                       const Body& body, const ClearingSettings& settings, const More& more,
                                       PolyKey only = kNoPolygon);
// How far from its middle the ground has to widen. A passage deeper than it is wide is a corridor, and the mesh keeps
// a body's radius and a voxel away from the wall on both faces.
float passage_depth(const Threshold& threshold, const Body& body);
// Adds one, or lets the narrower of 2 that are the same place stay.
void merge_threshold(std::vector<Threshold>& list, const Threshold& threshold, const Body& body);

struct Region
{
    std::vector<PolyKey> polygons;
    std::vector<std::size_t> thresholds; // index into the list
    float area = 0;
    Vec3 centre;
};
// The connected ground between thresholds. Polygons in the order of their number, so the result is always the same.
std::vector<Region> find_regions(const NavSource& nav, const std::vector<Threshold>& thresholds, const Vec3& centre,
                                 float radius);
// The region on the side of the threshold `inward` points to.
Region region_behind(const NavSource& nav, const std::vector<Threshold>& thresholds, const Threshold& threshold,
                     const Vec3& inward, float radius);

struct StackPoint
{
    Vec3 position;
    PolyKey polygon = kNoPolygon;
    float yaw = 0;
    int side = 0;  // 0 left, 1 right of the opening, seen from outside
    int order = 0; // 0 is next to the frame
};
struct PiePoint
{
    Vec3 position;
    PolyKey polygon = kNoPolygon;
    float yaw = 0;
    std::vector<std::size_t> reveals; // corners seen from here first
};
struct HiddenCorner
{
    Vec3 position;
    bool after_pie = false; // still unseen when the pie is done: somebody has to go in
    float distance = 0;     // from the opening
};
struct InteriorPoint
{
    Vec3 position;
    PolyKey polygon = kNoPolygon;
    float yaw = 0;
    float sector_from = 0, sector_to = 0; // yaw, turning left from `from` to `to`
    std::vector<std::size_t> corners;     // the first look goes to the first one
};
struct ClearingPlan
{
    bool found = false;
    bool open = false;
    Threshold threshold;
    Vec3 inward;
    Region room;
    std::vector<StackPoint> stack;
    std::vector<PiePoint> pie;
    std::vector<HiddenCorner> corners; // in the order they should be cleared
    std::vector<InteriorPoint> interior; // in the order of entry
};
// `from` is outside, `people` how many go in.
ClearingPlan plan_clearing(const NavSource& nav, TraceSource& traces, const std::vector<Threshold>& thresholds,
                           const Threshold& threshold, const Vec3& from, std::size_t people, const Body& body,
                           const ClearingSettings& settings, const More& more);
} // namespace npci::spatial
