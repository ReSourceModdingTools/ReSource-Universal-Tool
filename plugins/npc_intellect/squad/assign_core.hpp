// Who does what, who watches where, who shoots whom, and when each element starts so that they arrive together.
// Engine-free. All answers are the best split over the whole squad, not man by man.
#pragma once

#include <cstddef>
#include <functional>
#include <limits>
#include <string>
#include <vector>

#include "plan_core.hpp"
#include "settings_reader.hpp"
#include "squad_api.hpp"

namespace npci
{
constexpr std::size_t kUnassigned = static_cast<std::size_t>(-1);

// The cheapest way to give each row its own column (Hungarian method). `cost` is row by row, every row as long as
// the first. A cost of kForbidden is never used. Rows without a column get kUnassigned.
constexpr double kForbidden = std::numeric_limits<double>::infinity();
std::vector<std::size_t> assign(const std::vector<std::vector<double>>& cost);

// What a weapon can do, read from its own fields.
struct WeaponFigures
{
    double magazine = 0;
    double shots_per_second = 0;
    double burst_shots = 0;
    double burst_rest = 0;
    double reach = 0;    // farthest distance it fights at
    double standoff = 0; // closest distance it fights at
    double close_damage = 0;
    double suppresses = 0; // 1 when it may fire at a place without seeing the enemy
    double grenades = 0;
    double mechanical = 0;

    double burst_seconds() const;
};

// Each ability is a man's place in his own squad, 0 to 1. No weapon has to reach a fixed number to be good.
// Keys: volume, endurance, reach, standoff, close, suppress, grenade, machine, health, command, unnoticed, watched.
struct Candidate
{
    Handle who = kNoHandle;
    WeaponFigures weapon;
    double health = 1;
    double rank = 0;
    double noticed = 0; // 0 to 1, how much the enemies know of him. A flanker is somebody they do not know of
    bool may_attack = true;
    bool may_advance = true;
    std::string role; // what he does now
    Facts person;     // what is known about him besides, such as the traits of his outfit. Ranked like the rest

