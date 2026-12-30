// The planner of 1 soldier. It lives from his first decision to his end and does not care which schedule the game
// runs or which squad he is in. Rules come first, then reflexes, then orders he heard, then his own ideas.
// Engine-free: the glue tells it the facts and carries out what it wants.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../actuation/mechanics.hpp"
#include "../data/settings_json.hpp"
#include "../kernel/kernel.hpp"
#include "../kernel/types.hpp"
#include "member_api.hpp"
#include "planner_moves.hpp"

namespace npci
{
// An answer to something that may happen next, worked out before it does: 1 row of "ready" in member.json.
struct ReadyClass
{
    std::string event;           // a reflex by its name, or a name of its own
    std::vector<std::string> on; // events of the bus that call for it, empty for a reflex
    double face = 0;             // share of the soldiers who turn to it
    bool at_threat = false;      // the spot is looked for around his opponent; false: around himself
    bool nearest = false;        // speed before quality
    double within = 0;           // units from the event to him, 0: any
    double chance = 1;           // share of the soldiers who go to the spot they prepared
};

// Who decided that he answers an event.
enum class Answerer
{
    himself, // nobody: the chance of the row
    named,   // his squad chose him
    others   // his squad chose somebody else
};

// Events by the name of what they are about. The empty name is for everything without a row, no event is silence.
using Callouts = std::map<std::string, std::string, std::less<>>;

struct PlannerSettings
{
    std::vector<ReadyClass> ready;
    Callouts danger_says; // about a danger, by the kind of grenade, else by the kind of danger
    Callouts burst_says;  // when a grenade of this kind went off where he is
    Callouts move_says;   // when he sets out, by why he goes
    double think_spread = 0;     // share the pauses between searches differ by, so a squad does not think at once
    double open_react_share = 0; // of open_dwell_s: in the open he has decided by then
    double relocate_spread = 0;  // share the number of bursts before he moves on differs by
    // Rules.
    double open_dwell_s = 0;      // longest stay outside cover without moving
    double exposure_budget_s = 0; // longest open crossing by choice
    double overrun_margin = 0;    // times the expected time of a leg
    double no_route_wait_s = 0;   // waiting for a way or for cover fire this long is reported
    double failed_memory_s = 0;   // a spot that could not be reached is left alone for this long
    // Reactions, never 0.
    double reaction_min_s = 0;
    double reaction_max_s = 0;
    double reaction_stress = 0; // added share at full pressure
    double ready_share = 0;     // of the reaction time when a ready plan fits
    double order_min_s = 0;
    double order_max_s = 0;
    // Incoming fire.
    double burst_window_s = 0; // hits and near misses this close together are 1 event
    double hit_pressure = 0;
    double near_miss_pressure = 0;
    double pressure_half_life_s = 0;
    double compromised_pressure = 0; // above it the cover is no good any more
    double pinned_pressure = 0;
    // Choosing a spot, in points.
    double w_protection = 0;
    double w_range = 0;
    double w_goal = 0;
    double w_height = 0;
    double w_travel = 0;
    double w_exposure = 0;
    double w_pre_aimed = 0;      // taken off where an opponent already aims
    double least_protection = 0; // less is not cover
    double goal_scale = 0;       // units of distance to the goal that cost half of w_goal
    double height_scale = 0;
    double switch_margin = 0; // a new spot has to be this many points better
    double least_stay_s = 0;
    double rescore_s = 0;
    double ready_every_s = 0;
    double ready_age_s = 0;
    // An opponent aims at him before he shows himself.
    double pre_aim_angle = 0; // degrees as the opponent sees it. A firing place this far aside is another side
    double pre_aim_wait_min_s = 0; // he stays hidden this long before he shows himself again
    double pre_aim_wait_max_s = 0;
    // Close combat.
    double melee_distance = 0;
    double break_away_chance = 0;
    double melee_fight_s = 0;
    // Movement.
    double arrive_radius = 0;
    double goal_radius = 0; // an order counts as carried out within this distance
    double repeat_event_s = 0;
    MoveSettings moves;
};

bool read_planner_settings(std::string_view text, PlannerSettings& out, Problems& problems);

// 1 of the steps of a way is a ride down a zipline.
struct RideStep
{
    std::size_t step = 0;
    Handle line = kNoHandle;
    Vec3 on, off;
    bool exposed = false; // a threat can see him on it
};

// 1 spot the soldier could go to, judged against the threats he knows of.
struct SpotChoice
{
    std::uint64_t id = 0;
    Vec3 position;
    bool has_fire_from = false;
    Vec3 fire_from;          // where he leans out to shoot, else he shoots from the position
    std::vector<Vec3> steps; // ends of the legs, the last one is the position. Empty: straight there
    double protection = 0;   // 0 to 1
    double range_fit = 0;    // 0 to 1, how well his weapon does from there
    std::vector<RideStep> rides;
    double travel_s = 0;
    double exposed_s = 0; // of the way, to threats that could shoot
    bool way_known = false; // the way was searched, from here:
    Vec3 way_from;
    // The limit of advance: how far he gets on this way before a threat could hit him.
    bool has_limit = false;
    Vec3 limit;
    double limit_distance = 0; // along the way
    std::size_t limit_leg = 0; // it lies on this one
    bool taken = false;   // reserved or used by somebody else
    bool crosses_lane = false;
    bool friend_in_lane = false; // he could not shoot at his target from there
    Handle lane_of = kNoHandle;
    bool in_danger = false; // a grenade or a harmful area reaches it
    // No cover, only a place to run to: where nothing hides him, he keeps moving.
    bool open = false;
    bool dead_ground = false; // no threat sees into it, but it is no cover: he runs there
};

struct DangerFact
{
    std::uint64_t id = 0;
    std::string kind; // as the world names it, such as grenade, fire or gas
    Vec3 position;
    double radius = 0;
    double seconds_left = 0; // below 0: it stays
    std::string grenade; // which grenade it is, empty for none
};

// An opponent who aims at him before he could see him.
struct PreAim
{
    Handle who = kNoHandle;
    Vec3 from; // where he believes the opponent
    Vec3 at;   // the place that is aimed at
};

// Everything the planner knows at 1 step. Only what the soldier can know himself.
struct MemberFacts
{
    double now = 0;
    Vec3 position;
    double body_height = std::numeric_limits<double>::max(); // what is higher or lower than this is another floor
    bool relaxed = false; // no threat, no suspicion
    bool in_cover = false;
    bool moving = false;
    bool busy = false;            // jumping, climbing or in a script animation: nothing is started
    bool can_go = true;           // may leave his cover: holds the token, or has no squad
    bool threat_watching = false; // a known threat could shoot now and is not suppressed
    bool cover_fire = true;       // somebody covers him now, or nobody was told to
    bool leg_failed = false;
    bool leg_arrived = false;
    bool lane_blocked = false;
    bool lane_stays = false; // blocked, and by nobody who only runs through
    int shots = 0; // fired since the last step
    int hits = 0;  // taken since the last step
    int near_misses = 0;
    bool burning = false;
    int bursts = 0;            // of his weapon that ended since the last step
    double relocate_after = 0; // bursts from 1 spot before he moves on, 0: he stays
    Vec3 threat_at;            // where he believes the nearest opponent
    bool has_threat = false;
    double exposure_scale = 1;       // from mood, aggression and difficulty
    std::vector<DangerFact> dangers; // noticed ones
    std::vector<PreAim> pre_aims;
    bool shows_himself = false; // his squad needs him in view: he keeps somebody down or draws the attention
    Handle melee_threat = kNoHandle;
    double melee_distance = 0;
    Handle target = kNoHandle;      // who he fights
    std::vector<std::string> began; // events for what the game's part of him began since the last step
    double facing = 0;              // degrees
    double speed = 0;               // over the ground
    bool out_of_ammo = false;       // for his main weapon
    std::vector<std::string> dodge_calls; // kinds of threat the game's own senses report
    DodgeLimits dodge;
    bool can_cower = false; // his type may
    bool can_flee = true;   // his type may. One that never does fights from where it stands
    double daze = 0;        // how disoriented he is, 0 to 1
    double daze_until = 0;
    bool flees = false;     // broken or without a weapon: he does not fight back
    bool unarmed = false;   // nobody gave him a weapon
    bool desperate = false; // the last one left, and he fights
    bool melee_npc = false; // the opponent in arm's reach is no player
    bool in_synced_melee = false;
    bool sees_target = false;
    bool steps_out = false; // from behind a corner, is out or steps back: he finishes it before he plans anything else
    std::vector<Opening> openings; // of his target
    bool others_watch = false;     // threat_watching without the target
    std::string morale;
    // Traits of his outfit, 0 to 1.
    double mobility = -1; // below 0: nobody told
    double panic_resistance = 0;
    double footing = 0;
    double yields = 0; // how readily he surrenders
    Mechanics lacks;   // of a living body: a machine trips, flinches and surrenders not
    std::vector<Wound> wounds; // since the last step
    bool flinches = false;     // the game plays its own flinch
    bool taken = false; // his body does what no hit may cut short: a climb, a throw, a ride, a roll, a scene
    bool crouched = false;
    bool weapon_down = false; // he dropped it
    bool weapon_known = false; // then: where it lies
    bool weapon_gone = false;  // somebody took it
    Vec3 weapon_at;
    bool stood_down = false;   // unarmed, and nobody's enemy
    bool seen = false;         // an opponent he knows of is in view
    bool friend_near = false;  // of another squad
    bool riding = false;       // down a zipline
    bool ride_failed = false;  // the ride asked for in the last step did not begin
    double calls_until = 0;    // he asks for help on the radio until then
    bool fires_on_call = false;
    bool held = false; // down, or another module moves his body: he plans nothing
    bool down = false;
};

enum class Mend
{
    none,
    done,
    waiting // the new way is still searched
};

// Whether an opponent who moves like this comes at a place: at least this fast and at most `angle` degrees off.
bool comes_at(const Vec3& from, const Vec3& velocity, const Vec3& to, double speed, double angle);

// Asked only when the planner needs an answer, so an NPC with a plan costs nothing.
class PlannerWorld
{
  public:
    // Before spots: whether the ways to the spots there are known. False: the search runs, he goes on with what he
    // does and asks again in the next step. A search he stops asking for is dropped.
    virtual bool look(Handle, const Vec3& /*around*/)
    {
        return true;
    }
    // The same before check, for the way to 1 spot.
    virtual bool look_way(Handle, const SpotChoice&)
    {
        return true;
    }
    // Spots around `around`, already judged for this soldier.
    virtual void spots(Handle npc, const Vec3& around, std::vector<SpotChoice>& out) = 0;
    // Whether his model has it, and whether he carries something that serves the purpose there without harm.
    virtual bool has_activity(Handle, std::string_view) const
    {
        return false;
    }
    virtual bool can_use(Handle, std::string_view /*purpose*/, const Vec3& /*at*/, Handle /*target*/) const
    {
        return false;
    }
    // Plays it with his whole body, toward the heading `yaw` when 1 is given. Seconds, 0: his model lacks it. What
    // he did with his legs ends.
    // The clip that plays shows a hit and is his for so long; 0 before it: makes room for it.
    // How long the clip that shows the hit still lasts.
    virtual double react(Handle, double seconds)
    {
        return seconds;
    }
    // `travel` is how far it may carry him, 0: he stays where he is.
    virtual double play(Handle, const MoveClip&, const double* /*yaw*/, double /*travel*/)
    {
        return 0;
    }
    // Ends the clip that holds him.
    virtual void end_clip(Handle) {}
    // Nothing in the way on the straight line there, so a clip may carry him.
    virtual bool clear_way(Handle, const Vec3& /*to*/) const
    {
        return true;
    }
    // The way to this very place, cover or not. Waiting: it is still searched.
    virtual Mend way_to(Handle, const Vec3& /*place*/, SpotChoice&)
    {
        return Mend::none;
    }
    // Since somebody else took this zipline.
    virtual double ridden_ago(Handle, Handle /*line*/) const
    {
        return std::numeric_limits<double>::infinity();
    }
    // Where to run from a danger in time. False when no place is better than here.
    virtual bool escape(Handle npc, const DangerFact& danger, SpotChoice& out) = 0;
    // Judges 1 spot that was found earlier again, without a search. False when it is no cover any more.
    virtual bool check(Handle npc, SpotChoice& spot) = 0;
    // The ground of the way to the spot changed: gives it new steps from where he is. None when the way was not
    // the reason he did not get on, or no other way is left.
    virtual Mend repair(Handle npc, SpotChoice& spot) = 0;

