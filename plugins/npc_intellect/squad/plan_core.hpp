// The plan library: infantry drills as data. A plan is chosen by what the squad honestly knows, staffed by shares
// of the men who are left, and repaired step by step when something goes wrong. Engine-free.
#pragma once

#include <cstddef>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "../kernel/kernel.hpp"
#include "squad_api.hpp"
#include "tactics_core.hpp"

namespace npci
{
struct PlanWeight
{
    std::string feature;
    bool inverted = false; // counts how little of it there is
    double weight = 0;
};

struct PlanRole
{
    std::string name;
    double weight = 0;    // his part of the squad
    int wanted = 1;       // men it takes to do it well
    int least = 1;        // men it takes at all; 0: it can stay empty
    bool optional = false; // staffed only when its share is large enough
    std::string merges_into; // who takes its orders when nobody fills it
    bool fires = false;   // part of the base of fire
    bool attacks = false; // needs a man who may attack
    bool advances = false; // needs a man who may advance
    // He works from his weapon's own distance: no place closer to the threat than that, and he moves off when the
    // threat comes closer.
    bool keeps_distance = false;
    std::map<std::string, double, std::less<>> suits; // which abilities make somebody good at it
    // Who takes this role whatever its size: everybody for whom all tests of 1 of these groups hold. Nobody else gets
    // it. The other roles share the rest of the men.
    std::vector<std::vector<FactTest>> asks;
};

struct StepOrder
{
    std::string role;
    std::string verb;
    std::string place;    // what kind of place to look for, empty when he stays
    std::string fallback; // verb when it cannot be carried out
    std::string fire;     // "opening", "sustain", "aimed" or "hold", empty when he decides
    double lead = 0;      // seconds before the step's own start (below 0) or after it
    bool token = false;   // moves only while he holds the move token
    bool together = false; // everybody with this order arrives at the same time
    std::string intent;    // kStealthIntent: nothing may tell the enemy that he comes. kDecoyIntent: he is to be seen
    std::string purpose;   // what a throw is for, a purpose of the service "ordnance"
    // What they do together at the start of the step, a use of the service "repertoire", such as a door kicked in by
    // the men who stand at it. Without the service or a fitting clip everybody just does what the order says.
    std::string scene;
};

// Something thrown or sent out besides the orders of a step, by whoever has the means for the purpose.
struct StepUse
{
    std::string purpose;          // of the service "ordnance"
    std::string at;               // "threat", "between" the squad and the threat, or "squad"
    std::vector<FactTest> when;   // all true, else it is left out
};

struct PlanStep
{
    std::string id;
    std::vector<StepOrder> orders;
    std::vector<FactTest> until; // all true: the step is done
    std::vector<FactTest> go;    // all true: the moment to begin has come, such as an enemy who reloads
    double patience = 0;         // seconds to wait for that moment; then it begins without it
    double expected = 0;         // seconds
    bool needs_cover_fire = false; // moving waits until the enemy is held down
    bool lingers = false; // takes longer the more there is to be wary of, by the fact "wary"
    std::vector<StepUse> uses;
};

struct PlanTemplate
{
    std::string id;
    std::string solo;                 // the plan to use instead when the men are too few
    std::vector<std::string> states;  // "relaxed", "suspicious", "search", "combat"
    std::string trigger;              // not empty: only started by this trigger, never by score
    std::vector<std::string> also_on; // triggers that can start it besides being chosen by score
    std::string awaits;               // the trigger this plan lies in wait for, which does not break it off
    std::vector<FactTest> needs;
    std::vector<FactTest> keeps; // no longer true: the plan has lost its point and ends
    std::vector<PlanWeight> weights;
    double base = 0;
    double push = 0;       // how much aggression speaks for it, below 0 against it
    // Keys of the aggression profiles whose value scales this plan's worth, to how much of it counts, 0 to 1.
    std::map<std::string, double, std::less<>> styles;
    std::string pick;      // of the plans with the same trigger: the profile key that says how often it is this one
    std::map<std::string, Curve, std::less<>> pick_curves; // and how much each of these facts scales that
    bool or_another = false; // an order of it that cannot be carried out makes room for another plan of the trigger
    double risk = 0;       // 0 to 1
    double complexity = 0; // 0 to 1, against command skill and difficulty
    bool repeats = false;  // begins again after the last step
    bool withdraws = false; // orders of this plan are followed by every man who can move
    std::vector<PlanRole> roles;
    std::vector<PlanStep> steps;

