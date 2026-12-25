// Service "squad": the coordinator of every squad group. It is the only authority on who belongs to which squad,
// who leads, who does what, who holds which spot and whose turn it is to move, reload or shoot.
// Engine-free. Fetch it with service_of<SquadService>(host, "squad") when it is needed; null means it is off.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "../kernel/types.hpp"

namespace npci
{
enum class MoraleState : std::uint8_t
{
    steady,
    emboldened,
    shaken,
    pinned,
    broken,
    rallied,
    last_survivor
};

inline const char* morale_name(MoraleState state)
{
    switch (state)
    {
    case MoraleState::emboldened:
        return "emboldened";
    case MoraleState::shaken:
        return "shaken";
    case MoraleState::pinned:
        return "pinned";
    case MoraleState::broken:
        return "broken";
    case MoraleState::rallied:
        return "rallied";
    case MoraleState::last_survivor:
        return "last_survivor";
    default:
        return "steady";
    }
}

// 1 row of the trait table in npc-tactics.json. Nothing outside the data knows what a row stands for.
struct TraitRow
{
    std::string id;
    double rank = 0;             // the highest living rank that can lead leads
    double command_skill = 0;    // 0 to 1, which plans he can run
    double span_of_control = 0;  // how many soldiers he directs without a second element leader
    double team_size = 0;        // the size of an element under him
    double ack_speed = 0;        // scales every delay between hearing and acting
    double composure = 0;        // 0 to 1, how little a loss weighs on him
    double composure_spread = 0; // each soldier differs by up to this
    double panic_resistance = 0; // 1: he never runs, he withdraws fighting
    double rally_strength = 0;
    double rally_radius = 0;
    double compliance = 0; // 0 to 1, how willingly he follows a risky order
    double surrender = 0;  // 0 to 1, how much of his wish to fight on goes when he is cornered
    bool can_lead = false;
    bool can_rally = false;
    bool has_morale = false;
    bool withdraws_fighting = false;
    bool mechanical = false;
    std::string backup_requests; // "none", "reinforcements" or "both"
};

// How the soldier's state of mind changes what he does. 1 leaves a value as it is.
struct MoraleEffect
{
    double exposure = 1;      // scales how long he stays exposed
    double peek = 1;          // scales how often he shows himself
    double miss_add = 0;      // added to his chance to miss
    double reaction_time = 1; // scales his delays
    double will = 1;          // scales his willingness to follow a risky order
    bool may_attack = true;   // false: only cover, moving away and staying alive
    bool may_advance = true;
};

struct MemberView
{
    Handle who = kNoHandle;
    SquadId squad = kNoSquad;
    TraitRow traits;
    std::string role; // role in the running plan, empty without 1
    int element = 0;  // members with the same number work together
    bool leader = false;
    MoraleState morale = MoraleState::steady;
    double morale_since = 0;
    double confidence = 0;  // 0 to 1
    double suppression = 0; // 0 to 1
    MoraleEffect effect;
    bool draws_attention = false; // his order is to be the one the enemy looks at
};

// Who of the squad answers something that was prepared for, such as an enemy who pushes.
struct Assignment
{
    bool answers = false;   // false: somebody else does, he goes on with what he does
    std::uint64_t spot = 0; // the cover spot of service "world" he goes to, 0: the one he prepared himself
};

// The intent of an order that must not be heard or seen coming.
constexpr std::string_view kStealthIntent = "stealth";
// The intent of an order to stay in view and keep firing, so that the enemy looks at him and not at those who go round.
constexpr std::string_view kDecoyIntent = "decoy";

// What a member was told to do. It is his only from `act_at` on: that is when he has heard it and reacted.
struct Order
{
    std::uint64_t id = 0;
    SquadId squad = kNoSquad;
    Handle issuer = kNoHandle;
    Handle addressee = kNoHandle;
    // "advance", "suppress", "hold", "flank", "clear", ... as in the plan library. SquadService::order_for gives the
    // kind of member plan instead that "verbs" in npc-tactics.json has for it.
    std::string verb;
    std::string plan;
    std::string step;
    std::string role;
    std::string intent;   // kStealthIntent: neither calls nor signs that tell the enemy, kDecoyIntent, else empty
    std::string purpose;  // what a throw is for, a purpose of the service "ordnance". Empty: his own grenade
    std::string fallback; // verb to use when the order cannot be carried out
    bool at_watch = false; // `watch` is the spot he acts on from where he is, such as the aim of a grenade
    std::string place;    // what kind of place it means, when has_position is false the member finds 1 himself
    Vec3 position;
    bool has_position = false;
    Vec3 watch; // where to look or aim
    bool has_watch = false;
    Handle target = kNoHandle;
    double issued = 0;
    double act_at = 0;
    double expires = 0; // 0: until the next order
    double exposure_budget = 0; // seconds in the open per dash
    int priority = 0;
    bool wait_for_token = false; // move only while holding the move token
    bool prepared = false; // the answer to something the squad was ready for: nobody has to say it first
};

// 1 thing only 1 soldier may use at a time: a cover spot, a lane, a doorway, a target slot. The world service
// supplies the ids and which ids get in each other's way.
struct Reservation
{
    std::string resource; // "node:123", "portal:7", "point:..." - any id, compared as text
    std::vector<std::string> blocks; // other ids that cannot be used while this 1 is held
    Handle holder = kNoHandle;
    std::string purpose;
    double from = 0;
    double until = 0; // the grant ends by itself then
    int priority = 0;
};

enum class Token : std::uint8_t
{
    move,
    reload,
    shoot
};

enum class FireMode : std::uint8_t
{
    hold,    // do not fire
    aimed,   // single aimed fire at a target seen
    sustain, // keep the enemy down
    opening  // the first heavy burst of a base of fire
};

// When and how a member of the base of fire shoots.
struct FireSlot
{
    FireMode mode = FireMode::hold;
    double begin = 0;
    double end = 0; // his burst
    double next = 0; // begin of his next burst when nothing changes
    Handle target = kNoHandle;
    Vec3 aim;
    bool has_aim = false;
};

enum class JoinAnswer : std::uint8_t
{
    joined,
    unknown_squad,
    same_squad,
    not_same_side
};

class SquadService
{
  public:
    // Who is who.
    virtual SquadId squad_of(Handle soldier) const = 0;
    virtual std::vector<SquadId> squads() const = 0;
    virtual std::vector<Handle> members(SquadId squad) const = 0;
    virtual int team_of(SquadId squad) const = 0;
    // kNoHandle while nobody commands.
    virtual Handle leader(SquadId squad) const = 0;
    // True from the moment the squad notices its leader is gone until the next 1 took over. No squad order comes.
    virtual bool command_gap(SquadId squad) const = 0;
    virtual bool member(Handle soldier, MemberView& out) const = 0;