  protected:
    ~PlannerWorld() = default;
};

struct MemberNews
{
    std::string kind;
    std::string reason;
    Vec3 position;
    Handle subject = kNoHandle;
    std::string grenade; // the kind of grenade it is about
    std::vector<std::pair<std::string, std::string>> texts = {}; // others, by name
    double seconds = 0; // 0: it has no length
};

// What the glue has to do now. Everything is off by default: the running leg goes on.
struct MemberAction
{
    bool go = false; // start a leg to `point`
    Vec3 point;
    bool urgent = false;
    std::string face;        // on the leg, see "leg_face" in member.json
    bool stop = false;       // give up the running leg
    bool hold_fire = false;  // this step
    std::string_view hold_why; // the first reason for it, for the debugger
    void hold(std::string_view why)
    {
        if (!hold_fire)
            hold_why = why;
        hold_fire = true;
    }
    bool want_token = false; // for leaving cover
    bool drop_token = false;
    std::uint64_t reserve = 0; // spot to reserve, 0 for none
    Vec3 reserve_at;
    double reserve_s = 0;
    bool order_done = false;
    bool order_success = false;
    std::string order_reason;
    std::string order_by; // who gave the order that is done
    bool finds_lane = false; // looks for a place with a free line of fire himself, else the game does it
    bool prepare = false; // time to work out his ready plans, see MemberPlanner::prepare
    std::vector<MemberNews> news;
    std::string schedule; // of the game, chosen now. Empty: none
    double stress = 0;    // at least this much
    std::string rate;     // of fire, empty: as before
    bool synced_melee = false; // the game may start a paired melee
    Handle melee = kNoHandle;  // attack him in close combat now
    std::string purpose;       // of the ordnance he uses, empty: none
    Vec3 ordnance_at;
    Handle ordnance_target = kNoHandle;
    bool stand_down = false; // he gives himself up
    bool drop_weapon = false;    // it is shot out of his hands
    bool take_up_weapon = false; // he has it again
    bool disable = false;    // his legs do not carry him any more
    bool rearm = false;      // and takes that back
    bool no_clip = false;    // his model has none of the clips to surrender with
    bool ride = false;       // take the zipline
    RideStep ride_step;
    bool ride_fires = false;
};

enum class PlanAsk
{
    none,
    replan,
    change_position,
    safe_plan
};

enum class Reflex
{
    none,
    danger,
    melee,
    fire,
    open
};

const char* reflex_name(Reflex reflex);
const char* state_name(MemberState state);
const char* precedence_name(Precedence by);

// Game times the planner acts on. Below 0: not running.
struct MemberTimers
{
    double reaction = 0; // the reflex in force starts
    double order = 0;    // he acts on his order from here on
    double rescore = 0;  // he looks for a better spot
    double lane = 0;     // and for one with a free line of fire
    double ready = 0;    // he works out the next ready plan
    double arrived = 0;
    double leg = 0; // the running leg was started
    double waiting = -1; // for a safe way, since
    double open = -1;    // in the open without moving, since
    double quiet = -1;   // somebody aims at him already: he stays hidden until then
    double pause = 0;    // he shows what he is about to do until then, and acts after it
};

struct ReadyPlan
{
    SpotChoice spot;
    double at = -1;
};

// The reflex when his cover fails. Its ready plan is the 1 asked for without a name.
constexpr std::string_view kCoverLost = "fire";

// Who he may shoot at and where, from what his squad gave him.
struct FireFacts
{
    double now = 0;
    bool in_squad = false;
    bool target = false;  // he was given an opponent or has 1
    bool visible = false; // that 1 is in his view
    bool close = false;   // and in arm's reach: he defends himself without asking
    bool suppressing = false; // his turn to keep somebody down
    double suppress_until = 0;
    bool has_aim = false; // the squad named the place
    Vec3 aim;
    bool believed = false; // the place that holds the most of what the squad believes
    Vec3 centre;
    double area = 0; // radius 1 man covers
    bool burst_over = false;
    bool lane_blocked = false; // a friend is in the way
    bool has_token = false; // for shooting
    bool has_trap = false;  // a trap of his own is worth a shot now
    Vec3 trap;
    double trap_until = 0;
};
struct FirePlan
{
    bool want_token = false; // without it he holds his fire
    bool drop_token = false;
    bool at_place = false; // shoots into a region instead of at somebody
    Vec3 place;
    double radius = 0;
    double until = 0;
};
FirePlan plan_fire(const FireFacts& facts);

class MemberPlanner
{
  public:
    MemberPlanner(Handle npc, std::uint64_t seed);

