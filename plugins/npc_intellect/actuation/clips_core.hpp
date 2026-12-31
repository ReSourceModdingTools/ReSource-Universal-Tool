// Which full-body clips the model of an NPC can play, and which of them fits. The table holds clips that were
// measured (length, where the muzzle points, height of hip and head, turn, speed). A clip counts for a model only
// when the loaded model has a sequence of that name and length, so a clip of another rig is never played.
// Also here: the turn at a patrol corner, the salute rule and the reader of the Shield Captain's record.
// Engine-free.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "../data/settings_json.hpp"
#include "../kernel/kernel.hpp"
#include "../kernel/types.hpp"
#include "mechanics.hpp"

namespace npci
{
struct Clip
{
    std::string rig; // where it was measured
    std::string name;
    std::vector<std::string> uses; // "lowered", "aimed", "salute", "guard_post", "relaxed_walk", "turn_stop", ...
    double seconds = 0;
    double muzzle_low = 0; // degrees, the lowest and the highest during the clip; down is below 0
    double muzzle_high = 0;
    double hip = 0; // units above the ground
    double head = 0;
    double speed = 0; // units per second
    double turn = 0;  // degrees, left is positive
    double forward = 0;
    double left = 0;
    bool crouched = false;
    bool loop = false;
    bool aims = false; // has a layer that points the weapon at the target

    bool has_use(std::string_view use) const;
};

struct ClipSettings
{
    double seconds_tolerance = 0;
    double lowered_below = 0;   // the muzzle has to stay below this for a clip to count as lowered
    double still_speed = 0;     // slower is standing
    double speed_weight = 0;    // units of pose difference that 1 unit per second of speed difference counts as
    // How far, as a share, the speed of a hand signal shown on the way may be off his own.
    double signal_speed_share = 0;
    double relaxed_low = 0;     // where the muzzle may point during a relaxed walk
    double relaxed_high = 0;
    double turn_least = 0;      // smaller corners are walked through
    double turn_tolerance = 0;  // between the route's turn and the clip's
    double corner_near = 0;     // the stop starts between these distances before the corner
    double corner_far_share = 0; // of the distance the stop clip itself covers
    double corner_height = 0;
    double turn_timeout = 0; // seconds added to a clip's length before the turn is given up
    std::vector<Clip> clips;
    // The hand signal shown for one that the model has no clip of at all.
    std::map<std::string, std::string, std::less<>> signals;
};

bool read_clip_settings(std::string_view text, ClipSettings& out, Problems& problems);

// 1 sequence the loaded model has.
struct ModelSequence
{
    std::string name; // as the game knows it, with folders
    int index = -1;
    double seconds = 0;
};

// "animseq\\ports\\x\\pete_core\\walk.rseq" gives "walk".
std::string_view plain_clip_name(std::string_view name);

// Finds the 1 sequence of a model somebody means by a name. A rig may name its sequences by a short label or by the
// path of their file, and the game itself only takes the whole of it. Offer every sequence in the model's order.
class SequenceSearch
{
  public:
    explicit SequenceSearch(std::string_view wanted);
    // True when no later sequence can fit better.
    bool offer(std::string_view name);
    // As the game knows it, empty when the model has none. The name itself comes before a file of that name in some
    // folder, and the first of equals before the others, as in the game's own search.
    const std::string& found() const
    {
        return found_;
    }

  private:
    std::string wanted_;
    bool has_folder_ = false;
    std::string found_;
};

struct ModelClip
{
    const Clip* clip = nullptr;
    std::string name; // as the game knows it
    int sequence = -1;
    double blend_s = 0; // into the place it is played around, 0: clip_blend_s
    bool passes = false; // walls, people and the ground do not stop him in it
};

struct ClipWish
{
    std::string_view use;
    bool crouched = false;
    double speed = 0;
};

// The capability table of 1 model. It points into the settings it was made from.
class ModelClips
{
  public:
    void build(const ClipSettings& settings, const std::vector<ModelSequence>& model);
    bool empty() const
    {
        return clips_.empty();
    }
    std::size_t size() const
    {
        return clips_.size();
    }
    // Names the model has, but with another length: another rig's clip. They are never played.
    const std::vector<std::string>& refused() const
    {
        return refused_;
    }
    bool can(std::string_view use) const;
    // Null when nothing fits. A lowered clip has the nearest pose to how the NPC stands or moves now.
    const ModelClip* choose(const ClipWish& wish, const ClipSettings& settings) const;
    // The clip whose measured turn is nearest to `degrees`. Null when none is within the tolerance.
    const ModelClip* choose_turn(std::string_view use, double degrees, const ClipSettings& settings) const;
    // Whether the sequence is one of the clips with this use.
    const ModelClip* by_sequence(int sequence) const;

