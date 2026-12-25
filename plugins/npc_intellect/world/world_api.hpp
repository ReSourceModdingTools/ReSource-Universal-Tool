// Service "world": everything the plugin knows about space. Cover, exposure, ways, high ground, visibility, danger,
// grenade arcs, rooms, meeting places. It answers questions and holds no plan: who takes which spot is decided by the
// squad. A claim here is a shape with a number; whoever keeps one can note it, so the ways of others go around it.
// Use it on the frame thread: auto* world = service_of<WorldApi>(host, "world"). Null when the module stands down.
// Every query stays within a share of time from world.json. An answer marked `open` ran out of time: it is the best
// found so far, and asking again continues with what was learned.
// Positions are feet on the ground, yaw is degrees, seconds are of a person at `speed`.
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "sound_walls.hpp"
#include "../../../foundation/ai_spatial/clip_places.hpp"
#include "../../../foundation/ai_spatial/danger.hpp"
#include "../../../foundation/ai_spatial/routes.hpp"
#include "../../../foundation/ai_spatial/terrain.hpp"
#include "../../../foundation/ai_spatial/trajectory.hpp"

namespace npci
{
// Who walks. 0 as speed is the running speed of world.json.
struct Walker
{
    Handle who = kNoHandle;
    Vec3 position;
    float speed = 0;
    // What a second on a zipline costs him: 1 as much as a second on foot, more to avoid lines, less to like them. 0:
    // he takes none. Whoever sets it gets routes with legs that end in LegEnd::ride.
    float rides = 0;
};

enum class ClaimKind : std::uint8_t
{
    spot,      // a cover spot, a stack place, an interior place: 1 person within the spacing
    way,       // polygons, each for a window of time
    lane,      // a line of fire nobody else should cross
    threshold, // 1 stream of people at a time
    target     // a grenade's or a flank's target: 1 owner
};
// A shape for the squad's own table of claims. This service grants none; it only plans around those it is told.
struct Claim
{
    std::uint64_t id = 0;
    ClaimKind kind = ClaimKind::spot;
    Vec3 centre, end;
    float radius = 0;
    std::vector<spatial::PathStep> way; // arrival is game time here
    float hold = 0;                     // seconds each polygon of a way stays taken
    std::uint64_t key = 0;              // equal keys exclude each other (threshold, target)
};

// How a sound comes from one place to another: straight, or along the open ground around walls and closed doors.
struct SoundPath
{
    float length = 0;
    Vec3 heard_from; // the last opening before the listener; where the sound was made when nothing is between
    bool direct = false;
};

struct RouteWish
{
    std::vector<Threat> threats;
    std::vector<spatial::TimeCost> costs; // doors, lanes and claims of others
    float caution = 1;                    // 0 straight, 1 normal, 2 never in the open when it can be helped
    bool cover_stops = true;
    bool ride = true; // false: no way that needs a zipline, whatever Walker::rides says
};

struct ThrowWish
{
    Handle thrower = kNoHandle;
    Vec3 hand;                   // where it leaves the hand
    Vec3 target;
    float tolerance = 0;         // how far from the target it may burst, 0: the projectile's own reach
    std::string projectile;      // a row of world.json
    std::vector<spatial::Friend> friends; // the thrower too, everybody at their place when it bursts
    // The hand of a game NPC: 1 launch per point, and off a wall when that arc is blocked. Then Throw::aim is the point
    // to give to the game.
    bool toss = false;
    spatial::Banking bank = spatial::Banking::blocked; // for a toss: whether it goes off a wall by choice
};

// A place where 2 sides meet: the last ground of ours and the ground beyond it, which is theirs.
struct FrontPlace
{
    spatial::PolyKey polygon = spatial::kNoPolygon, beyond = spatial::kNoPolygon;
    Vec3 position, toward;                  // the middle of each
    float own = 0, enemy = 0;               // what both sides have here
    float own_beyond = 0, enemy_beyond = 0; // and there
    // How firmly it is held. Near 0: the line is thin here.
    float margin() const
    {
        return own - enemy;
    }
};

enum class SearchKind : std::uint8_t
{
    route,
    flank,
    intercept
};
// A search on another thread. Each kind reads what the call of its name takes.
struct SearchAsk
{
    SearchKind kind = SearchKind::route;
    Walker walker;
    Vec3 to; // the goal of a route, the target of a flank
    RouteWish wish;
    std::size_t wanted = 1;
    float yaw = 0, half = 0, distance_low = 0, distance_high = 0; // flank
    std::vector<Vec3> way;                                        // intercept
    float target_speed = 0, lead = 0;                             // intercept
    double until = 0; // game time after which the answer is worth nothing, 0: always worth something
};
struct SearchAnswer
{
    std::uint64_t ticket = 0;
    SearchKind kind = SearchKind::route;
    std::vector<spatial::Route> routes; // the best first, empty when there is no way
    spatial::Interception interception;
    bool late = false; // `until` passed first, so nothing was found
};
using SearchDone = std::function<void(const SearchAnswer&)>;

class WorldApi
{
  public:
    // False while no navigation mesh is loaded. Every query then answers "nothing found".
    virtual bool ready() const = 0;
    // Whether the last query ran out of time. For answers that carry no `open` of their own.
    virtual bool last_open() const = 0;
    virtual const spatial::Body& body() const = 0;
    virtual float run_speed() const = 0;
    // Another number whenever ground, dangers or objects changed.
    virtual std::uint64_t revision() const = 0;