    MemberAction step(const MemberFacts& facts, PlannerWorld& world, const PlannerSettings& settings);
    // For the watchdog. False when the planner has nothing better, then the watchdog takes its own step.
    bool ask(PlanAsk what, const MemberFacts& facts, PlannerWorld& world, const PlannerSettings& settings,
             MemberAction& out);
    // The same, done in the next step.
    void ask_later(PlanAsk what)
    {
        asked_ = what;
    }
    bool give(const MemberOrder& order, double now, const PlannerSettings& settings);
    // Nobody has his body any more. Orders count from now on, not from the next step.
    void given_back()
    {
        move_.lies = false;
    }
    bool lies() const
    {
        return move_.lies;
    }
    void cancel_order(std::string_view by = {})
    {
        has_order_ = has_order_ && !by.empty() && order_.by != by;
    }
    // After a change of level or when the game moved him by script.
    void drop_plan();
    // Goes on with this leg of the plan in the next step. False when the plan has no such leg.
    bool go_to_leg(std::size_t index);
    // Starts or ends a reflex. False for one that needs a danger or an opponent, those only the world can give.
    bool set_reflex(Reflex reflex);
    void set_pressure(double value);
    void set_faults(const MemberFaults& faults)
    {
        faults_ = faults;
    }
    // Works out the answer to the class with this number in the settings and goes on to the next number, which stays
    // while a search for it runs. True when there is none left.
    bool prepare(std::size_t& index, const MemberFacts& facts, PlannerWorld& world, const PlannerSettings& settings);
    // Something a class waits for happened. He acts on it after his reaction time. False without a ready plan, or
    // when it is not on him to answer. Named by his squad he answers even while he has an order.
    bool call_ready(const ReadyClass& of, double now, const PlannerSettings& settings,
                    Answerer by = Answerer::himself);
    void set_ready(const SpotChoice& spot, double now, std::string_view event = kCoverLost);
    void clear_ready()
    {
        ready_.clear();
        called_.clear();
        named_ = false;
    }
    void set_bursts(int bursts)
    {
        bursts_ = bursts;
    }
    void set_failed(std::map<std::uint64_t, double> spots)
    {
        failed_ = std::move(spots);
    }