    double seconds() const;
    bool in_state(std::string_view state) const;
    const PlanRole* role(std::string_view name) const;
};

// Who answers something the squad is prepared for. It is shared out before it happens, so nobody has to wait for an
// order and not everybody turns to the same thing.
struct ReadyDuty
{
    bool answers = false;
    std::string fire; // how he shoots while `when` holds, empty: as his order says
    // What he does about an enemy who is in no state to fight. `answer` is 1 of the answers the row of the weakness
    // in knowledge.json names, empty: he takes no part in it.
    std::string answer;
    std::string verb, place, fallback;
    std::vector<std::string> purposes; // of the service "ordnance", for a verb that throws. The first he can counts
    std::vector<FactTest> needs;       // what has to hold for it, on the squad's features
    std::string otherwise;             // the role whose duty he takes when this one is not open to him
    double arrives = 0; // share of the way that has to fit into the time the weakness lasts, 0: any
};
struct ReadyAnswer
{
    std::string event;          // the name of the row in the list "ready" of member.json
    std::vector<FactTest> when; // all true: it is happening. Only needed for `fire`
    PlanTemplate cast;          // only its roles count
    std::map<std::string, ReadyDuty, std::less<>> duties; // by role
};

struct PlanSettings
{
    double risk_aggression = 0;   // share of a plan's risk that full aggression does not mind
    double risk_weight = 0, time_weight = 0, time_scale = 0;
    double fail_memory = 0, fail_fade = 0; // how long a failed plan stays unattractive
    double switch_margin = 0, repeat_penalty = 0;
    double unpredictability = 0, pick_window = 0;
    double commit_share = 0;      // how much of a plan is run before a better 1 may replace it
    double feature_jump = 0;      // a change this large reopens the choice at once
    double role_switch_margin = 0;
    double swap_margin = 0;       // how much worse at it a man may be who takes over the part of another
    double late_margin = 0;       // share over the expected time that counts as late
    double loss_share = 0;        // losses since the step began that count as a failure
    double base_lost = 0, pinned = 0, contact_lost = 0, too_quiet = 0; // seconds
    double displaced = 0;         // distance from the ordered spot
    double low_ammo = 0;          // share left
    double sync_window = 0;       // how long the faster element waits
    double repair_stretch = 0;    // a repair may make the step this much longer
    double tries = 0;             // repairs of 1 step before the plan is given up
    double arrive_radius = 0;
    double clear_seconds = 0;     // a room is looked at for this long before the next
    std::map<std::string, std::vector<std::string>, std::less<>> repairs; // failure to the repairs to try, in order
    std::vector<PlanTemplate> plans;

    const PlanTemplate* plan(std::string_view id) const;
    // The plans a trigger can start. All but the first carry `pick`, else they would never be used.
    std::vector<const PlanTemplate*> triggered(std::string_view trigger) const;
};

void read_plan_settings(const Json& root, PlanSettings& out, Problems& problems);
void read_ready_answers(const Json& root, std::vector<ReadyAnswer>& out, Problems& problems);

// How many men each role of the plan gets, in the order of plan.roles. Empty when the plan cannot be staffed.
std::vector<int> size_roles(const PlanTemplate& plan, int men);

// Why plans failed lately, so the squad does not run into the same fire twice.
class PlanMemory
{
  public:
    void failed(std::string_view plan, double now);
    void used(std::string_view plan);
    void clear();
    double penalty(const PlanSettings& set, std::string_view plan, double now) const;

  private:
    struct Entry
    {
        double weight = 0;
        double at = 0;
    };
    std::map<std::string, Entry, std::less<>> failed_;
    std::string last_;
};

struct PlanQuestion
{
    const Facts* facts = nullptr; // features, 0 to 1 where they are shares
    const Facts* extra = nullptr; // added to a plan's worth by its id, may be null
    std::string_view state;
    int men = 0;
    double aggression = 0;
    double skill = 1;          // the leader's, times what difficulty allows
    std::string_view running;  // id of the running plan, empty when there is none
    double progress = 0;       // 0 to 1 of the running plan
    double commitment = 1;     // scales how firmly the running plan is kept
    // A value of the squad's profiles by its key, for `styles`. Empty: every style counts 1.
    std::function<double(std::string_view)> tuning;
    // What was learned about a plan from how it went before, 1 leaves its worth. Empty: nothing was.
    std::function<double(std::string_view)> learned;
    double now = 0;
};

struct PlanScore
{
    const PlanTemplate* plan = nullptr;
    double utility = 0;
};

// The plan's own worth without chance. False when it cannot be run now.
bool score_plan(const PlanSettings& set, const PlanTemplate& plan, const PlanQuestion& ask, const PlanMemory& memory,
                double& utility);
// Every plan that can be run, the best first.
std::vector<PlanScore> rank_plans(const PlanSettings& set, const PlanQuestion& ask, const PlanMemory& memory);
// The best 1, or by chance another that is as good within pick_window. Null when nothing fits.
const PlanTemplate* choose_plan(const PlanSettings& set, const PlanQuestion& ask, const PlanMemory& memory,
                                Random& dice);

// What the squad sees of its running step.
struct StepWatch
{
    double elapsed = 0;    // without the time the squad could not act
    double expected = 0;
    double losses = 0;     // share of the men it began with
    double base_silent = 0; // seconds the base of fire is gone while others are exposed
    double pinned = 0;     // seconds movers are pinned
    double contact_lost = 0;
    double quiet = 0;      // seconds without any enemy activity while attacking
    double displaced = 0;  // of the man farthest from his spot, once he had arrived
    double ammo = 1;       // of the base of fire
    double surprised = 0;  // 1: the enemy showed up where nobody expected it
    bool cover_spoiled = false;
    bool route_blocked = false;
    bool helper_lost = false;
    bool morale_broke = false;
    bool leader_down = false;
};

// The first thing that went wrong, by the names of the "repairs" table. Empty when nothing did.
std::string_view find_failure(const PlanSettings& set, const StepWatch& watch);
} // namespace npci