  private:
    std::vector<ModelClip> clips_;
    std::vector<std::string> refused_;
};

// The stop, turn and restart at 1 patrol corner. The NPC keeps its route; this only says what to play and when.
class CornerTurn
{
  public:
    enum class Phase
    {
        walking,
        stopping,
        starting
    };
    struct Input
    {
        double now = 0;
        bool relaxed = false; // walks its route and suspects nothing
        bool playing = false; // the clip asked for last still runs
        Vec3 at;
        Vec3 corner;
        Vec3 next;
        Handle corner_id = kNoHandle;
        Handle next_id = kNoHandle;
        double heading = 0; // degrees
    };
    struct Output
    {
        const ModelClip* play = nullptr;
        double yaw = 0; // direction to start the clip in, so that it ends along the route
        bool stop = false; // end the clip now
    };
    Output step(const Input& input, const ModelClips& clips, const ClipSettings& settings);
    Phase phase() const
    {
        return phase_;
    }
    // The corner to walk to next while a turn runs and right after it. kNoHandle: the game's own choice.
    Handle outgoing() const
    {
        return outgoing_;
    }

  private:
    Phase phase_ = Phase::walking;
    Handle done_ = kNoHandle; // the corner of the last turn, so it is not turned at twice
    Handle outgoing_ = kNoHandle;
    double until_ = 0;
    double began_ = 0;
};

struct SaluteSettings
{
    double distance = 0;
    double facing_degrees = 0; // half angle in which the soldier has to see the player
    double chance = 0;
    double soldier_pause_s = 0;
    double squad_pause_s = 0;
    double notice_min_s = 0; // never 0
    double notice_max_s = 0;
};

struct SaluteFacts
{
    bool relaxed = false;
    bool threatened = false; // believes in any opponent, or was hurt
    bool signals = false;    // the game's own data lets this kind of NPC give hand signals
    bool has_clip = false;
    bool same_team = false;
    double distance = 0;
    double off_facing = 0; // degrees
};

bool may_salute(const SaluteFacts& facts, const SaluteSettings& settings);

// Remembers who was greeted when. A player is noticed first and saluted a moment later.
class SaluteMemory
{
  public:
    // True in the 1 step in which the soldier salutes. `squad` 0: alone.
    bool step(double now, Handle soldier, std::uint64_t squad, Handle player, bool may, Random& random,
              const SaluteSettings& settings);
    void forget(Handle soldier);
    void clear();
    // The earliest time of his next salute, and who he looks at now.
    double next(Handle soldier) const;
    Handle greeting(Handle soldier) const;
    void set_next(Handle soldier, double at);