    Handle npc() const
    {
        return npc_;
    }
    MemberState state() const
    {
        return state_;
    }
    Reflex reflex() const
    {
        return reflex_;
    }
    const MemberIntention& intention() const
    {
        return intention_;
    }
    bool under_way() const
    {
        return under_way_;
    }
    const SpotChoice& spot() const
    {
        return current_;
    }
    bool has_order() const
    {
        return has_order_;
    }
    const MemberOrder& order() const
    {
        return order_;
    }
    // Null until he acts on it.
    const Vec3* order_from() const
    {
        return has_order_ && has_order_from_ ? &order_from_ : nullptr;
    }
    const MemberFaults& faults() const
    {
        return faults_;
    }
    double pressure() const
    {
        return pressure_;
    }
    MemberTimers& timers()
    {
        return at_;
    }
    const SpotChoice& ready(std::string_view event = kCoverLost) const
    {
        static const SpotChoice none;
        const auto at = ready_.find(event);
        return at == ready_.end() ? none : at->second.spot;
    }
    const std::map<std::string, ReadyPlan, std::less<>>& ready_plans() const
    {
        return ready_;
    }
    int bursts() const
    {
        return bursts_;
    }
    const std::map<std::uint64_t, double>& failed() const
    {
        return failed_;
    }
    // He leaves every zipline alone for now: 1 was refused.
    bool walks_only(double now) const
    {
        return now < move_.walks_until;
    }
    bool has_ready_plan(double now, const PlannerSettings& settings, std::string_view event = kCoverLost) const;