    // The plan and its orders.
    virtual std::string plan_of(SquadId squad) const = 0;
    virtual std::string step_of(SquadId squad) const = 0;
    // False when he has none that he has already heard and reacted to.
    virtual bool order_for(Handle soldier, Order& out) const = 0;
    // The member planner reports the end of an order. `reason` is empty on success, else such as "no_route",
    // "empty", "blocked_lane".
    virtual void order_done(Handle soldier, std::uint64_t order, bool success, std::string_view reason) = 0;
    // An order from outside the plan library (a level designer's stage, a script). An empty addressee means all.
    // Returns its id, 0 when the squad is unknown.
    virtual std::uint64_t give_order(const Order& order) = 0;
    // Orders from outside no longer hold the squad: it plans for itself from now on.
    virtual void end_orders(SquadId squad) = 0;

    // The only reservation table. A request that loses says who holds the thing.
    virtual bool reserve(const Reservation& wanted, Handle* holder) = 0;
    virtual void release(Handle holder, std::string_view resource) = 0;
    virtual void release_all(Handle holder) = 0;
    // The living grant that keeps `soldier` from using `resource`, kNoHandle when there is none.
    virtual Handle conflict(std::string_view resource, Handle soldier) const = 0;

    // Whose turn it is. `at`: who he shoots at when his squad gave him nobody.
    virtual bool take_token(Handle soldier, Token token, Handle at = kNoHandle) = 0;
    virtual void drop_token(Handle soldier, Token token) = 0;
    virtual bool has_token(Handle soldier, Token token) const = 0;
    virtual FireSlot fire_slot(Handle soldier) const = 0;
    // The enemy the squad gave him to deal with. kNoHandle: enough others are on it, he covers and keeps his fire.
    virtual Handle target_of(Handle soldier) const
    {
        (void)soldier;
        return kNoHandle;
    }
    // The direction he watches while he has nothing better to look at, as a point. False when he has none.
    virtual bool watch_of(Handle soldier, Vec3& out) const
    {
        (void)soldier;
        (void)out;
        return false;
    }
    // Whether the squad has shared out who answers `event`, a name of the list "ready" in npc-tactics.json and
    // member.json. False: nobody decided, every soldier decides for himself.
    virtual bool assignment_of(Handle soldier, std::string_view event, Assignment& out) const
    {
        (void)soldier;
        (void)event;
        (void)out;
        return false;
    }
    // The longest silence the base of fire may leave now, 0 when no base of fire is set.
    virtual double silence_bound(SquadId squad) const = 0;

