// Service "actuation": the hands of the plugin. It moves an NPC on a leg, shapes and holds its fire, keeps friends
// out of its line of fire, plays full-body clips and reads its body and weapon. It decides nothing about tactics.
// Every call takes an entity handle and answers false, or a default, when the NPC is gone, is not managed or the
// game build lacks what the call needs; the missing part is logged once at load.
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "../../../foundation/ai_spatial/trajectory.hpp"
#include "../kernel/types.hpp"
#include "../repertoire/clip_facts.hpp"
#include "mechanics.hpp"

namespace npci
{
// How he carries himself on a leg.
enum class LegFace : std::uint8_t
{
    automatic, // he faces his enemy and fires on the way while the enemy is within his weapon's reach
    enemy,     // asked for: the same out to the wider reach of actuation.json "fighting_leg"
    path       // never: he runs
};

struct LegRequest
{
    Vec3 point;
    float arrive_radius = 0; // 0: the NPC's own goal radius
    // Within this distance of the point the NPC may stop for an enemy. 0: the NPC's own value.
    float fight_radius = 0;
    // True: the running schedule is dropped so the leg starts in this decision. False: it starts at the next choice.
    bool urgent = false;
    LegFace face = LegFace::automatic;
};

// His last damage as the game's scripts reported it.
struct HitFacts
{
    Handle attacker = kNoHandle;
    int group = 0; // the game's hit group number
    int kind = 0;  // the game's damage type bits
    double damage = 0;
    double at = 0; // game time
};

// A ride along a zipline or down a rope.
struct RideRequest
{
    Handle line = kNoHandle;
    Vec3 on;  // where he takes the line
    Vec3 off; // where he leaves it
    bool fire = false; // he may fire on the way when his model can
    bool rope = false; // it hangs down from an edge: he takes hold of it where he stands
};

enum class LegState
{
    none,
    waiting, // ordered, the NPC has not started to move
    moving,
    arrived,
    failed
};

enum class Stance
{
    standing,
    crouched
};

// What a full-body clip is wanted for. Which clip that is comes from the capability table of the NPC's own model.
enum class ClipUse
{
    lowered, // weapon down, same stance and movement as now
    salute,
    guard_post,
    relaxed_walk
};

struct DroppedWeapon
{
    bool known = false; // where it lies
    bool gone = false;  // somebody took it
    Vec3 at;
};

// What he does at a corner he fights from. The game runs all of it, with a clip for each step, side and stance.
enum class CornerStep
{
    none,
    inside, // stands behind it
    looks,  // peeks round it
    out,    // steps out
    throws, // a grenade, from behind it or on his way out
    shoots, // is out
    back    // steps back
};

struct BodyFacts
{
    Vec3 origin;
    Vec3 eye;
    Vec3 aim;            // direction the weapon points, zero when unknown
    Vec3 velocity;
    Stance stance = Stance::standing;
    int team = 0;
    int health = 0;
    int max_health = 0;
    int state = 0; // the game's NPC state, values are in the bindings under "state."
    Handle enemy = kNoHandle;
    bool alive = false;
    bool moving = false;
    bool traversing = false; // jumping or climbing: nothing interrupts it
    bool scripted = false;   // a script animation owns the body
    bool throwing = false;   // the game's grenade schedule runs, whoever ordered it
    CornerStep corner = CornerStep::none;
    float cycle = 0;         // how far his clip is, 0 to 1
};

// He is between 2 places a corner hides him at: whatever cuts it short leaves him in the open.
inline bool steps_out(CornerStep step)
{
    return step != CornerStep::none && step != CornerStep::inside;
}
// He shoots from there or is about to.
inline bool is_out(CornerStep step)
{
    return step == CornerStep::out || step == CornerStep::throws || step == CornerStep::shoots;
}

// The weapon's own data as the game parsed it, mods included.
struct WeaponFacts
{
    int clip = 0;
    int clip_size = 0;
    int burst_min = 0;
    int burst_max = 0;
    double rest_min = 0; // seconds, below 0: the weapon sets none
    double rest_max = 0;
    double shots_per_second = 0;
    double spread_low = 0;  // degrees at the lowest aiming precision
    double spread_high = 0; // degrees at the highest
    double damage_near = 0;
    double damage_far = 0;
    double heavy_near = 0; // the same against heavy armor: a Titan, a Reaper
    double heavy_far = 0;
    double near_distance = 0;
    double far_distance = 0;
    double range = 0;
    double engage_min = 0;
    double engage_max = 0;
    double projectile_speed = 0; // above 1 for a projectile, 0 or 1 for an instant hit
    bool suppresses = false;     // may fire at a place where it cannot see the enemy
};

struct LaneState
{
    bool blocked = false;    // a friend is in the line of fire now or will be within the look-ahead time
    bool lowered = false;    // the weapon is held low for him
    Handle friend_in_lane = kNoHandle;
    double since = 0;
    bool stays = false; // for longer than the look-ahead time: nobody who only runs through
};

// The distances at which this weapon does relatively best against another one.
struct RangeBand
{
    double low = 0;
    double high = 0;
    double best = 0;
};

// Where he shoots instead of at the middle of his enemy.
struct AimPlace
{
    Vec3 point;
    float radius = 0; // above 0: every shot goes to another place of this circle, for fire at a region
    double until = 0; // game time, then his enemy counts again
};

// What the squad's difficulty, his morale and his enemy's awareness make of his fire.
struct FireSkill
{
    double reaction_scale = 1;
    double reaction_floor_s = 0;
    double accuracy_scale = 1; // 2: half the aim error
    double miss_add = 0;       // chance that a shot is turned into a near miss
    double first_shots_s = 0;  // after his reaction, more near misses
    double unseen_grace_s = 0; // the same for an enemy who does not know of him, from the first shot on
    bool unaware = false;      // his enemy does not know of him
    // The most aimed fire may take from 1 target, as a share of its full health, within the window. All soldiers
    // count together. What is more becomes near misses. 0 in one of them: no limit.
    double damage_share = 0;
    double damage_window_s = 0;
};

// Expected effect of a weapon on somebody upright in the open.
struct WeaponEffect
{
    double hit = 0;               // chance of 1 shot
    double damage_per_second = 0; // misses, bursts and rests included
};

class Actuation
{
  public:
    // Whether the NPC can be steered and shaped: it has the game's assault behavior and a weapon with NPC fire data.
    virtual bool manages(Handle npc) const = 0;
    // He fights by the behavior file of his type alone: nobody plans for him, steers him or corrects him.
    virtual bool own_behavior(Handle) const
    {
        return false;
    }
    // The game's AI settings call his type a machine.
    virtual bool mechanical(Handle) const
    {
        return false;
    }
    // What of a living body he does not have: all of "mechanical_lacks" for a machine, nothing for anybody else.
    virtual Mechanics lacks(Handle) const
    {
        return {};
    }
    // Whether the plugin may pick him clips that were animated for soldiers. If not, `what` is left out and told in the
    // log once for his model: whoever has no clip of his own for it does without.
    virtual bool soldiers_clips(Handle, std::string_view) const
    {
        return true;
    }
    // A soldier like the others, but nobody gave him a weapon. Not one who dropped his or gave himself up.
    virtual bool unarmed(Handle) const
    {
        return false;
    }
    // Why the last call answered false.
    virtual const std::string& why() const = 0;

