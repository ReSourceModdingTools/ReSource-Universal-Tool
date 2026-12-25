// What a soldier does with his body beyond going somewhere: dodges, rolls, staggers, trips, cowers, gives himself up,
// and the way he uses an opponent who is easy to hurt. Every move is a row of member.json. A row whose activity or
// clip his model lacks is skipped. Engine-free.
#pragma once

#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../data/settings_json.hpp"
#include "../kernel/types.hpp"

namespace npci
{
// Points [trait, value] in rising order of the trait. Between 2 of them it is a line, beyond the ends it stays.
using Curve = std::vector<std::pair<double, double>>;
double curve_at(const Curve& curve, double x);

enum class ClipKind
{
    sequence, // by its name
    activity,
    use // a use of the repertoire, which picks a clip of his model that fits
};

// An animation of the whole body.
struct MoveClip
{
    ClipKind kind = ClipKind::sequence;
    std::string name;
    double at_s = 0;    // of the clip: when the weapon leaves his hands. Only "surrender" uses it
    double until_s = 0; // it has to end there, 0: it plays to its end
    bool holds = false; // a loop goes on until his next clip, the planner ends it when none follows
    std::string action = "move"; // of "priorities" in actuation.json: what may take its place
};

enum class Wanted
{
    any,
    yes,
    no
};

// 1 row of "dodges".
struct DodgeRow
{
    std::string schedule;             // of the game
    std::string activity;             // his model has to have it
    std::vector<double> moves;        // degrees left of where he faces he may end up at, 1 for each way it can go
    std::vector<std::string> against; // kinds of threat, empty for every kind
    double least = 0, most = 0;       // distance to the threat, most 0: any
    double angle_low = 0, angle_high = 0; // degrees between a way it goes and the threat
    double chance = 0;
};

// 1 row of "strides": a clip that carries him over a part of a leg, such as a roll into cover or a run with a turn at
// its start. Judged once on each leg.
struct StrideRow
{
    std::vector<MoveClip> clips;        // the first one his model has is played
    std::vector<std::string> goals; // why he goes, empty: any reason
    double least = 0, most = 0;     // distance to the end of the leg, most 0: any
    double travel = 0;              // degrees left of his heading at its start that the clips move him
    double turn = 0;                // most degrees he may have to turn at once to play them
    double angle = 0;               // without a clip: a dodge at most this far off the way, 0: none
    Wanted first = Wanted::any;     // he has just set out
    Wanted to_cover = Wanted::any;  // the leg ends in his cover
    Wanted shot_at = Wanted::any;
    Wanted watched = Wanted::any; // a threat could shoot at him now
    Wanted flees = Wanted::any;   // broken, he does not fight back
    double chance = 0;
};

// 1 row of "acts": an order he carries out at its very place, with these clips one after the other. Without clips he
// only goes there.
struct ActRow
{
    std::string order;
    double within = 0;                       // units from the place
    double seconds = 0;                      // the loop goes on this long
    std::vector<MoveClip> begin, loop, end, cut; // cut: something interrupted him
};

enum class Side
{
    any,
    left,
    right
};

// 1 row of "cover_flinches": a near miss at the corner he shoots from.
struct CoverFlinchRow
{
    Side side = Side::any; // of the corner, as he looks at the threat
    std::vector<MoveClip> clips;
    double chance = 0;
    double again_s = 0;
};

bool agrees(Wanted wanted, bool is);

enum class FlinchCause
{
    near_miss,
    hit,
    burning
};

// 1 row of "flinches": he was hit or shot at or burns, wherever he is.
struct FlinchRow
{
    FlinchCause cause = FlinchCause::near_miss;
    std::vector<std::string> parts; // of a hit, empty: any
    double share = 0;               // least damage, against his full health
    Wanted moving = Wanted::any;
    Wanted crouched = Wanted::any;
    Wanted relaxed = Wanted::any;
    std::vector<MoveClip> clips;    // 1 of them, drawn
    bool layer = false;             // over whatever he does: his legs and his fire go on
    Curve chance;                   // over his trait "footing"
    double again_s = 0;
};

// 1 row of "dazed", for a strength from `from` on.
struct DazeRow
{
    double from = 0;
    double stress = 0;
    bool hold_fire = false;
    bool stops = false; // he goes nowhere while it lasts
    std::string schedule;
    std::string activity;    // his model has to have it for the schedule
    std::vector<MoveClip> clips; // tried when it has not
};

// 1 row of "wounds": a hit that makes him trip.
struct WoundRow
{
    std::vector<std::string> parts;
    double share = 0;                       // least damage, against his full health
    double speed_least = 0, speed_most = 0; // of his own, most 0: any
    Wanted crouched = Wanted::any;
    Curve chance;                           // over his trait "footing"
    Curve disables; // the same: he cannot stand any more and is out of the fight
    std::vector<MoveClip> clips;
    bool down = false; // nothing else is done until he is up again
    double limps_s = 0; // the leg troubles him this long
    double limp_stress = 0;
};

struct CowerRule
{
    std::string schedule;
    std::string activity;
    double again_s = 0; // chosen again after this long
    Curve chance;       // over his trait "panic_resistance"
};

enum class Ending
{
    alone,   // no opponent sees him
    friends, // a friend of another squad is near
    shot_at
};

// 1 row of "surrender" "ends".
struct EndRow
{
    Ending when = Ending::alone;
    double after_s = 0; // it has to hold this long
    Curve chance;       // over his trait "surrender", drawn once each time it holds
    bool rearms = false; // else he runs, unarmed
};

// 1 row of "disarms" "hits": such a hit makes him drop his weapon.
struct DropRow
{
    std::vector<std::string> parts; // empty: any
    double share = 0;               // least damage, against his full health
    Curve chance;                   // over his trait "footing"
};

struct DisarmRule
{
    std::vector<DropRow> hits;
    double reach = 0;            // units from where it lies he can take it up
    std::vector<MoveClip> clips; // at_s: when it is in his hands
    double retry_s = 0;          // no way to it: he tries again then
    double gives_up_s = 0;       // and after this long he is a man without a weapon
};

struct SurrenderRule
{
    std::string order; // of the squad
    std::vector<MoveClip> clips;
    std::vector<MoveClip> pose; // played again and again afterwards
    std::vector<EndRow> ends;
};

// 1 row of "rides" "who": he may take a zipline when all of it is so.
struct RiderRow
{
    std::vector<std::string> goals; // why he goes, empty: any reason
    Wanted exposed = Wanted::any;   // the line lies in view of a threat
    Wanted watched = Wanted::any;   // somebody could shoot at him now and nobody keeps them down
};

struct RideRule
{
    double gap_s = 0; // between 2 riders of 1 line
    double cost = 0;  // what a second on a line costs him in a search, against 1 on foot
    bool fire = false; // he fires on the way when his model can
    std::vector<RiderRow> who;
};

enum class Deed
{
    fire,     // comes up and shoots
    close,    // to the next cover toward the opponent
    flank,    // to cover on another side of him
    ordnance, // for the purpose of the row
    melee
};

// 1 row of "exploits".
struct ExploitRow
{
    std::vector<std::string> answers; // of the vulnerability, 1 in common is enough
    double strength = 0;              // least strength times confidence
    Wanted in_cover = Wanted::any;
    Wanted sees = Wanted::any;       // a line of fire to him
    double least = 0, most = 0;      // distance to the opponent, most 0: any
    double mobility = 0;             // least, of his outfit
    std::vector<std::string> morale; // empty: every state
    bool with_order = false;         // also while he has an order of his squad. Never when it moves him
    Deed deed = Deed::fire;
    std::string purpose; // of ordnance
    std::string rate;    // of fire
    double chance = 0;
};

struct MoveSettings
{
    std::vector<DodgeRow> dodges;
    double dodge_lands_s = 0; // ordnance that lands within this time is dodged
    std::vector<StrideRow> strides;
    std::vector<DazeRow> dazed;
    std::vector<WoundRow> wounds;
    std::map<std::string, std::string, std::less<>> leg_face; // by why he goes: "automatic", "enemy" or "path"
    CowerRule cower;
    SurrenderRule surrender;
    DisarmRule disarms;
    RideRule rides;
    std::vector<ActRow> acts;
    std::vector<CoverFlinchRow> cover_flinches;
    std::vector<FlinchRow> flinches;
    std::vector<ExploitRow> exploits;
    double exploit_least = 0; // below this strength times confidence nobody tries
    double flank_angle = 0;   // degrees, as the opponent sees it, that make another side
};

bool read_moves(const Json& document, MoveSettings& out, Problems& problems);

// What the type of soldier allows, and what the game counted. Without `known` nothing is dodged.
struct DodgeLimits
{
    bool known = false;
    bool blocked = false;
    double most = 0; // per period
    double period = 0;
    double gap = 0; // least time between 2
    int count = 0;
    double began = 0; // the period
    double last = 0;
};
bool may_dodge(const DodgeLimits& limits, double now);

struct Wound
{
    std::string part; // a row of "body_parts" in knowledge.json
    double share = 0;
};

// An opponent who is easy to hurt now, as the squad believes it.
struct Opening
{
    Handle who = kNoHandle;
    std::string kind;
    std::vector<std::string> answers;
    double worth = 0; // strength times confidence
    double until = 0;
    Vec3 at;
};

// His own situation, as far as "exploits" asks for it.
struct ExploitCase
{
    bool in_cover = false;
    bool sees = false;
    double away = 0;
    double mobility = -1; // below 0: nobody told
    std::string morale;
    bool has_order = false;
};

// A leg he is on, as far as "strides" asks for it.
struct StrideCase
{
    std::string_view goal;
    double away = 0;    // from its end
    double heading = 0; // to its end
    double facing = 0;
    bool first = false;
    bool to_cover = false;
    bool shot_at = false;
    bool watched = false;
    bool flees = false;
};

using HasActivity = std::function<bool(std::string_view)>;

// Degrees between 2 headings, 0 to 180.
double turn_between(double a, double b);
double heading(const Vec3& way);
// The first row that fits. `names` are those of the threat, empty ones do not count.
const DodgeRow* pick_dodge(const MoveSettings& settings, const std::vector<std::string_view>& names, double facing,
                           const Vec3& to_threat, const HasActivity& has_activity);
// The first dodge that goes there.
const DodgeRow* pick_dodge_toward(const MoveSettings& settings, double facing, double goal, double angle,
                                  const HasActivity& has_activity);
bool fits(const StrideRow& row, const StrideCase& his);
const ActRow* pick_act(const MoveSettings& settings, std::string_view order);
// Where the corner is as he looks at the threat. Both start at him.
Side side_of(const Vec3& to_threat, const Vec3& to_corner);
const DazeRow* pick_daze(const MoveSettings& settings, double strength);
const WoundRow* pick_wound(const MoveSettings& settings, const Wound& wound, double speed, bool crouched);
bool may_ride(const RideRule& rule, std::string_view goal, bool exposed, bool watched);
bool fits(const ExploitRow& row, const Opening& opening, const ExploitCase& his);
} // namespace npci
