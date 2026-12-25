// What the words of the plan library mean in the world: which kind of place "forward" is, what kind of member plan
// "suppress" becomes, and how the game is watched for the squad. The part "glue" of npc-tactics.json. Engine-free.
#pragma once

#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "coordinator_core.hpp"
#include "deploy_core.hpp"

namespace npci
{
struct PlaceRow
{
    std::string find;     // which question is put to the world
    double toward = 0;    // where to look: the share of the way to the threat, below 0 away from it
    double side = 0;      // 1 the left flank, -1 the right one, 0 either
    double angle = 0;     // degrees to both sides of the flank's middle
    double radius = 0;
    double closest = 0;   // wanted distance to the threat
    double farthest = 0;  // 0: any
    double spacing = 0;   // room between 2 men
    double seconds = 0;   // the longest way there
    double caution = 0;   // 0 straight there, 2 never in the open when it can be helped
    // What a second on a zipline costs on the way there: 1 as much as on foot, more to avoid lines, less to like them,
    // 0: he takes none.
    double rides = 0;
    bool must_fire = false;
    // Above 0: a spot with a ceiling at most this high over its floor comes first, so in a building.
    double roof = 0;
    // Which part of the front between the 2 sides it is about, empty for none. "strong": where the squad's own side is
    // strongest, "thin": where it is weakest, "gap": where the enemy behind it is weakest.
    std::string front;
    // For find "clip": kinds of "clip_places" of world.json, and the verb for what he does at such a place.
    std::map<std::string, std::string, std::less<>> clips;
    // Habit of the enemy to the side it speaks for, 1 the left flank, -1 the right one. Only when `side` is free.
    std::map<std::string, double, std::less<>> habit_side;
};

// 1 stretch of the front: where the squad's side is stronger, next to where the enemy is.
struct FrontSpot
{
    Vec3 ours, theirs;
    double own = 0, enemy = 0; // strength at `ours`
    double enemy_beyond = 0;   // and at `theirs`
};

struct VerbRow
{
    std::string kind; // the plan of the member planner
    std::string does; // what the body does besides, empty for nothing
};

// A stage a map or script asks for: a plan of the library, or an order to everybody. Neither: the squad is free again.
struct StageRow
{
    std::string plan;
    std::string verb;
    std::string place;
};

struct SquadGlueSettings
{
    double armored = 0; // seconds a squad's fire needs for an enemy who counts as armored
    double look = 0, relaxed_look = 0;  // seconds between 2 looks at a squad
    double world = 0;                   // seconds between 2 looks at the ground around it
    double loss_carry = 0;              // of a squad that joins
    double ground_radius = 0;           // the ground a squad thinks about
    double high_ground = 0;             // this much higher counts in full
    double flank_angle = 0;             // half width in which a way round is looked for
    double hurt_by = 0, dealt_by = 0;   // seconds in which a wound and a shot belong together
    double near_miss_radius = 0;
    double engine_check = 0;            // seconds between 2 checks of the engine's squads
    double witness_radius = 0;          // a mate this close hears him fall
    double partial_sight = 0;           // how well somebody is seen over ground that shows a part of him
    double rate_samples = 0;            // distances at which the weapons are asked what they do
    double map_work = 0;                // seconds an NPC that walks on the map's behalf stays with that
    std::string near_miss_stimulus;     // the noise of a round that hits close by
    std::map<std::string, PlaceRow, std::less<>> places;
    std::map<std::string, VerbRow, std::less<>> verbs;
    std::map<std::string, StageRow, std::less<>> stages;
    std::vector<DeployRow> deploys;
    std::vector<std::string> traits_keys, aggression_keys, difficulty_keys, patrol_keys; // on the NPC, the first counts

    std::map<std::string, std::string, std::less<>> kinds() const;
};

// `squad` is the rest of the same file: every place and verb its plans use needs a row here.
bool read_squad_glue(std::string_view text, const SquadSettings& squad, SquadGlueSettings& out, Problems& problems);

// Yaw in degrees of the way from 1 point to another.
double yaw_between(const Vec3& from, const Vec3& to);
// Where to look for the place.
Vec3 search_centre(const PlaceRow& row, const Vec3& from, const Vec3* threat);
// The middle of the flank as seen from the threat. A free choice of side alternates with `turn`.
double flank_yaw(const PlaceRow& row, const Vec3& squad, const Vec3& threat, int turn);
// Which side the habits of an enemy speak for: above 0 the left one, below 0 the right one, 0 neither.
double flank_lean(const PlaceRow& row, const Facts& habits);
// The turn for flank_yaw. Without a lean each element takes its own side, with one all begin with that side.
int flank_turn(double lean, int element, int variant);
// "gap": how weak the enemy is where the front is best crossed. "lin": how well its weakest stretch holds. Both 0 to 1,
// neither when there is no front.
void front_facts(const std::vector<FrontSpot>& front, Facts& out);
// The stretches of the front, the one `row.front` asks for first.
std::vector<std::size_t> rank_front(const std::vector<FrontSpot>& front, std::string_view which);
// The order of things by what they cost, equal ones as they were.
std::size_t nth_that(std::size_t count, std::size_t nth, const std::function<bool(std::size_t)>& holds);
std::vector<std::size_t> cheapest_first(const std::vector<double>& cost);
// Turns the arc a flank is looked for in to where the threat watches nobody. False when the 2 have nothing in common.
bool narrow_flank(double& yaw, double& half, double blind_yaw, double blind_half);
// How differently 2 ways come in on a threat, 0 the same way, 1 a right angle or more.
double angle_share(const Vec3& threat, const Vec3& one, const Vec3& other);

// A place that is no cover spot, as text for the table of reservations, and back.
std::string point_resource(const Vec3& where);
bool resource_point(std::string_view resource, Vec3& out);
// The number of a cover spot in its resource text. False when it is something else.
bool resource_cover(std::string_view resource, unsigned long long& out);
} // namespace npci