  private:
    struct Wish
    {
        Vec3 around;
        const Vec3* goal = nullptr;
        bool same_floor = false;   // only spots on the floor of the goal
        bool any_exposure = false; // already in the open, or the spot is lost
        bool avoid_current = false;
        bool nearest = false; // speed before quality
        bool free_lane = false; // only spots he can shoot from
        bool to_limit = false; // a watched way will do when he can stop before it is in view
        const Vec3* nearer = nullptr;  // only spots that bring him closer to it
        const Vec3* side_of = nullptr; // only spots on another side of it
    };

    double reaction(const PlannerSettings& settings, bool ready);
    // Also true for a place he never chose, as at the start of a level.
    bool stands_at(const SpotChoice& spot, const MemberFacts& facts, const PlannerSettings& settings) const;
    double score(const SpotChoice& spot, const Wish& wish, const MemberFacts& facts,
                 const PlannerSettings& settings) const;
    // `all`, `points` and `refused` may be null. `refused` gets the reason when a better spot than `out` is there
    // but cannot be had now, and is empty otherwise.
    bool choose(const MemberFacts& facts, const Wish& wish, PlannerWorld& world, const PlannerSettings& settings,
                SpotChoice& out, double* points = nullptr, std::vector<SpotChoice>* all = nullptr,
                std::string* refused = nullptr) const;
    // Leaves for another spot of his own choice, for the watchdog or on an order that names no place.
    bool leave(PlanAsk what, Precedence by, const MemberFacts& facts, PlannerWorld& world,
               const PlannerSettings& settings, MemberAction& out);
    // Whether the order has moved him: nearer to its goal, or away from where he was when it names none.
    bool advanced(const MemberFacts& facts, const PlannerSettings& settings) const;
    void start(const SpotChoice& spot, std::string kind, Precedence by, bool urgent, const MemberFacts& facts,
               const PlannerSettings& settings, MemberAction& out);
    void next_leg(const MemberFacts& facts, const PlannerSettings& settings, bool urgent, MemberAction& out);
    void finish(bool success, std::string reason, MemberAction& out);
    void tell(std::string kind, const MemberFacts& facts, const PlannerSettings& settings, MemberAction& out,
              const Vec3* where = nullptr, std::string reason = std::string(), Handle subject = kNoHandle,
              std::string grenade = std::string());
    static const std::string* callout(const Callouts& says, std::initializer_list<std::string_view> names);
    void feel_bursts(const MemberFacts& facts, const PlannerSettings& settings, MemberAction& out);
    void feel(const MemberFacts& facts, const PlannerSettings& settings, MemberAction& out);
    bool reflexes(const MemberFacts& facts, PlannerWorld& world, const PlannerSettings& settings, MemberAction& out);
    void react(Reflex wanted, const DangerFact* danger, const MemberFacts& facts, PlannerWorld& world,
               const PlannerSettings& settings, MemberAction& out);
    void follow(const MemberFacts& facts, PlannerWorld& world, const PlannerSettings& settings, MemberAction& out);
    void obey(const MemberFacts& facts, PlannerWorld& world, const PlannerSettings& settings, MemberAction& out);
    // Out of the way of a friend who stands in his line of fire. False: he found no way to do it.
    bool clear_lane(const MemberFacts& facts, PlannerWorld& world, const PlannerSettings& settings,
                    MemberAction& out);
    void improve(const MemberFacts& facts, PlannerWorld& world, const PlannerSettings& settings, MemberAction& out);
    // Aimed at before he shows himself he waits, and looks for a place they do not aim at.
    void mind_aim(const MemberFacts& facts, const PlannerSettings& settings, MemberAction& out);
    // Goes for the ready plan of the event when it still holds.
    bool use_ready(std::string_view event, std::string kind, Precedence by, const MemberFacts& facts,
                   PlannerWorld& world, const PlannerSettings& settings, MemberAction& out);
    bool answer_call(const MemberFacts& facts, PlannerWorld& world, const PlannerSettings& settings,
                     MemberAction& out);
    bool move_on(const MemberFacts& facts, PlannerWorld& world, const PlannerSettings& settings, MemberAction& out);
    void split_time(const MemberFacts& facts);
    // Puts the limit of advance between the legs of a way he takes by choice.
    void lay_limit();
    // Stops him at the limit and lets him go on. False when he waited too long.
    bool wait_at_limit(const MemberFacts& facts, const PlannerSettings& settings, MemberAction& out);
    double spread(const PlannerSettings& settings)
    {
        return random_.range(1 - settings.think_spread, 1 + settings.think_spread);
    }
    void check(const MemberFacts& facts, const PlannerSettings& settings, MemberAction& out);
    void think(const MemberFacts& facts, PlannerWorld& world, const PlannerSettings& settings, MemberAction& out);

