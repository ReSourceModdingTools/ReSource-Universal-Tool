// What is or will be dangerous: grenades in the air, fire, gas, lanes of fire, blast zones. Zones have a time
// window, so a person can cross before one starts and wait until one ends. Engine-free.
#pragma once

#include <functional>
#include <map>
#include <string>
#include <vector>

#include "cover.hpp"
#include "trajectory.hpp"

namespace npci::spatial
{
enum class ZoneShape : std::uint8_t
{
    sphere,   // centre, outer_radius
    cylinder, // centre at the floor, outer_radius, height
    capsule,  // centre to end, outer_radius: a lane of fire
    cone      // centre to end, half_angle
};

struct Zone
{
    std::string id;   // the source's own name; the same id replaces the zone
    std::string kind; // "grenade", "fire", "gas", "lane", "blast": free text of the source
    Handle source = kNoHandle;
    int team = 0;     // whom it does not hurt, 0: hurts everybody
    ZoneShape shape = ZoneShape::sphere;
    Vec3 centre, end;
    float inner_radius = 0, outer_radius = 0, height = 0, half_angle = 0;
    float error = 0;        // added to the outer radius
    float damage = 0;       // at the centre; per second when `lasting`
    bool lasting = false;
    double starts = 0, ends = 0; // game time; ends 0: until removed
    bool blocks_sight = false, blocks_shots = false;
    bool walls_stop_it = false;  // a burst behind a wall does not hurt
};

// 0 outside to 1 in the middle, at a moment.
float zone_share(const Zone& zone, const Vec3& feet, const Body& body, double at);
// Outside every zone's reach, that time left out.
float zone_reach(const Zone& zone, const Vec3& point);

class DangerMap
{
  public:
    void set(Zone zone); // adds or replaces by id
    bool remove(const std::string& id);
    void expire(double now);
    void clear();
    const std::vector<Zone>& zones() const;
    std::uint64_t revision() const;
    // Damage a person of `team` standing at `feet` takes from `from` to `until`.
    float damage(const Vec3& feet, const Body& body, int team, double from, double until) const;
    bool inside(const Vec3& feet, const Body& body, int team, double from, double until) const;
    bool blocks_sight(const Vec3& a, const Vec3& b, double at) const;
    bool blocks_shots(const Vec3& a, const Vec3& b, double at) const;

  private:
    bool blocks(bool Zone::*what, const Vec3& a, const Vec3& b, double at) const;
    std::vector<Zone> zones_;
    std::uint64_t revision_ = 1;
};

enum class EscapeAction
{
    none,     // nothing threatens
    relocate, // run out
    cover,    // get a wall between
    dodge,    // too late to run: jump away or behind the next thing
    brace     // nothing helps in time
};
const char* name_of(EscapeAction action);

struct EscapeQuery
{
    Handle who = kNoHandle;
    int team = 0;
    Vec3 from;
    double now = 0;
    float horizon = 0;        // seconds ahead that count
    float reaction = 0;       // seconds until the person moves
    float dodge_distance = 0; // of a dodge animation
    float health = 0;         // 0: not known, every damage counts the same
    std::vector<Threat> threats;
    std::vector<Vec3> taken;
    std::function<float(PolyKey)> ground; // score a place loses for what lies on it
};
struct EscapeWeights
{
    float damage = 0, exposure = 0, seconds = 0, spacing = 0;
};
struct Escape
{
    EscapeAction action = EscapeAction::none;
    PolyKey polygon = kNoPolygon;
    Vec3 position;
    float seconds = 0;  // to get there
    float slack = 0;    // seconds left when arriving, below 0: too late
    float damage = 0;   // still expected there and on the way
    float score = 0;
    std::string zone;   // what it flees from
};
// `spots` are cover candidates near by, `travel` what can be reached.
Escape find_escape(const NavSource& nav, TraceSource& traces, ExposureTracer& exposure, const DangerMap& danger,
                   const std::vector<CoverSpot>& spots, const Flood& travel, const Mover& mover, const Body& body,
                   const EscapeQuery& query, const EscapeWeights& weights, const More& more);
} // namespace npci::spatial