    // Movement. A new leg replaces the old one.
    virtual bool move_to(Handle npc, const LegRequest& leg) = 0;
    virtual bool stop_leg(Handle npc) = 0;
    virtual LegState leg(Handle npc) const = 0;

    // Decisions.
    virtual bool reselect(Handle npc) = 0;
    // The NPC's next choice becomes this schedule ("TAKE_COVER_FROM_ENEMY"). It is used 1 time.
    virtual bool choose_schedule(Handle npc, std::string_view schedule) = 0;
    // Seen by the NPC at its next schedule check ("REACT_FRIENDLY_PLAYER").
    virtual bool raise_condition(Handle npc, std::string_view condition) = 0;
    virtual bool think_at(Handle npc, double time) = 0;

    // Fire, 3 layers: a pause that keeps the schedule, a stop for each single bullet, and an ordered cease fire.
    virtual bool hold_fire_until(Handle npc, double time) = 0;
    virtual bool stop_bullets_until(Handle npc, double time) = 0;
    virtual bool cease_fire(Handle npc, bool on) = 0;
    // A rate of fire from fire.json ("opening", "sustained", "aimed", "hold"). Empty: the weapon's own values.
    // Bursts longer than the weapon's own are only used while the lane test and the lowering run for this NPC.
    virtual bool set_rate_of_fire(Handle npc, std::string_view rate) = 0;
    virtual std::string_view rate_of_fire(Handle npc) const = 0;
    virtual LaneState lane(Handle npc) const = 0;
    // Whether a friend would be in his line of fire if he stood at `feet`. False without an enemy to shoot at.
    virtual bool friend_in_lane(Handle npc, const Vec3& feet) const = 0;
    // On: his planner looks for a place with a free line of fire. Off: the game does, as it does for its own soldiers.
    virtual void set_finds_lane(Handle npc, bool on) = 0;
    // 0 calm to 1 fully suppressed. Makes the aim worse.
    virtual void set_stress(Handle npc, double stress) = 0;
    // Whether a friend's line of fire crosses the way from `from` to `to`. `shooter` may be null.
    virtual bool crosses_fire(Handle mover, const Vec3& from, const Vec3& to, Handle* shooter) const = 0;