    virtual bool ground(const Vec3& point, spatial::Place& out) const = 0;
    virtual bool walk_clear(const Vec3& from, const Vec3& to) const = 0;
    // Seconds of the quickest way; below 0 when there is none.
    virtual float travel_seconds(const Walker& walker, const Vec3& to) = 0;

    // Cover. `query.from` is where the person is; `wanted` 0 gives every spot tested.
    virtual spatial::CoverAnswer cover(const Walker& walker, const spatial::CoverQuery& query, std::size_t wanted) = 0;
    // 1 spot by its id, while it is known.
    virtual bool cover_spot(std::uint64_t id, spatial::CoverSpot& out) const = 0;
    // Whether a held spot still protects. Free of rays while the threats stand still inside its arc.
    virtual spatial::CoverState test_cover(Handle who, const spatial::CoverSpot& spot,
                                           const std::vector<Threat>& threats, Handle& by) = 0;
    // The spot is no good for this long, whoever asks. 0 seconds takes the mark away.
    virtual void mark_compromised(std::uint64_t spot, float seconds) = 0;

    virtual spatial::Exposure exposure(const Vec3& feet, spatial::Stance stance,
                                       const std::vector<Threat>& threats) = 0;
    // Eye to eye. Smoke counts.
    virtual bool sees(const Vec3& eye, const Vec3& target) = 0;
    virtual bool can_hit(const Vec3& muzzle, const Vec3& target) = 0;
    // Nothing of the level itself is in between, people aside. Else `stop` is where the line ends.
    virtual bool level_clear(const Vec3& from, const Vec3& to, Vec3& stop) = 0;
    // Where to aim at a person: the point of the body a shot from `eye` can reach, and the share of the body in view.
    // False: nothing of it can be hit.
    virtual bool visible_part(const Vec3& eye, const Vec3& feet, spatial::Stance stance, Vec3& out,
                              double& share) = 0;
    // From ground to ground, from memory where it was looked at before. Smoke does not count.
    virtual spatial::Sight visibility(const Vec3& a, const Vec3& b) = 0;
    // From ground to ground. False: no open way is known, use the straight distance.
    virtual bool sound_path(const Vec3& from, const Vec3& to, SoundPath& out) = 0;
    // What a sound goes through on the straight way, both ends lifted to an ear above the ground.
    virtual std::vector<Wall> sound_walls(const Vec3& from, const Vec3& to) = 0;
    virtual std::vector<spatial::Reveal> reveals(const std::vector<Vec3>& way, const std::vector<Vec3>& points) = 0;