    std::string face_of(const MemberFacts& facts, const PlannerSettings& settings) const;
    // Seconds of the first clip his model has, 0 for none.
    void let_go(PlannerWorld& world);
    double play_first(const std::vector<MoveClip>& clips, PlannerWorld& world, const double* yaw = nullptr,
                      const MoveClip** played = nullptr, double travel = 0) const;
    // Nothing moves him any more. The order he has stays.
    void halt(std::string status, MemberAction& out);
    // These 5 come before every plan. True when one of them holds him.
    bool out_of_action(const MemberFacts& facts, MemberAction& out);
    bool yield(const MemberFacts& facts, PlannerWorld& world, const PlannerSettings& settings, MemberAction& out);
    bool fetch(const MemberFacts& facts, PlannerWorld& world, const PlannerSettings& settings, MemberAction& out);
    bool trip(const MemberFacts& facts, PlannerWorld& world, const PlannerSettings& settings, MemberAction& out);
    bool stagger(const MemberFacts& facts, PlannerWorld& world, const PlannerSettings& settings, MemberAction& out);
    bool work(const MemberFacts& facts, PlannerWorld& world, const PlannerSettings& settings, MemberAction& out);
    // He goes to the place of the order and begins what the row says there.
    void set_to_work(const ActRow& row, const MemberFacts& facts, PlannerWorld& world,
                     const PlannerSettings& settings, MemberAction& out);
    // He stands where his order wants something done, and nothing keeps him from it.
    bool at_work_place(const MemberFacts& facts, const PlannerSettings& settings) const;
    // The first end of a surrender that holds, null for none.
    const EndRow* ending(const MemberFacts& facts, const PlannerSettings& settings);
    // He calls for help: in cover he stays there. True while he does.
    bool stays_for_call(const MemberFacts& facts, MemberAction& out);
    // What he does with his body after he decided where to go.
    void move(const MemberFacts& facts, PlannerWorld& world, const PlannerSettings& settings, MemberAction& out);
    bool cower(const MemberFacts& facts, PlannerWorld& world, const PlannerSettings& settings, MemberAction& out);
    void show_hit(const MemberFacts& facts, PlannerWorld& world, const PlannerSettings& settings, MemberAction& out);
    double react(std::vector<MoveClip> clips, const MemberFacts& facts, PlannerWorld& world);
    bool drawn(std::size_t index, const FlinchRow& row, const MemberFacts& facts);
    // By chance, those he has not shown since he had shown them all first, the last one he showed at the very end.
    std::vector<MoveClip> dealt(const std::vector<MoveClip>& clips);
    void shown(const std::vector<MoveClip>& clips, const MoveClip& now);
    void wince(const MemberFacts& facts, PlannerWorld& world, const PlannerSettings& settings, MemberAction& out);
    void flinch(const MemberFacts& facts, PlannerWorld& world, const PlannerSettings& settings, MemberAction& out);
    bool stride(const MemberFacts& facts, PlannerWorld& world, const PlannerSettings& settings, MemberAction& out);
    bool dodge(const MemberFacts& facts, PlannerWorld& world, const PlannerSettings& settings, MemberAction& out);
    void take_dodge(const DodgeRow& row, std::string kind, const MemberFacts& facts, const PlannerSettings& settings,
                    MemberAction& out);
    // Both the game's count and his own have to allow it.
    bool dodge_allowed(const MemberFacts& facts) const;
    void exploit(const MemberFacts& facts, PlannerWorld& world, const PlannerSettings& settings, MemberAction& out);
    enum class Done
    {
        no,
        waits,
        yes
    };
    Done carry(const ExploitRow& row, const Opening& opening, const MemberFacts& facts, PlannerWorld& world,
               const PlannerSettings& settings, MemberAction& out);
    // Null when the leg he is on is no ride.
    const RideStep* ride_here() const;
    // yes: he is at the end of the line. no: he does not get there on it.
    Done take_ride(const RideStep& ride, const MemberFacts& facts, PlannerWorld& world,
                   const PlannerSettings& settings, MemberAction& out);
    // In the game's own data he never runs from an enemy, and he has one before him: he attacks, in cover or not.
    // Whoever is broken or has nothing to shoot with looks for cover as everybody does.
    static bool stands_his_ground(const MemberFacts& facts)
    {
        return !facts.can_flee && facts.sees_target && !facts.flees && !facts.out_of_ammo;
    }
    bool shot_at(const MemberFacts& facts, const PlannerSettings& settings) const
    {
        return last_incoming_ >= 0 && facts.now - last_incoming_ <= settings.burst_window_s;
    }