    // Clips. False when the model has no clip measured for that use, then only native behavior is left.
    virtual bool has_clip(Handle npc, ClipUse use) const = 0;
    virtual bool play(Handle npc, ClipUse use, double seconds) = 0;
    // `action` in these: what for, a name of "priorities" in actuation.json. A clip that runs only makes way for what
    // is important enough. False when it stays: the clip somebody had begun is over then.
    virtual bool clear_clip(Handle npc, std::string_view action = kPlainAction) = 0;
    // Whether a hit may move his whole body: nothing has it, or a clip that makes way for one.
    virtual bool may_react(Handle npc) const = 0;
    // The clip he plays now shows a hit, for so long. How long it still lasts, below 0 when he plays none.
    virtual double react(Handle npc, double seconds) = 0;
    // Full-body actions. Each one names in the log why it was refused.
    // Weapon down until it is told to come up again. Bullets stop at once, a friend in the lane keeps it down longer.
    virtual bool lower_weapon(Handle npc, bool on) = 0;
    // Only a relaxed soldier whose kind of NPC gives hand signals in the game's own data.
    virtual bool salute(Handle npc, Handle player) = 0;
    // Stands guard with the clip measured for it until told otherwise or until the first suspicion.
    virtual bool guard_post(Handle npc, bool on) = 0;
    // Takes his own hand signal or other clip of this module off him, for something that needs the whole body. False
    // while he throws, climbs or plays a clip of somebody else's.
    virtual bool free_body(Handle npc, std::string_view action = kPlainAction) = 0;
    // True: he is told to. The event actuation.thrown comes when it leaves his hand, actuation.throw_failed when it
    // never does, 1 of the 2 for certain.
    // The game's own throw. Null `at`: at the enemy. Needs an enemy and a grenade weapon. `weapon`: this 1 throw is
    // made with that weapon entity and to a place, after it he has his own again.
    virtual bool throw_grenade(Handle npc, const Vec3* at, Handle weapon = kNoHandle) = 0;
    // The game's own melee schedule against `target`, or against the enemy he has when it is kNoHandle.
    virtual bool melee(Handle npc, Handle target) = 0;

    // Head and eyes to a place for that long, null ends it. `turn`: the body too, when he stands and has no enemy.
    virtual bool look_at(Handle npc, const Vec3* at, double seconds, bool turn) = 0;
    // Makes this 1 his enemy in the game. True also when he already is.
    virtual bool choose_enemy(Handle npc, Handle target) = 0;
    // Null: at his enemy again, at the part of him that can be hit.
    virtual bool aim_at(Handle npc, const AimPlace* place) = 0;
    virtual void set_skill(Handle npc, const FireSkill& skill) = 0;