    virtual spatial::Route route(const Walker& walker, const Vec3& to, const RouteWish& wish) = 0;
    virtual std::vector<spatial::Route> routes(const Walker& walker, const Vec3& to, const RouteWish& wish,
                                               std::size_t wanted) = 0;
    // To an arc around a target, for a flank. yaw and half as seen from the target.
    virtual std::vector<spatial::Route> flank(const Walker& walker, const Vec3& target, float yaw, float half,
                                              float distance_low, float distance_high, const RouteWish& wish,
                                              std::size_t wanted) = 0;
    virtual bool limit_of_advance(const spatial::Route& route, const std::vector<Threat>& threats, float speed,
                                  Vec3& where, float& distance) = 0;
    virtual bool route_intact(const spatial::Route& route) const = 0;
    // A route whose ground changed: legs already walked are left out, the good part is kept and only the rest is
    // searched again.
    virtual spatial::Route repair(const spatial::Route& route, const Walker& walker, const RouteWish& wish) = 0;
    virtual spatial::Interception intercept(const Walker& walker, const std::vector<Vec3>& way, float target_speed,
                                            float lead) = 0;

    // The 3 searches above without holding up the tick. `done` is called once, on the frame thread and never inside
    // this call. 0: it cannot start, because there is no mesh or a place is off the ground; `done` is not called then.
    // Nor is it after drop_search, when the walker is gone or when the level changes. A new search drops no other one.
    virtual std::uint64_t search(const SearchAsk& ask, SearchDone done) = 0;
    virtual void drop_search(std::uint64_t ticket) = 0;
    virtual bool searching(std::uint64_t ticket) const = 0;

    virtual std::vector<spatial::Vantage> vantage(const Walker& walker, const spatial::VantageQuery& query,
                                                  float max_seconds, std::size_t wanted) = 0;
    virtual spatial::RallyPoint rally(const Walker& a, const Walker& b, const std::vector<Threat>& threats) = 0;
    // `kinds`: ids of world.json, empty for all.
    virtual std::vector<spatial::EntrySpot> entries(const Vec3& objective, const std::vector<std::string>& kinds,
                                                    const std::vector<Threat>& threats, const std::vector<Vec3>& taken,
                                                    std::size_t wanted) = 0;

    virtual std::vector<spatial::Threshold> thresholds(const Vec3& centre, float radius) = 0;
    // The doorway nearest to `through` as entered from `from`.
    virtual spatial::ClearingPlan clearing(const Vec3& from, const Vec3& through, std::size_t people) = 0;
    // Good until the next tick.
    virtual const spatial::TerrainGraph& terrain(const Vec3& centre, float radius) = 0;
    virtual std::vector<Vec3> dead_ground(const Walker& walker, const std::vector<Threat>& threats,
                                          float max_seconds) = 0;
    // Whether he can still get away: a way no threat sees and no danger lies on, as far as world.json "cornered" asks.
    // He is cornered when nothing is found and the answer is not `open`. Without threats, or off the mesh, `open` is
    // set: nobody can tell.
    virtual spatial::WayOut way_out(const Walker& walker, int team, const std::vector<Threat>& threats) = 0;

    // Reachable ground under open air, between 2 distances of a place, for whatever comes down from above. The best
    // first: a short walk to that place, out of sight of `unseen_by`. `room` is half the width of what comes down.
    // `unfinished` is set when time ran out before all of them were looked at: then none is no answer.
    virtual std::vector<spatial::DropPlace> drop_places(const Vec3& around, float nearest, float farthest,
                                                        const std::vector<Threat>& unseen_by, float sky, float room,
                                                        std::size_t wanted, bool* unfinished = nullptr) = 0;
    // Where a clip fits that needs something around him: `kind` is a row of world.json "clip_places". Within a distance
    // of `around`, the soonest first. Empty with an unknown kind too, clip_place_kind tells.
    virtual std::vector<spatial::ClipPlace> clip_places(const Walker& walker, const std::string& kind,
                                                        const Vec3& around, float within,
                                                        const std::vector<Vec3>& taken, std::size_t wanted) = 0;
    // The same for 1 place and the way he faces there: is there room for the roll, is this a corner.
    virtual bool clip_fits(const std::string& kind, const Vec3& feet, float yaw) = 0;
    virtual bool clip_place_kind(const std::string& kind) const = 0;
    // Every zipline a person on foot can take now, 1 for each way it can be ridden.
    virtual std::vector<spatial::Ride> ziplines() const = 0;
    // How a line hangs now, from its first end to its last. Any stretch of it will do, a line made this tick too.
    // False when it is no line, or one nobody can take.
    virtual bool line_points(Handle, std::vector<Vec3>&) const
    {
        return false;
    }

