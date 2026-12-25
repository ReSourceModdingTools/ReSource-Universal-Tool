// What the ground means: high places worth holding, narrow places everybody has to pass, dead ends, ways around,
// ground a threat cannot see into and the shadow behind a shield. Engine-free.
#pragma once

#include <vector>

#include "clearing.hpp"
#include "visibility.hpp"

namespace npci::spatial
{
struct VantageQuery
{
    std::vector<Threat> threats;     // the line and the danger are measured against these
    std::vector<Vec3> watch;         // places to look at instead, such as an objective or a road
    float distance_low = 0, distance_high = 0; // to the nearest of them, 0: any
    float gain = 0;                  // how much higher than what it looks at, 0: height is only a plus
    std::vector<Vec3> taken;
    float spacing = 0;
};
struct VantageSettings
{
    float line = 0;     // weight of having a line
    float height = 0;   // weight of height, whole from height_full on
    float height_full = 0;
    float hidden = 0;
    float parapet = 0;  // a low wall in front
    float skyline = 0;  // against standing before the open sky
    float travel = 0;   // per second of way
    float sky_reach = 0; // how far behind the head counts as its background
};
struct Vantage
{
    PolyKey polygon = kNoPolygon;
    Vec3 position;
    float yaw = 0;
    float seconds = 0;
    float gain = 0;      // height above what it looks at
    float line = 0;      // share of the threats or watched places in view
    float exposure = 0;
    bool parapet = false;
    bool skyline = false;
    int capacity = 0;    // how many people fit on this polygon
    float score = 0;
};
// Reachable places only, sorted, best first.
std::vector<Vantage> find_vantage(const NavSource& nav, TraceSource& traces, ExposureTracer& exposure,
                                  const std::vector<CoverSpot>& spots, const Flood& travel, const Body& body,
                                  const VantageQuery& query, const VantageSettings& settings, std::size_t wanted,
                                  const More& more);

struct Passage
{
    std::size_t threshold = 0; // index into the thresholds
    std::size_t a = 0, b = 0;  // regions
    float share = 0;           // of the shortest ways between regions that lead through here, 0 to 1
    bool only_way = false;     // closing it cuts the ground in 2
    bool closed = false;       // something stands in it now; whoever knows sets it
};
struct RegionFacts
{
    std::size_t exits = 0;
    bool dead_end = false;
    bool joint = false;  // losing it cuts the ground in 2
    bool on_loop = false; // there is a way round
};
struct TerrainGraph
{
    std::vector<Threshold> thresholds;
    std::vector<Region> regions;
    std::vector<Passage> passages;
    std::vector<RegionFacts> facts; // 1 per region
    // The region of a polygon, regions.size() when it is in none.
    std::size_t region_of(PolyKey polygon) const;
};
TerrainGraph read_terrain(const NavSource& nav, TraceSource& traces, const Vec3& centre, float radius,
                          const Body& body, const ClearingSettings& settings, const More& more);
// The same from thresholds that are already known. Casts no ray.
TerrainGraph build_terrain(const NavSource& nav, std::vector<Threshold> thresholds, const Vec3& centre, float radius,
                           const Body& body);
// The fewest passages to hold so that nobody gets from one region to another. Empty when they are not connected
// or are the same.
std::vector<std::size_t> blocking_set(const TerrainGraph& graph, std::size_t from, std::size_t to);

// Reachable polygons no threat can hit, the soonest first: dead ground.
std::vector<PolyKey> dead_ground(const NavSource& nav, ExposureTracer& exposure, const Flood& travel,
                                 const std::vector<Threat>& threats, const More& more);
// A way to get away without being seen. Whoever has none is cornered.
struct WayOut
{
    bool found = false;
    bool open = false; // time ran out before every way was looked at: not found then says nothing
    Vec3 position;     // the place it leads to
    float seconds = 0;
};
// A place at least `away` from `from`, within `limit` seconds, along ground no threat sees and `safe` allows. Where he
// stands now may be seen.
WayOut way_out(const NavSource& nav, ExposureTracer& exposure, const Place& from, const Mover& mover,
               const std::vector<Threat>& threats, float away, float limit, const Usable& safe, const More& more);
// Ground something or somebody can be set down on from above.
struct DropPlace
{
    Vec3 position;
    float seconds = 0; // the walk from there to whoever asked
    float seen = 0;    // 0 hidden to 1 in full view of the threats
};
struct DropQuery
{
    float nearest = 0, farthest = 0; // from the middle, seen from above
    float sky = 0;                   // how much open air has to be above it
    float room = 0;                  // half the width of what comes down, a person's own at least
    float exposure_seconds = 0;      // seconds of walk being seen is worth
    std::vector<Threat> threats;
};
// The best first, `wanted` at most. `open` is set when time ran out before all were looked at: none found then says
// nothing. Each stage has its own end, so weighing the places never eats the time to test the best of them. A place
// nobody had the time to weigh counts as in full view.
std::vector<DropPlace> drop_places(const NavSource& nav, TraceSource& rays, ExposureTracer& exposure,
                                   const Place& middle, const Mover& mover, const Body& body, const DropQuery& query,
                                   float limit, std::size_t wanted, const More& flood_more, const More& weigh_more,
                                   const More& more, bool& open);
// Where to walk behind somebody who carries a shield toward a threat. `rank` 0 is directly behind.
Vec3 shield_shadow(const Vec3& carrier, const Vec3& threat, float shield_half_width, std::size_t rank,
                   const Body& body, bool& fits);
} // namespace npci::spatial