    virtual bool body(Handle who, BodyFacts& out) const = 0;
    virtual bool weapon(Handle npc, WeaponFacts& out) const = 0;
    // Against the weapon his squad saw `enemy` hold last, or by his own weapon's range alone when nobody saw 1.
    virtual bool best_range(Handle npc, Handle enemy, RangeBand& out) const = 0;
    // A weapon by the game's name for it. False when this level has not loaded its data.
    virtual bool weapon_named(std::string_view name, WeaponFacts& out) const = 0;
    // Expected damage per second against somebody in the open, with that much aim error in degrees.
    virtual double damage_rate(const WeaponFacts& weapon, double distance, double error_degrees) const = 0;
    // His own weapon with his present aim. False without fire data. The armor of `victim` counts, when 1 is named.
    virtual bool weapon_effect(Handle npc, double distance, WeaponEffect& out, Handle victim = kNoHandle) const = 0;
    // The game counts the damage weapons have for heavy armor against him: a Titan, a Reaper.
    virtual bool heavy_armor(Handle) const
    {
        return false;
    }
    // What the enemy's weapon does to him, as his squad saw it last. False while nobody saw it.
    virtual bool enemy_effect(Handle npc, Handle enemy, double distance, WeaponEffect& out) const = 0;
    // The throw as throw_grenade makes it, with his own grenade and room for everybody on his side. out.found false
    // with out.reason when it is not safe. False when it cannot be worked out here.
    virtual bool plan_throw(Handle npc, const Vec3& at, spatial::Throw& out) const = 0;

    // The calls below answer false where this game build, the loaded scripts or his model lack what they need.

    // He backs away or strafes with his weapon up now.
    virtual bool fighting_leg(Handle) const
    {
        return false;
    }
    // A weapon by the game's name into his hands. False: this level has not loaded it, he keeps his own.
    virtual bool give_weapon(Handle, std::string_view, std::string&)
    {
        return false;
    }
    // The model `to` for somebody whose own has `from` in its name. False: it has not, or this level has not loaded `to`,
    // and he stays as he is. Not in the middle of a decision, and not while a scripted animation plays: it would end.
    virtual bool wear_model(Handle, std::string_view /*from*/, const std::string& /*to*/, std::string&)
    {
        return false;
    }
    // The name of his model, and another one for anybody, also for who is not managed. The same limits as above.
    virtual std::string model_of(Handle) const
    {
        return {};
    }
    // The model of a type of NPC, by the name of its AI settings. Empty: the game has no such type.
    virtual std::string model_of_type(const std::string&) const
    {
        return {};
    }
    // Refused for a model that does not fit him. `own`: it is the one he came with, which nobody has to check.
    virtual bool give_model(Handle, const std::string&, bool /*own*/ = false)
    {
        return false;
    }
    // The model has what his present one is used for: the bones and groups of its hit boxes and the actions of its clips.
    // False: it has not, and why() says what is missing. True for one the level has not loaded, give_model refuses it.
    virtual bool fits(Handle, const std::string&) const
    {
        return true;
    }
    // His model has a clip for the activity, with his stance and weapon as the game would pick it.
    virtual bool has_activity(Handle, std::string_view) const
    {
        return false;
    }
    virtual bool has_sequence(Handle, std::string_view) const
    {
        return false;
    }
    // The number of a clip in his model, the same for the server and every player. Below 0: it has none of that name.
    virtual int clip_number(Handle, std::string_view) const
    {
        return -1;
    }
    // Seconds of a clip of his model, 0 when the model has none of that name.
    virtual double sequence_seconds(Handle, std::string_view) const
    {
        return 0;
    }
    // Full body, over everything else, to its end; one that loops plays 1 pass, or goes on until
    // clear_clip or his next clip when it `holds`: whoever asks for that ends it. `yaw` may be null. A clip
    // that began while he was relaxed ends with the first suspicion. False while he cannot be interrupted.
    virtual bool play_sequence(Handle, std::string_view, const double*, bool /*holds*/ = false,
                               std::string_view /*action*/ = kPlainAction)
    {
        return false;
    }
    // The clip the game picks for the activity, played the same way. `seconds` receives its length.
    virtual bool play_activity(Handle, std::string_view, double&, std::string_view /*action*/ = kPlainAction)
    {
        return false;
    }
    // Which step of a corner a schedule of the game is, by its number.
    virtual CornerStep corner_step(int /*schedule*/) const
    {
        return CornerStep::none;
    }
    // He does this step instead of the one the game chose just now. The number of its schedule, below 0: there is none.
    virtual int corner_instead(Handle, CornerStep)
    {
        return -1;
    }
    // The game's own two-man melee against NPCs, for his kind of NPC when the game has clips for the pair.
    virtual bool allow_synced_melee(Handle, bool)
    {
        return false;
    }
    virtual bool last_hit(Handle, HitFacts&) const
    {
        return false;
    }
    // Surrendered: the weapon leaves his hands, he does not shoot, throw or strike, the game's AI of every side
    // stops choosing him as an enemy and he chooses none. Off gives it back, the weapon when the game still has
    // it.
    virtual bool stand_down(Handle, bool, std::string&)
    {
        return false;
    }
    virtual bool stood_down(Handle) const
    {
        return false;
    }
    // He follows a player with the game's own behavior, a script leads him, or he is on his way to a place a script
    // or the game sent him to: where he goes is not up to his squad.
    virtual bool led(Handle) const
    {
        return false;
    }
    // He is on his way to a place a script or the game sent him to with the game's own order, AssaultPoint. Such an
    // order comes before every plan from here until he is there.
    virtual bool ordered(Handle) const
    {
        return false;
    }
    // False: he stays where he is.
    virtual bool ride(Handle, const RideRequest&, std::string&)
    {
        return false;
    }
    virtual bool riding(Handle) const
    {
        return false;
    }

