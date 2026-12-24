// Ways through the world made of legs from cover to cover, several ways that really differ, meeting places and
// arrival spots. Every cost is in seconds and never below 0; what a place is worth belongs to the goal. Engine-free.
#pragma once

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "cover.hpp"

namespace npci::spatial
{
// Seconds something on the way costs: a door to open, a lane of fire, a teammate's claim.
struct TimeCost
{
    std::string kind;
    Vec3 centre;
    float radius = 0;
    float seconds = 0;
    bool blocked = false;           // nobody gets through
    double from = 0, until = 0;     // seconds from the start of the route; both 0: always
    std::vector<PolyKey> polygons;  // instead of centre and radius when not empty
    bool across = false;            // a line from a to b, such as a door: only who crosses it pays, at any time
    Vec3 a, b;                      // `radius` is then how far above and below the line counts
};

enum class LegEnd : std::uint8_t
{
    goal,
    cover,
    traverse, // the far side of a jump, climb or drop
    threshold, // before a doorway
    ride       // the far side of a zipline: the leg is the ride itself, nobody walks it
};

struct Leg
{
    LegEnd end = LegEnd::goal;
    Vec3 goal;
    PolyKey polygon = kNoPolygon;
    float tolerance = 0;
    std::vector<Vec3> points;      // the walked line, start and goal included
    std::vector<PathStep> corridor;
    bool sprint = false;           // too exposed to walk
    Stance stance_at_end = Stance::standing;
    bool has_facing = false;
    float facing = 0;              // yaw at the end
    bool may_shoot = true;
    bool no_stop = false;          // the whole leg is in the open: do not halt on it
    float seconds = 0;
    float exposed_seconds = 0;
    float longest_exposed_seconds = 0;
    bool crossing = false;         // longer in the open than wanted: smoke or covering fire first
    bool has_cover = false;
    CoverSpot cover;               // the stop at the end, when it is one
    std::shared_ptr<const Ride> ride; // the whole ride, when the leg is one
    Handle line = kNoHandle;          // its line, where he takes it and where he leaves it
    Vec3 on, off;
};

struct Route
{
    bool found = false;
    bool open = false;
    std::vector<Leg> legs;
    std::vector<PathStep> corridor; // whole
    float seconds = 0;
    float exposed_seconds = 0;
    float longest_exposed_seconds = 0;
    float cost = 0;
    std::size_t goal = 0; // which of the query's goals
    bool has_limit = false; // threats are known and can hit somebody on the way
    Vec3 limit;             // how far to go before that
    float limit_distance = 0;
};

struct RouteSettings
{
    float exposure_weight = 0;  // seconds of detour 1 second in full view is worth
    float open_seconds = 0;     // the longest dash in view
    float stop_seconds = 0;     // what a stop at a cover costs
    float leg_seconds = 0;      // the longest leg without a stop while threats are known
    float detour = 0;           // how far off the line a cover stop may lie
    float tolerance = 0;        // how close the end of a leg has to be reached
    float distinct_overlap = 0; // share of shared polygons up to which 2 routes count as different
    float distinct_penalty = 0; // seconds per polygon a former route used
    float shared_ends = 0;      // within this distance of start and goal routes may share polygons
    float advance_lead = 0;     // seconds before the first exposed point where the limit of advance lies
};

struct RouteQuery
{
    Place from;
    std::vector<PathGoal> goals;
    Mover mover;
    std::vector<Threat> threats;
    std::vector<TimeCost> costs;
    std::function<float(const NavPolygon&)> ground; // seconds a polygon costs for what lies on it
    float caution = 1;     // times exposure_weight: 0 runs straight, 2 hugs every wall
    bool cover_stops = true;
    More more;
};

// `spots`: cover candidates, only those near the way are used.
Route find_route(const NavSource& nav, ExposureTracer& exposure, const std::vector<CoverSpot>& spots,
                 const Body& body, const RouteQuery& query, const RouteSettings& settings);
// Up to `wanted` routes that do not share their middle. The first is the best one. Fewer when the ground has no more.
std::vector<Route> distinct_routes(const NavSource& nav, ExposureTracer& exposure,
                                   const std::vector<CoverSpot>& spots, const Body& body, const RouteQuery& query,
                                   const RouteSettings& settings, std::size_t wanted);
// Share of the shorter route's polygons both use, the ends left out.
float route_overlap(const NavSource& nav, const Route& a, const Route& b, float shared_ends);
// Goals on an arc around a target, for a flank or an envelopment. yaw and half are degrees as seen from the target.
std::vector<PathGoal> arc_goals(const NavSource& nav, ExposureTracer& exposure, const Vec3& target, float yaw,
                                float half, float distance_low, float distance_high, bool needs_line,
                                const Body& body, const More& more);
// How far along the route a person may go before a threat can hit them. False when nothing on it is exposed.
bool limit_of_advance(const Route& route, ExposureTracer& exposure, const std::vector<Threat>& threats,
                      const Body& body, float speed, const RouteSettings& settings, Vec3& where, float& distance);
// Whether each link of the corridor is still there. `from` is the index to replan from when it is not.
bool route_intact(const NavSource& nav, const Route& route, std::size_t& from);

struct Interception
{
    bool found = false;
    Vec3 where;
    float target_seconds = 0; // when the target is there
    float own_seconds = 0;
};
// The first place on somebody's expected way that is reached `lead` seconds before them.
Interception intercept(const Flood& own, const Mover& mover, const NavSource& nav, const std::vector<Vec3>& way,
                       float target_speed, float lead, const Body& body);

struct RallyPoint
{
    bool found = false;
    PolyKey polygon = kNoPolygon;
    Vec3 position;
    float seconds_a = 0, seconds_b = 0;
    float exposure = 0;
    float score = 0;
};
// Where 2 groups meet: soon for the slower one, out of sight, with cover at hand.
RallyPoint find_rally(const NavSource& nav, ExposureTracer& exposure, const std::vector<CoverSpot>& spots,
                      const Flood& a, const Flood& b, const std::vector<Threat>& threats,
                      const RouteSettings& settings, const Body& body, const More& more);

// What an arrival needs: a rope from a dropship, a drop pod, a door, a walk in. A row of data, not of code.
struct EntryKind
{
    std::string id;
    bool needs_sky = false;    // free air above
    float sky_height = 0;
    float footprint = 0;       // radius that has to be free and walkable
    float flatness = 0;        // the most height difference inside the footprint; 0: any
    float distance_low = 0, distance_high = 0; // to the objective
    float away_from_threats = 0;
    bool out_of_sight = false;
    float seconds = 0;         // the arrival itself takes
};
struct EntrySpot
{
    std::string kind;
    PolyKey polygon = kNoPolygon;
    Vec3 position;
    float yaw = 0;       // toward the objective
    float seconds = 0;   // arrival and way to the objective
    float exposure = 0;
    float score = 0;
};
// Sorted, best first. `back` floods from the objective.
std::vector<EntrySpot> find_entries(const NavSource& nav, TraceSource& traces, ExposureTracer& exposure,
                                    const Flood& back, const Vec3& objective, const std::vector<EntryKind>& kinds,
                                    const std::vector<Threat>& threats, const std::vector<Vec3>& taken,
                                    const RouteSettings& settings, const Body& body, std::size_t wanted,
                                    const More& more);
} // namespace npci::spatial
