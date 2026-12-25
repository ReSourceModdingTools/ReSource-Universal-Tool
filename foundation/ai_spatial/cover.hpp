// Cover derived from the walls of the navigation mesh and a few rays, its choice against threats and the test
// whether a held spot still protects. Works on any map, authored hints are not needed. Engine-free.
#pragma once

#include <functional>
#include <map>
#include <string>
#include <vector>

#include "exposure.hpp"
#include "navigation.hpp"

namespace npci::spatial
{
enum class CoverKind : std::uint8_t
{
    low,          // hides a crouched person, a standing one fires over it
    high,         // hides a standing person, no way to fire from it
    corner_left,  // high, fires after a step to the left, looking at the wall
    corner_right,
    window,       // low between 2 high parts
    crest,        // the ground drops away behind an edge
    concealment   // hides from eyes, stops no bullet
};
const char* name_of(CoverKind kind);

struct CoverSpot
{
    std::uint64_t id = 0; // polygon, wall edge and sample; the same spot gets the same number again
    CoverKind kind = CoverKind::low;
    PolyKey polygon = kNoPolygon;
    Vec3 position;        // where the feet are while hidden
    float yaw = 0;        // looking at the wall
    float arc_left = 0;   // degrees from yaw to the left that are protected while hidden
    float arc_right = 0;
    float distance = 0;   // to the wall
    Vec3 fire_from;       // where the feet are while firing
    Handle entity = kNoHandle; // the object that is the cover, when it can move away
    Stance hidden_stance() const
    {
        return kind == CoverKind::low || kind == CoverKind::window || kind == CoverKind::crest ? Stance::crouched
                                                                                              : Stance::standing;
    }
    bool can_fire() const
    {
        return kind != CoverKind::high;
    }
};

struct CoverSettings
{
    float pitch = 0;          // distance between samples along a wall
    float reach = 0;          // how far from the mesh edge a wall may be
    float step_out = 0;       // the side step a person makes to fire around a corner, the way of the clip
    float open_beyond = 0;    // what counts as open past an edge
    float window_half = 0;    // the widest half opening that is still a window
    float bend = 0;           // degrees a wall may turn and still be the same wall
    float crest_drop = 0;     // how far the ground must fall behind a crest
    float corner_slack = 0;   // joins wall corners that are the same place
};

// Every cover spot along the walls of 1 polygon. Gives the same spots in the same order each time.
void derive_cover(const NavSource& nav, TraceSource& traces, const NavPolygon& polygon, const Body& body,
                  const CoverSettings& settings, std::vector<CoverSpot>& out);
// A spot behind an object that stands between a threat and a place, such as a vehicle, a deployed cover or a crate
// that was pushed. False when nothing there helps.
bool cover_behind_object(const NavSource& nav, TraceSource& traces, const Vec3& near_point, const Threat& threat,
                         float search, const Body& body, const CoverSettings& settings, CoverSpot& out);

// 1: the threat's direction lies in the protected arc. 0: outside. Costs no ray.
bool protected_from(const CoverSpot& spot, const Threat& threat);
// The threat is on the side of the wall the person at the spot looks at.
bool in_front(const CoverSpot& spot, const Threat& threat);
// The step out of a corner shows only what is in front of its wall. False: every threat is behind it, so nobody can
// fight from there, hidden or not. Always true for other kinds.
bool corner_serves(const CoverSpot& spot, const std::vector<Threat>& threats);

struct CoverWeights
{
    float hidden = 0;     // body out of every threat's sight while hidden
    float line = 0;       // a line to a threat from the firing position
    float height = 0;     // per step of height above the threats, up to `height_full`
    float height_full = 0;
    float travel = 0;     // against long ways
    float goal = 0;       // nearer to where the NPC is meant to go
    float spacing = 0;    // room to squadmates
    float distance = 0;   // a good fighting distance
    float concealment = 0; // how much less a spot is worth that stops no bullet
};

struct CoverQuery
{
    Handle who = kNoHandle;
    Vec3 from;            // where the person is
    Vec3 centre;          // where to look
    float radius = 0;
    float max_seconds = 0; // 0: as far as `radius` allows
    std::vector<Threat> threats;
    bool has_goal = false;
    Vec3 goal;
    std::vector<Vec3> taken; // spots others hold or walk to
    float spacing = 0;
    float distance_low = 0, distance_high = 0; // wanted distance to the nearest threat; both 0: any
    bool must_fire = false;  // only spots with a line to a threat
    std::vector<CoverKind> kinds; // empty: all
    std::uint64_t current = 0;    // the spot already held; it keeps its place until another is clearly better
    double aggression = 0.5;      // 0 hides, 1 wants the line of fire
    // 0 to 1: how good the ground a spot stands on is by what is known of it. Counts with `prior_weight`.
    std::function<float(const CoverSpot&)> prior;
    float prior_weight = 0;
};

struct CoverChoice
{
    CoverSpot spot;
    float score = 0;  // 0 to 1
    float seconds = 0; // to get there
    Exposure hidden;
    Exposure firing;
    bool line = false;  // a shot from fire_from reaches a threat
    Handle target = kNoHandle; // the threat that line goes to
};

struct CoverAnswer
{
    std::vector<CoverChoice> best; // sorted, the best first
    bool open = false;             // time ran out: `bound` is what an untested spot could still score
    float bound = 0;
    std::size_t tested = 0;
};

// `spots` are candidates, `travel` how long each polygon takes to reach.
CoverAnswer choose_cover(const std::vector<CoverSpot>& spots, const Flood& travel, const Mover& mover,
                         ExposureTracer& exposure, const Body& body, const CoverQuery& query,
                         const CoverWeights& weights, float switch_margin, std::size_t wanted, const More& more);

enum class CoverState
{
    good,
    turned,  // a threat stands outside the protected arc
    exposed, // a ray reached the body
    gone     // the object or the ground is no longer there
};
const char* name_of(CoverState state);

// Remembers from where each threat was last tested, so a threat that stands still costs no ray.
class CoverWatch
{
  public:
    CoverState test(const CoverSpot& spot, const std::vector<Threat>& threats, ExposureTracer& exposure,
                    const Body& body, Handle& by);
    void reset();

  private:
    std::uint64_t spot_ = 0;
    std::map<Handle, Vec3> tested_;
};
} // namespace npci::spatial