    Handle npc_ = kNoHandle;
    Random random_;
    MemberState state_ = MemberState::at_post;
    MemberIntention intention_;
    MemberFaults faults_;
    MemberTimers at_;

    MemberOrder order_;
    bool has_order_ = false;
    Vec3 order_from_; // where he was when he began to act on it
    bool has_order_from_ = false;
    PlanAsk asked_ = PlanAsk::none;

    SpotChoice current_; // where he is or goes
    bool under_way_ = false;
    bool way_lost_ = false; // the leg failed and what replaces it is still searched
    bool again_ = false; // the current leg has to be started
    bool by_choice_ = false; // nothing drives him, so he respects the limit of advance
    bool halted_ = false;    // he waits at the limit
    std::vector<double> leg_seconds_;
    std::map<std::uint64_t, double> failed_; // spot, until

    Reflex reflex_ = Reflex::none;
    bool forced_ = false; // by script
    std::uint64_t reflex_about_ = 0;
    std::uint64_t answered_ = 0; // the danger that was dealt with
    bool melee_decided_ = false;
    bool melee_flees_ = false;
    double melee_since_ = 0;

    double pressure_ = 0;
    double spot_pressure_ = 0; // since he went for this spot
    double last_step_ = -1;
    double last_incoming_ = -1;
    std::map<std::string, ReadyPlan, std::less<>> ready_; // by event
    std::string called_; // the event he answers with its ready plan
    double called_at_ = 0; // he acts from here on
    bool named_ = false;   // his squad chose him for it
    int bursts_ = 0;       // from this spot
    double patience_ = 0;  // his share of relocate_after at this spot, 0: not drawn yet
    std::map<std::string, double, std::less<>> told_;
    struct NearDanger
    {
        DangerFact danger;
        bool burst = false;
    };
    std::map<std::uint64_t, NearDanger> near_dangers_; // of the last step