    // Gives him health back, never above his top health. False when he has it all.
    virtual bool heal(Handle, double)
    {
        return false;
    }
    // A hit that would kill him leaves him lying instead, out of the fight and with his last health point: he is
    // downed, "soldier.downed". Switched off for a downed man it lets him die, "soldier.bled_out".
    virtual bool set_downable(Handle, bool)
    {
        return false;
    }
    // His weapon falls to the ground, "soldier.weapon_dropped". He takes it up again, "soldier.weapon_taken_up",
    // unless somebody else has.
    virtual bool drop_weapon(Handle, std::string&)
    {
        return false;
    }
    virtual bool take_up_weapon(Handle, std::string&)
    {
        return false;
    }
    // False while he holds one.
    virtual bool weapon_dropped(Handle, DroppedWeapon&) const
    {
        return false;
    }
    // Out of the fight with the health he has, downed as well. For a model that can lie there.
    virtual bool disable(Handle, std::string&)
    {
        return false;
    }
    virtual bool disabled(Handle) const
    {
        return false;
    }
    // Downed, and a clip has brought him to the ground since.
    virtual bool lies(Handle) const
    {
        return false;
    }
    // A downed man is back in the fight with at least this share of his health, "soldier.recovered".
    virtual bool get_up(Handle, double)
    {
        return false;
    }
    virtual bool downed(Handle) const
    {
        return false;
    }
    // The next hit that would kill him lets him play this clip to its end, or to the event in it that kills, and he
    // dies then. Empty: he dies at once, as the game has it.
    virtual bool set_dying(Handle, std::string_view)
    {
        return false;
    }
    // An enemy player can hack it the way the game does it. Only for the kinds of NPC the game has a hack for.
    virtual bool set_hackable(Handle, bool)
    {
        return false;
    }
    // What his model says about 1 of its clips.
    virtual bool clip_facts(Handle, std::string_view, ClipFacts&) const
    {
        return false;
    }
    // Several soldiers and bodies in 1 act, all from the same origin and in the same tick, or nobody. No part goes on
    // to an event that would kill who plays it.
    virtual bool play_scene(const std::vector<ClipPart>&, const Vec3&, double, std::string&)
    {
        return false;
    }

  protected:
    ~Actuation() = default;
};
} // namespace npci