    // A number of his own, for the distances he fights at else that of his weapon.
    double of_his_own(std::string_view name) const;
};
std::vector<Facts> rank_abilities(const std::vector<Candidate>& men);

// The role index of each man, kUnassigned for a man no role is open to. `counts` is from size_roles.
std::vector<std::size_t> assign_roles(const PlanTemplate& plan, const std::vector<int>& counts,
                                      const std::vector<Candidate>& men, double switch_margin);

// The same for a whole plan: first the roles that ask for certain men, then the others by size.
std::vector<std::size_t> cast_roles(const PlanTemplate& plan, const std::vector<Candidate>& men, double switch_margin);

// Everybody gets somebody to shoot at, and as long as there are men enough every known enemy stays watched.
struct TargetView
{
    Handle who = kNoHandle;
    double threat = 0; // 0 to 1
};
struct ShooterView
{
    Handle who = kNoHandle;
    std::vector<double> chance; // of a hit on each target now, 0 when there is no line to it
    Handle current = kNoHandle;
    bool first = false; // he was told to shoot, so he comes before those who only could
};
struct TargetSettings
{
    double any = 0;        // what an enemy who is no threat at all is worth, a full threat is worth 1 more
    double keep = 0;       // advantage of the target he already has
    double extra = 0;      // what a further shooter on the same target is still worth
    double shooters = 1;   // share of the men that may shoot at 1 target
    double least_shooters = 1; // as many may in any case: the attack slots the game itself gives a squad for 1 enemy
};
// How many men may be on 1 target at the same time: a share of them, but not fewer than least.
std::size_t shooters_allowed(double share, std::size_t men, double least);
// kUnassigned for a man no target has room for: he covers and keeps his fire.
std::vector<std::size_t> assign_targets(const TargetSettings& set, const std::vector<TargetView>& targets,
                                        const std::vector<ShooterView>& men);

// S15. A direction somebody could come from.
struct Sector
{
    Vec3 point;
    double belief = 0; // how likely it is there, all together 1 or less
    bool rear = false;
};
struct Watcher
{
    Handle who = kNoHandle;
    Vec3 position;
    Vec3 facing;
    double busy = 0; // 0 to 1: moving, reloading or shooting
};
// The sector of each watcher. Every sector gets a man before one gets 2; the rear goes to the man least busy.
std::vector<std::size_t> cover_sectors(const std::vector<Sector>& sectors, const std::vector<Watcher>& men,
                                       double turn_weight);

// S09. Points in time and what has to lie between them. Point 0 is now.
struct TimeLink
{
    std::size_t from = 0;
    std::size_t to = 0;
    double least = 0; // seconds from `from` to `to`
    double most = kForbidden;
};
struct TimeWindows
{
    std::vector<double> earliest, latest; // of each point, seconds from now
    bool holds = false;                   // false: the links contradict each other
};
TimeWindows solve_times(std::size_t points, const std::vector<TimeLink>& links);

// An element that has to be at its place together with others. A grenade is 1 too: its way is the time to the burst.
struct Mover
{
    double travel = 0; // seconds
    double lead = 0;   // seconds before (below 0) or after the common moment it has to be there
};
struct Schedule
{
    std::vector<double> start; // seconds from now, for each mover
    double meet = 0;           // seconds from now until the common moment
    std::vector<double> slack; // how much later each may start and still be there within the window
};
Schedule time_arrival(const std::vector<Mover>& movers, double window);

// S23. A few steps of the fight played out with averages, so the leader sees where a plan leads. Each call to
// step() does a little and tells when it is finished, so it fits into spare time.
struct LookaheadSettings
{
    double seconds = 0;  // how far ahead
    double tick = 0;     // length of 1 step
    double runs = 0;     // how often it is played
    double weight = 0;   // how much the result moves a plan's utility
    double luck = 0;     // 0 to 1, how far a single exchange of fire can go either way from the average
    double loss_rate = 0; // men lost per second and enemy strength in the open while no weapon's figures are known
    double cover_factor = 0; // of that while in cover
    double down_factor = 0;  // of that while the enemy is held down
};
// The ground the fight is played out on: the regions around the squad and the ways between them, who can see from
// where to where, where the enemy may be, and what the weapons do over a distance.
struct PlayedWay
{
    std::size_t to = 0;
    double seconds = 0;
};
struct PlayedRegion
{
    Vec3 centre;
    std::vector<PlayedWay> ways;
    double enemy = 0;         // share of the belief that is here, all together 1
    std::vector<double> seen; // by region, 0 to 1: how well somebody there is seen and hit from here
};
struct PlayedGround
{
    std::vector<PlayedRegion> regions;
    std::size_t start = 0; // where the squad is
    Curve own_rate;        // share of an enemy 1 man takes down per second in the open, by distance
    Curve enemy_rate;      // the same the other way round
    bool known() const;
};
struct PlayedPlan
{
    const PlanTemplate* plan = nullptr;
    double men = 0;
    double enemy = 0;     // believed strength
    double fire_share = 0; // men who shoot
    double worth = 0;     // out: own strength kept minus enemy strength kept, -1 to 1
};
// The way those who move take, region by region from the start on: straight at the enemy, or in the dark around him.
// `open_cost` is how many times longer a way feels while the enemy sees it.
std::vector<std::size_t> played_way(const PlayedGround& ground, bool hidden, bool away, double open_cost);
class Lookahead
{
  public:
    void begin(const LookaheadSettings& set, std::vector<PlayedPlan> plans, PlayedGround ground = {});
    // True when all is played.
    bool step(Random& dice);
    const std::vector<PlayedPlan>& results() const;

  private:
    // What 1 person of a side loses per second at `at`, when the other side is spread as believed or stands at `at`.
    double taken_at(std::size_t at) const;
    double dealt_from(std::size_t at) const;
    void look_at_plan();

    LookaheadSettings set_;
    std::vector<PlayedPlan> plans_;
    PlayedGround ground_;
    std::vector<std::size_t> way_; // of the plan that is played now
    std::vector<double> reached_;  // seconds until each region of the way
    std::size_t at_ = 0;
    double run_ = 0;
    double sum_ = 0;
};
void read_lookahead_settings(const Json& root, LookaheadSettings& out, Problems& problems);
void read_target_settings(const Json& root, TargetSettings& out, Problems& problems);
} // namespace npci