    // Everything of planner_moves. A clock that went back sets it anew.
    struct Moves
    {
        bool held = false; // he surrendered, is down or dazed: he plans nothing
        bool no_ammo = false;
        bool synced = false;
        bool dazed = false;
        bool calls = false;

        bool trapped = false; // he looked for a place to go and there is none
        bool cower_judged = false;
        bool cowers = false;
        double cower_at = 0; // told again then

        std::set<std::pair<std::size_t, std::size_t>> strode; // on this way: leg and row that were judged
        double cut_until = -1; // a move cut his leg short, it goes on then. Below 0: none did
        double dodge_at = -1;  // he has seen it by then, below 0: nothing to dodge
        bool dodge_judged = false;
        std::uint64_t dodge_about = 0; // the danger, 1 for fire
        int dodges = 0;                // in the period that began then
        double dodges_began = 0;
        double dodged = -1; // below 0: never

        double down_until = -1; // below 0: he is on his feet
        double limps_until = -1;
        double limp_stress = 0;

        bool lies = false; // out of action

        bool works = false;
        ActRow act; // while he works
        Handle act_on = kNoHandle;
        bool act_ends = false; // the last clip of it plays
        double act_at = 0;     // the clip is over
        double act_until = 0;  // the loop is
        bool clip_holds = false; // the last clip of an act or of his surrender goes on until it is ended
        bool act_over = false; // another order came

        double flinches_at = 0; // not before
        std::map<std::size_t, double> winces_at; // the same, by row
        std::vector<std::string> flinched; // the clips of hits and near misses he has shown, the last one at the end
        double winced_until = 0;
        double reacts_until = 0; // his body shows a hit, he does nothing else

        double lost_at = -1;  // his weapon, below 0: he holds it
        double takes_at = -1; // it is in his hands then, below 0: he does not bend down for it
        double risen_at = 0;  // and that clip is over
        double way_at = 0;    // the next look for a way to it

        bool yields = false;
        bool stood = false; // the weapon is out of his hands
        bool runs = false;  // he looks for a place to run to
        double drops_at = 0;
        double pose_at = 0;
        struct End
        {
            double since = -1;
            bool judged = false;
        };
        std::map<std::size_t, End> ends; // by row

        double ride_asked = -1; // below 0: not yet
        bool rode = false;      // since then
        double walks_until = 0;

        struct Chance
        {
            double until = 0;
            double at = 0;            // he has understood it by then
            std::vector<double> luck; // 1 draw for each row
            bool used = false;
        };
        std::map<std::string, Chance, std::less<>> chances; // by kind, about `chance_of`
        Handle chance_of = kNoHandle;
        std::string presses; // the kind of opening he fires into, empty: none
        double press_until = 0;
        std::string press_rate;
    };
    Moves move_;
};
} // namespace npci