  private:
    struct Row
    {
        Handle player = kNoHandle;
        double at = 0;
        bool decided = false; // this meeting is settled until the player leaves
        double next = 0;
    };
    std::map<Handle, Row> rows_;
    std::map<std::uint64_t, double> squads_;
};

// Who becomes a captain, and which values of captain.json he gets.
struct CaptainRule
{
    std::string row;    // of the squad's traits
    std::string health; // names of values
    std::string shield;
    std::string weapon;
    std::string ai_settings; // the game's own record of turn speed, facing and more
};

// Facing the enemy and firing while he moves. The game allows it within 1 distance per kind of NPC and never at a
// sprint; a fighting leg asks for it by the soldier's own weapon and keeps him at a run.
struct FightingLegSettings
{
    double range_share = 0; // of the furthest distance his weapon engages at: within it every leg is a fighting leg
    double asked_share = 0; // the same for a leg that asks for it
    std::string backward;   // an activity: only a model that has a clip for it can back away with the weapon up
    std::string run;        // an activity: what he moves with instead of a sprint
    std::vector<std::string> sprints; // activities the game ends facing and firing for
    bool turning_start = true; // with his side to the enemy he sets off with a start clip into the way
};

// A movement clip that goes 1 way only fits a body that points where the clip needs it. Until his body is there
// he moves with a clip of the same kind that blends over the way.
struct WayClipSettings
{
    struct Group
    {
        std::string blend;              // an activity: used while his body turns, when his model blends it over the way
        std::vector<std::string> clips; // activities whose clips go 1 way
    };
    bool on = false;
    std::vector<Group> groups;
};

// Jobs of script-bridge.json the hands give to the game's scripts. A job no loaded script can do is left out.
struct ScriptJobs
{
    std::string watch_hits;   // tells the plugin each hit a soldier takes, as the event `hit_event`
    std::string hit_event;
    std::string stand_down;   // number "on"
    std::string synced_melee; // number "on"
    std::string ride;         // subject: the line, position: where he leaves it
    std::string rappel;       // the same down a rope from an edge
    std::string ride_event;   // the script tells the end of a ride with it
    std::string hold_death;   // number "on": the hit that would kill him leaves him his last health point
    std::string death_event;  // the script tells that such a hit came, the subject is who did it
    std::string let_die;      // he dies of the hit that was kept from him
    std::string disable;      // he is taken out of the fight like that, the subject is who did it
    std::string drop_weapon;  // it falls to the ground, where anybody can take it
    std::string take_up_weapon; // he has it again
    std::string weapon_event; // where it lies, or the number "gone"
    std::string lead_event;   // number "on": a player leads him, the subject
    std::string get_up;       // and is back in it
    std::string hold_kill;    // number "on": an event of a clip that would kill him passes
    std::string hackable;     // number "on"
    std::string hit_rule;     // text "rule", number "index": 1 row of `hit_rules`
};

// Actions of the body that are equally important.
struct ActionRow
{
    std::vector<std::string> actions;
    bool keeps = false; // none of them takes the place of another
};

struct ActuationSettings
{
    std::vector<ActionRow> priorities; // the most important first
    // Yes or no settings of an NPC type. A type that has one of them off fights by its behavior file alone.
    std::vector<std::string> own_behavior_without;
    Mechanics mechanical_lacks;            // what a machine does not have of a living body
    SaluteSettings salute;
    FightingLegSettings fighting;
    WayClipSettings way_clips;
    ScriptJobs jobs;
    // A soldier can only be disabled while his model has 1 of these to lie there with.
    std::vector<std::string> disabled_clips;
    // Hits that tear apart or burn, and how a death is shown. The scripts judge them, each row is written as lines "name value value ...".
    std::vector<std::string> hit_rules;
    // Events of a clip that kill who plays it, by their name or their options.
    std::vector<std::string> deadly_events;
    // The one of them with which the game itself takes the body of whoever plays the clip.
    std::string body_event;
    // Parts of bone names. A clip that gives all these bones no weight leaves the body alone.
    std::vector<std::string> body_bones;
    // How the names of the activities begin that an NPC's body can do without.
    std::vector<std::string> spare_actions;
    CaptainRule captain;
    double leg_retry_s = 0;  // no movement for this long after the order: the fallback schedule is tried
    double leg_give_up_s = 0;
    double arrive_height = 0;
    double moving_speed = 0; // above it an NPC counts as moving
    double lane_step_s = 0;  // the lanes of all soldiers are tested this often, never less than each frame
    double lane_active_s = 0; // a soldier who fired within this time has a line of fire
    double clip_blend_s = 0; // into a clip that is played once
    double lie_wait_s = 0;   // so long an act that begins with the hit has time to come, else he dies
    bool alert_idle = true; // with an enemy he never stands at ease
    bool ended_clips_fade = true; // a clip that stands at its end fades into the next one as well
    double reaction_blend_s = 0; // what he did before is gone so soon from under a clip that shows a hit
    double reaction_skip_s = 0;  // such a clip begins so far in, past the moment before anything moves
    double way_step_s = 0;  // the way and the height of a clip are looked at this often
    double way_spare = 0;   // a clip that wants so much further than the world lets him is played all the same
    std::string height_point; // attachment of the models that tells how high he holds himself
    double upright_least = 0; // share of the height a clip begins with. One that goes lower lays him down
    std::vector<std::string> upright; // actions of "priorities" that never lay a standing man down
    std::string leg_fallback; // a schedule
    std::string leg_fallback_combat;
    std::string salute_condition;
    // A friend in his line of fire takes the 1st from him and gives him the 2nd, so the game has him move.
    std::string can_shoot_condition;
    std::string friend_in_way_condition;
    std::string grenade_schedule;
    std::string melee_schedule;
    std::string turn_schedule;     // turns him on the spot
    std::map<std::string, std::vector<std::string>, std::less<>> corner; // schedules by step, see kCornerSteps
    double turn_degrees = 0;       // the body turns to a watched place that is further off than this
    double turn_retry_s = 0;       // not more often than this
    double look_importance = 0;    // 0 to 1 against the game's own look targets
    double look_ramp_s = 0;        // the head's way in and out
    double part_every_s = 0;       // how often the part of the enemy that can be hit is looked for
    double ray_step = 0;           // units, how exactly the free length of the aim ray is measured
    bool long_bursts = false;
    bool aim_model = false;
    bool patrol_turns = false;
};

// The names of the steps of a corner in actuation.json, in the order of CornerStep from `inside` on.
inline constexpr const char* kCornerSteps[] = {"inside", "looks", "out", "throws", "shoots", "back"};

// Why an action may not take the place of the one that runs, empty when it may.
std::string outranked(const std::vector<ActionRow>& rows, std::string_view running, std::string_view action);
// Whether nothing but its own end, a fall or his death may end this action.
bool kept(const std::vector<ActionRow>& rows, std::string_view action);

bool read_actuation_settings(std::string_view text, ActuationSettings& out, Problems& problems);

// 1 number of the Shield Captain with where it was read.
struct CaptainValue
{
    double value = 0;
    std::string words; // for a value that is not a number
    std::string file;  // under the TF|2 scripts
    std::string key;
    std::string block; // the part of the file, empty for the whole
};

struct CaptainRecord
{
    std::map<std::string, CaptainValue, std::less<>> values;
    const CaptainValue* find(std::string_view name) const;
};

// Turned by the 3x3 part, then moved by the last column, as the game keeps a place.
struct Placement
{
    float row[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
};

// The game puts a clip that is played at a place so that the reference attachment of the clip comes there, not the
// body. `begins` is where the body begins when that place is the middle of the world. Gives the place to name so that
// the body itself begins at `body`, turned to `yaw`.
void reference_for(const Placement& begins, const Vec3& body, double yaw, Vec3& at, Vec3& angles);

// Refuses a value without its source.
bool read_captain_record(std::string_view text, CaptainRecord& out, Problems& problems);
} // namespace npci
