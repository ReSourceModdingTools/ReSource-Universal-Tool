// The planners of all soldiers, and what other modules and script see of them. Service "member" is this book.
// Engine-free: the glue brings the facts of a step and carries out the answer.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../kernel/kernel.hpp"
#include "../kernel/registry.hpp"
#include "planner_core.hpp"
#include "planner_orders.hpp"
#include "way_search.hpp"

namespace npci
{
// The part "game" of member.json: what the game side looks at.
struct PlannerGame
{
    double cover_radius = 0; // where he looks for cover
    std::int64_t cover_wanted = 0; // spots worked out per search
    double spot_spacing = 0;
    double settled_speed = 0; // slower counts as standing
    std::vector<std::string> near_miss_conditions;
    std::vector<std::string> hit_conditions;
    // Events for what the game does with him by itself, by the name of the condition or schedule that began.
    std::map<std::string, std::string> condition_says, schedule_says;
    double suppressed_gain = 0; // share of a squad's suppression that counts as pressure on his aim
    double danger_notice_s = 0; // a danger this far ahead counts
    double compromised_mark_s = 0;
    double melee_ahead_s = 0; // an opponent who runs at him counts as this much nearer
    double open_dash_s = 0;   // how far he runs where no cover is known, as time
    bool steers = true;       // false: soldiers fight the way the game itself makes them, to compare with
    double hold_steps = 0;    // a hold on his fire lasts this many of his decisions, so none runs out between 2
    double watch_s = 0;       // his eyes stay on the place he watches this long before they are told again
    double suppress_radius = 0; // of the ground 1 man keeps busy with his fire
    double lane_half_width = 0; // of the line of fire he claims while he covers
    double reload_wait_s = 0;   // a reload that did not happen by then gives his turn back
    std::string reload_schedule; // of the game
    double search_wait_s = 0; // without an answer by then a way counts as not known
    double search_keep_s = 0; // the ways he looked at are good for this long
    double push_speed = 0;    // an opponent who comes at least this fast pushes
    double push_angle = 0;    // degrees off the line to the soldier that still count as coming at him
    double push_again_s = 0;  // after this long without 1 the next push is news again
    std::map<std::string, std::string> dodge_conditions; // of the game, and the kind of threat each one reports
    std::vector<std::string> no_ammo_conditions;
    std::vector<std::string> synced_melee_schedules;
    std::vector<std::string> flinch_schedules;
    std::vector<std::string> flinch_selectors; // of the game, passed over for whoever has clips for the "hit" rows
    std::map<std::string, double, std::less<>> trait_fallback; // for somebody without an outfit
    double friend_near = 0; // units to a man of another squad
};

bool read_planner_game(std::string_view text, PlannerGame& out, Problems& problems);

class MemberBook final : public Members
{
  public:
    explicit MemberBook(Kernel& kernel) : kernel_(kernel)
    {
    }

    void set_settings(const PlannerSettings& settings, const PlannerGame& game)
    {
        settings_ = settings;
        game_ = game;
    }
    const PlannerSettings& settings() const
    {
        return settings_;
    }
    const PlannerGame& game() const
    {
        return game_;
    }

    // 1 step of a soldier, his planner is made at the first. Faults of the step are also told as events.
    MemberAction step(Handle npc, const MemberFacts& facts, PlannerWorld& world);
    // For the watchdog, in the same decision. Uses the facts of the last step.
    bool ask(Handle npc, PlanAsk what, PlannerWorld& world, MemberAction& out);
    // 1 ready plan more, see MemberPlanner::prepare. True when all are done or he is gone.
    bool prepare(Handle npc, std::size_t& index, PlannerWorld& world);
    // He sees an opponent come at him. The first of a push is told to his squad and to every other module.
    void sees_push(Handle npc, SquadId squad, Handle opponent, const Vec3& where);
    // Null for somebody without a planner.
    SpotSearches* searches(Handle npc);
    const SpotSearches* searches(Handle npc) const;
    void forget(Handle npc);
    void clear();
    // Who else is at this spot or on his way to it. kNoHandle: nobody.
    Handle holder(std::uint64_t spot, Handle except) const;
    // Where the others are or go, so 2 soldiers do not choose places next to each other.
    std::vector<Vec3> places(Handle except) const;

    MemberPlanner* planner(Handle npc);
    const MemberPlanner* planner(Handle npc) const;
    const MemberFacts* facts(Handle npc) const;
    double now() const
    {
        return kernel_.now();
    }
    // Whether he may take up what the squad wants of him. Told as an event when he has to wait or it was lost.
    bool may_take(const CalledOrder& order, bool voiced);
    OrderEars& ears()
    {
        return ears_;
    }
    void set_faults(const MemberFaults& faults); // of those who are gone; the living start at 0 again

    bool known(Handle npc) const override;
    MemberState state(Handle npc) const override;
    bool intention(Handle npc, MemberIntention& out) const override;
    bool order(Handle npc, const MemberOrder& order) override;
    void cancel_order(Handle npc, std::string_view by) override;
    bool take_body(Handle npc, double until) override;
    bool body_taken(Handle npc) const;
    bool relocating(Handle npc) const override;
    bool fire_held(Handle npc) const override;
    void set_fire_held(Handle npc, bool on);
    MemberFaults faults() const override;
    std::vector<Handle> all() const override;

  private:
    struct Row
    {
        explicit Row(MemberPlanner made) : planner(std::move(made))
        {
        }
        MemberPlanner planner;
        MemberFacts facts;
        SpotSearches searches;
        bool fire_held = false; // whatever the reason: his place, a friend in the lane, whose turn it is
        double body_until = 0; // another module moves his body until then
    };
    void tell(Handle npc, const MemberNews& news);
    void tell(Handle npc, std::string_view kind, std::string_view reason, const Vec3& where,
              Handle subject = kNoHandle);

    Kernel& kernel_;
    PlannerSettings settings_;
    PlannerGame game_;
    std::map<Handle, Row> rows_;
    MemberFaults gone_;
    OrderEars ears_;
    std::map<std::pair<SquadId, Handle>, double> pushes_; // seen last
};

// Every value, question, action and event of the planner.
void register_member(Registry& registry, MemberBook& book, Problems& problems);
} // namespace npci
