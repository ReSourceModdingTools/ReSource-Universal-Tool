// Service "member": 1 planner per managed NPC. It keeps what the NPC is about to do across every new schedule and
// every change of squad, and it holds the rules no order can break: moving or in cover, no fire from the open, no
// fire through friends, no spot or lane of another soldier, no leaving of cover without the token.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "../kernel/types.hpp"

namespace npci
{
enum class MemberState
{
    in_cover,
    moving,
    reflex,
    at_post // relaxed soldiers only
};

// What decided the current intention. A lower value goes first.
enum class Precedence
{
    invariant,
    reflex,
    order,
    initiative
};

// The giver of what comes from his squad.
inline constexpr std::string_view kSquadOrder = "squad";

struct MemberOrder
{
    std::string by; // who gave it, only he takes it back and is told how it ended
    // Every row of "acts" in member.json is a kind too: he goes to the goal itself and does there what the row says.
    std::string kind; // "advance", "hold", "suppress", "withdraw", "flank", "search", "guard", "relocate"
    Vec3 goal;
    bool has_goal = false;
    Handle target = kNoHandle; // who it is about
    int priority = 0;
    double issued = 0;
    double expires = 0; // 0: until replaced
    std::string rate_of_fire; // empty: the member chooses
    // Set by the squad when the member holds the token for leaving cover. Without a squad nobody asks for one.
    bool may_move = true;
    // He goes although he is seen or shot at on the way, and waits for nobody's turn. A danger such as a grenade and
    // somebody right at him still come first.
    bool at_risk = false;
};

struct MemberIntention
{
    std::string goal_kind;
    Precedence by = Precedence::initiative;
    Vec3 goal;
    std::vector<Vec3> steps; // ends of the legs, in order
    std::size_t current = 0;
    // 1 of the steps is no end of a leg but the last place before an opponent could hit him on the way.
    bool has_limit = false;
    std::size_t limit_step = 0;
    Vec3 fallback;
    bool has_fallback = false;
    double started = 0;
    double expected = 0; // seconds the current leg should take
    std::string status;  // "moving", "in cover", "waiting for a safe route",
                         // "waiting for cover fire", "evading"
};

// Each must stay 0. They count member steps, not NPCs.
struct MemberFaults
{
    std::uint64_t open_dwell = 0;   // stood in the open for longer than the reaction time allows
    std::uint64_t open_fire = 0;    // fired while standing in the open
    std::uint64_t lane_fire = 0;    // fired with a friend in the lane
    std::uint64_t reserved_use = 0; // headed for a spot of somebody else, or left cover without the token
};

class Members
{
  public:
    virtual bool known(Handle npc) const = 0;
    virtual MemberState state(Handle npc) const = 0;
    virtual bool intention(Handle npc, MemberIntention& out) const = 0;
    // False when the member already holds an order of higher priority, or is not known.
    virtual bool order(Handle npc, const MemberOrder& order) = 0;
    // Only an order that `by` gave; empty: whoever gave it.
    virtual void cancel_order(Handle npc, std::string_view by) = 0;
    // His body is somebody else's until this game time, 0 ends it: the planner starts nothing, holds his fire and
    // gives his order back as failed. For a module that plays its own clips on him. False: not known.
    virtual bool take_body(Handle, double /*until*/)
    {
        return false;
    }
    // On his way to a place his planner chose, also while he waits on it.
    virtual bool relocating(Handle) const
    {
        return false;
    }
    // His planner does not let him fire at the moment.
    virtual bool fire_held(Handle) const
    {
        return false;
    }
    virtual MemberFaults faults() const = 0;
    virtual std::vector<Handle> all() const = 0;

  protected:
    ~Members() = default;
};
} // namespace npci