    virtual spatial::Throw throw_arc(const ThrowWish& wish) = 0;
    // Null when world.json has no such row.
    virtual const spatial::Projectile* projectile(const std::string& id) const = 0;
    // The row for ThrowWish::projectile that fits the grenade weapon of this NPC. Empty: not known.
    virtual std::string thrown_by(Handle npc) const = 0;
    // What soldiers call the grenade this NPC carries, and the one a danger of dangers() comes from: "frag", "arc", ...
    // Empty: it is none, or world.json has no word for it.
    virtual std::string grenade_of(Handle) const
    {
        return {};
    }
    virtual std::string grenade_at(const std::string& /*danger*/) const
    {
        return {};
    }
    // Where a flying thing will go off.
    virtual spatial::Prediction predict(const Vec3& position, const Vec3& velocity, const std::string& projectile,
                                        float fuse_left, Handle ignore) = 0;

    virtual void set_danger(const spatial::Zone& zone) = 0;
    virtual bool remove_danger(const std::string& id) = 0;
    virtual const std::vector<spatial::Zone>& dangers() const = 0;
    // Damage a person of the team takes there from now on for `seconds`.
    virtual float danger_at(const Vec3& feet, int team, float delay, float seconds) const = 0;
    virtual spatial::Escape escape(const Walker& walker, int team, float health, const std::vector<Threat>& threats,
                                   const std::vector<Vec3>& taken) = 0;

    virtual bool add_influence(const std::string& layer, int side, const Vec3& centre, float radius,
                               float amount) = 0;
    virtual float influence(const std::string& layer, int side, const Vec3& where) const = 0;
    // Where the strength of this soldier's team and the threat he and his squad know of cancel each other: 1 place for
    // each piece of our ground with theirs next to it, the thinnest first. Empty without contact.
    virtual std::vector<FrontPlace> front(Handle member) const = 0;
    // Where a way goes from our ground onto theirs. False: it never does.
    virtual bool front_crossing(Handle member, const spatial::Route& route, FrontPlace& out) const = 0;

    // A thing that moves and can be hidden behind.
    virtual void add_object(Handle entity, const Vec3& centre, float radius) = 0;
    virtual bool remove_object(Handle entity) = 0;

    // Works an area out ahead of a fight, in the kernel's spare time.
    virtual void prepare(const Vec3& centre, float radius) = 0;
    // Forgets what is known about an area and works it out again.
    virtual void regenerate(const Vec3& centre, float radius) = 0;

    virtual Claim claim_spot(const Vec3& position, float spacing) = 0;
    virtual Claim claim_way(const spatial::Route& route, double start, float hold) = 0;
    virtual Claim claim_lane(const Vec3& muzzle, const Vec3& target, float half_width) = 0;
    virtual Claim claim_threshold(const spatial::Threshold& threshold) = 0;
    virtual Claim claim_target(const Vec3& where, float radius, std::uint64_t key) = 0;
    virtual bool conflict(const Claim& a, const Claim& b) const = 0;
    // Teammates' ways and spots are planned around a noted claim until this game time, 0: until it is dropped.
    // hold_cover and follow_corridor note theirs themselves.
    virtual void note_claim(Handle holder, const Claim& claim, double until) = 0;
    virtual void drop_claims(Handle holder) = 0;

    // Makes the engine's own cover task use this spot, and lets it use its own choice again. False when this game
    // build is not known well enough; the caller then walks the NPC there itself.
    virtual bool hold_cover(Handle npc, const spatial::CoverSpot& spot) = 0;
    virtual void release_cover(Handle npc) = 0;
    // Makes the engine's next path to the leg's goal follow the leg's polygons. Same rule. Until `unfollow` the ground
    // under the leg is watched and the way repaired when it changes.
    virtual bool follow_corridor(Handle npc, const spatial::Leg& leg) = 0;
    virtual void unfollow(Handle npc) = 0;

  protected:
    ~WorldApi() = default;
};
} // namespace npci