    // Aggression is -1 (passive) to 1 (relentless), difficulty 0 (easiest) to 1 (hardest). `tuning` gives a value
    // of either profile as it is in force for the squad, by its key in npc-tactics.json.
    virtual double aggression(SquadId squad) const = 0;
    virtual double difficulty(SquadId squad) const = 0;
    virtual void set_aggression(SquadId squad, double level) = 0;
    virtual void set_difficulty(SquadId squad, double level) = 0;
    virtual double tuning(SquadId squad, std::string_view key, double fallback) const = 0;

    // Used by the team module. `joining` ends and its members belong to `into`.
    virtual JoinAnswer merge(SquadId into, SquadId joining) = 0;
    // The listed members leave and form a squad of their own that keeps what the old 1 knew. kNoSquad when
    // nobody of the list belongs to the squad.
    virtual SquadId split(SquadId squad, const std::vector<Handle>& leaving) = 0;
    // A soldier who changed sides leaves his squad, his spots and his tokens.
    virtual void turned(Handle soldier) = 0;
    // A machine of the squad turned against it or fell. `gain` is the shock for those within `radius` of `where`.
    virtual void machine_shock(SquadId squad, double gain, const Vec3& where, double radius) = 0;
    // Backup as the squad knows it: 0 none asked, 1 promised by somebody who committed, 2 arrived, -1 failed.
    virtual void backup_state(SquadId squad, int state, double eta) = 0;
    // How many attackers and what pace the director allows, 0 to 1. 1 changes nothing.
    virtual void pressure(SquadId squad, double share) = 0;
    // Living share, broken share and strength of the squad as it believes them, for requests and merges.
    struct Condition
    {
        double strength = 0;     // living members it believes in
        double living_share = 1; // of the strength it began with
        double broken_share = 0;
        double pinned_seconds = 0;
        double threat = 0; // believed enemy strength over own strength
        double enemy_distance = -1; // -1 unknown
        bool safe_route = true;
        bool can_be_led = true; // a living member can lead
        bool in_combat = false;
        double combat_since = 0;
        Vec3 centre;
    };
    virtual bool condition(SquadId squad, Condition& out) const = 0;

  protected:
    ~SquadService() = default;
};
} // namespace npci
