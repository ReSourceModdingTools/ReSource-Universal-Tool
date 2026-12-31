// The hands of every soldier, without the game: legs, fire, lowering, aim, clips, salutes and guard posts. It decides
// when something happens and asks EngineHands to do it, so the same rules run in the game and in the tests.
#pragma once

#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../kernel/registry.hpp"
#include "actuation_api.hpp"
#include "aim_core.hpp"
#include "clips_core.hpp"
#include "fire_core.hpp"

namespace npci
{
struct ShotState
{
    int shots_left = 0;
    double next_shot = 0;
    bool resting = false;
};

struct LegFacts
{
    bool has_goal = false;
    bool arrived = false;
    Vec3 point; // the goal as the game keeps it
};

// 1 of the game's kinds of NPC, as its AI settings name it.
struct AiType
{
    std::string name;
    std::string base; // the class of entity it is spawned as
    std::string title;
    std::string model;
    std::string weapon; // empty: it brings none
    bool loaded = false; // this level has its model
    bool mechanical = false;
    bool non_combat = false;
};

// What only the game can do. Every call answers false when this NPC or this game build cannot do it.
class EngineHands
{
  public:
    virtual bool manages(Handle npc) const = 0;
    // A line for the log of the game.
    virtual void report(const std::string&) const {}
    // The AI settings of his type call him a machine.
    virtual bool mechanical(Handle) const
    {
        return false;
    }
    // A yes or no of the AI settings of his type, by the name bindings.json has for it under ai_settings. False when
    // this build cannot read it.
    virtual bool type_flag(Handle, const std::string&, bool&) const
    {
        return false;
    }
    // His type carries weapons, whether or not he has one now.
    virtual bool bears_arms(Handle) const
    {
        return false;
    }
    virtual bool body(Handle who, BodyFacts& out) const = 0;
    virtual bool weapon(Handle npc, WeaponFacts& out) const = 0;

    virtual bool start_leg(Handle npc, const LegRequest& leg) = 0;
    virtual bool end_leg(Handle npc) = 0;
    // The leg is over, however it ended: what was changed in the game for it is put back.
    virtual void leg_over(Handle) {}
    virtual bool leg_facts(Handle npc, LegFacts& out) const = 0;

    // His model and this game build can back him away with the weapon up.
    virtual bool can_fight_moving(Handle) const
    {
        return false;
    }
    // To where he believes his enemy is, as the game keeps it for him.
    virtual bool enemy_distance(Handle, double&) const
    {
        return false;
    }
    // A sprint on his present path becomes a run. True when he runs after it.
    virtual bool keep_running(Handle)
    {
        return false;
    }

    // The number of a clip of his model by its name, below 0 when the model has none.
    virtual int clip_number(Handle, std::string_view) const
    {
        return -1;
    }
    // Seconds of a clip of his model by its name, 0 when the model has none.
    virtual double clip_seconds(Handle, std::string_view) const
    {
        return 0;
    }
    // Seconds before its end from which a clip that does not repeat gives way to the next one, as its model says.
    virtual double clip_gives_way(Handle, std::string_view) const
    {
        return 0;
    }
    // Can the game be kept from taking the body of a living man where his clip hands it over?
    virtual bool keeps_bodies() const
    {
        return false;
    }
    // A job of script-bridge.json for him. False when no loaded script does it or it answered no.
    virtual bool script_job(const std::string&, Handle, Handle, const Vec3*, double)
    {
        return false;
    }

    // The same for a job that needs more than that.
    virtual bool script_event(const std::string&, const Event&)
    {
        return false;
    }
    // His present health.
    virtual bool set_present_health(Handle, int)
    {
        return false;
    }

    virtual bool reselect(Handle npc) = 0;
    virtual bool knows_schedule(std::string_view name) const = 0;
    virtual bool knows_condition(std::string_view name) const = 0;
    // Only right after the game gathered the conditions, else they are cleared again.
    virtual bool raise(Handle npc, std::string_view condition) = 0;
    // The same, in place of `from`. False when he does not have that one.
    virtual bool swap_condition(Handle, std::string_view /*from*/, std::string_view /*to*/)
    {
        return false;
    }
    // The game does not end the clip that runs because of a heavy hit, whatever a script allowed it.
    virtual void keep_clip(Handle npc) = 0;
    virtual bool think_at(Handle npc, double time) = 0;

    virtual bool allow_shoot(Handle npc, bool on) = 0;
    virtual bool shots(Handle npc, ShotState& out) const = 0;
    virtual bool set_next_shot(Handle npc, double time) = 0;
    virtual bool continue_burst(Handle npc, int shots_left) = 0;
    // His burst is over and he rests until the next shot is due, as after any burst.
    virtual bool end_burst(Handle npc) = 0;

    virtual std::string model(Handle npc) const = 0;
    // Every sequence of the model of any animated entity, in the model's order, until `take` answers true. False when
    // it has no animations.
    virtual bool each_sequence(Handle entity, const std::function<bool(int index, const char* name)>& take) const = 0;
    // The sequences of his model whose plain names the settings list.
    virtual void sequences(Handle npc, const ClipSettings& settings, std::vector<ModelSequence>& out) const = 0;
    // What he shows instead of the game's own standing or moving clip. Null: the game's own again.
    virtual bool pose(Handle npc, const ModelClip* clip, bool moving) = 0;
    // Once, over everything else. `yaw` may be null.
    virtual bool play_clip(Handle npc, const ModelClip& clip, const double* yaw) = 0;
    // The same from a place that is not his own.
    virtual bool place_clip(Handle, const ModelClip&, const Vec3&, double)
    {
        return false;
    }
    // Where he begins in it, seen from the place it is played around, and how far he is turned there.
    virtual bool clip_begins(Handle, const std::string&, Vec3&, double&) const
    {
        return false;
    }
    // How far it has carried him so many seconds after its start, seen from how he faces.
    virtual bool clip_carries(Handle, const std::string&, double, Vec3&) const
    {
        return false;
    }
    // The lowest his model holds the attachment in the clip, as a share of the height it begins with. False when nobody
    // can say.
    virtual bool clip_lowest(Handle, const std::string&, const std::string& /*point*/, double /*step*/,
                             double& /*share*/) const
    {
        return false;
    }
    // Whether he can walk there. Also true where nobody can say.
    virtual bool way_clear(const Vec3& /*from*/, const Vec3& /*to*/) const
    {
        return true;
    }
    virtual bool stop_clip(Handle npc) = 0;
    // The clip that has just begun goes on from so many seconds in, for him and for whoever sees him. The seconds it
    // really jumped.
    virtual double skip_ahead(Handle npc, double seconds) = 0;
    // What he did before begins to fade out now. The game does it by itself only after his next tick.
    virtual void begin_fade(Handle npc) = 0;
    // The game stops following a clip that stands at its end, and then cuts to the next one without a fade. This keeps
    // it following him. True when that was needed.
    virtual bool follow_ended_clip(Handle npc) = 0;
    // Nothing that fades out under his clip takes longer than this.
    virtual void hurry_fades(Handle npc, double seconds) = 0;
    virtual bool clip_runs(Handle npc) const = 0;
    // The clip his own model has for a hand signal, picked by the game: for his stance, his weapon and by the weights
    // in the model. False when the model has none.
    virtual bool signal_clip(Handle, std::string_view, ModelSequence&) const
    {
        return false;
    }
    // The clip repertoire.json has for a hand signal, for him as he stands now.
    virtual bool listed_signal(Handle, std::string_view, ModelSequence&) const
    {
        return false;
    }
    // Every clip of the model of a soldier or a body, read from the model.
    virtual bool clip_facts(Handle, std::vector<ClipFacts>&) const
    {
        return false;
    }
    virtual std::string current_clip(Handle) const
    {
        return {};
    }
    virtual std::vector<std::string> modifiers(Handle) const
    {
        return {};
    }
    // Clips on top of the one his body plays.
    virtual int free_layers(Handle) const
    {
        return 0;
    }
    // Returns the layer it took, below 0 when none. `holds`: a clip that ends stays on its last frame until it is
    // stopped; without it, it fades out and goes at its end.
    virtual int play_layer(Handle, const std::string&, double, double, bool)
    {
        return -1;
    }
    // Only when that layer still plays the clip.
    virtual bool stop_layer(Handle, int, const std::string&, double)
    {
        return false;
    }
    virtual bool layer_plays(Handle, int, const std::string&) const
    {
        return false;
    }
    // Takes a layer away in this moment, without a fade. Only when it still plays the clip.
    virtual bool drop_layer(Handle, int, const std::string&)
    {
        return false;
    }
    // One that lies there, of the service "remains".
    virtual bool is_body(Handle) const
    {
        return false;
    }
    virtual bool pose_body(Handle, const std::string&, const Vec3&, double, double)
    {
        return false;
    }
    // Hit, or where it is dangerous to stay. The game's own hand signals end with that too.
    virtual bool endangered(Handle) const
    {
        return false;
    }

    // Everybody on his side who is alive, of any squad, players too.
    virtual void friends(Handle npc, std::vector<LaneBody>& out) const = 0;
    virtual void players(std::vector<Handle>& out) const = 0;
    virtual bool relaxed(Handle npc) const = 0;
    virtual bool threatened(Handle npc) const = 0;
    virtual bool signals(Handle npc) const = 0;
    virtual std::uint64_t squad(Handle npc) const = 0; // 0: alone
    // Where he walks on his patrol. Fills everything but now, relaxed and playing.
    virtual bool corner(Handle npc, CornerTurn::Input& out) const = 0;

    // Who has the weapon in his hands or on his body, kNoHandle when nobody has.
    virtual Handle carrier(Handle weapon) const = 0;
    // `weapon`: thrown this once instead of his own grenade, kNoHandle for his own.
    virtual bool aim_throw(Handle npc, const Vec3* at, Handle weapon, std::string& error) = 0;
    // A value the game changes only when a grenade has left his hand.
    virtual float throw_stamp(Handle npc) const = 0;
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
    // The game takes him out from behind a corner or back.
    virtual bool at_corner_step(Handle) const
    {
        return false;
    }
    virtual bool set_enemy(Handle npc, Handle target, std::string& error) = 0;

    // The highest value, and the present one is filled up to it.
    virtual bool set_health(Handle npc, int most, std::string& error) = 0;
    virtual bool set_shield(Handle npc, int most, std::string& error) = 0;
    // Gives him the weapon and puts it into his hands. When it fails he keeps the one he has.
    virtual bool give_weapon(Handle npc, const std::string& name, std::string& error) = 0;
    // The model can take the place of the one he has. True when the game cannot be asked.
    virtual bool fits(Handle npc, const std::string& name, std::string& error) const = 0;
    // When it fails he keeps the one he has.
    virtual bool set_model(Handle npc, const std::string& name, std::string& error) = 0;
    // The game's record of what this kind of NPC can do. It is taken before health, shield and weapon.
    virtual bool set_ai_settings(Handle npc, const std::string& name, std::string& error) = 0;
    virtual bool has_ai_settings(const std::string& name) const = 0;
    // Empty: there is no such record, or this build does not tell.
    virtual std::string ai_settings_model(const std::string& name) const = 0;
    // Every kind of NPC the game has AI settings of, in its order. False: this build does not tell.
    virtual bool ai_types(std::vector<AiType>&) const
    {
        return false;
    }
    // Whether this level has a model, under its own name or that of the source files.
    virtual bool model_loaded(const std::string&) const
    {
        return false;
    }

    virtual bool look(Handle npc, const Vec3& at, double seconds) = 0;
    // The direction the game turns his body to.
    virtual bool turn_to(Handle npc, const Vec3& at) = 0;
    // The point of `target` that can be hit from `eye`, and the share of him in view.
    virtual bool visible_part(const Vec3& eye, Handle target, Vec3& out, double& share) const = 0;
    // How far a shot flies until the level stops it, not more than up to `to`.
    virtual bool free_length(const Vec3& from, const Vec3& to, double& out) const = 0;
    virtual bool throw_plan(Handle npc, const Vec3& at, spatial::Throw& out) const = 0;
    // The weapon his squad saw the enemy hold last, by its name.
    virtual bool seen_weapon(Handle npc, Handle enemy, std::string& name) const = 0;
    virtual bool named_weapon(std::string_view name, WeaponFacts& out) const = 0;
    // The game's own behavior has him follow a player.
    virtual bool follows_player(Handle) const
    {
        return false;
    }
    // The weapons of the game have damage of their own against such armor.
    virtual bool heavy_armor(Handle) const
    {
        return false;
    }

  protected:
    ~EngineHands() = default;
};

enum class CaptainStep : std::uint8_t
{
    none,
    due, // at the next tick
    done
};

// What ends a clip before its time.
enum class ClipRule : std::uint8_t
{
    suspicion, // it is for a relaxed man
    danger,    // a hand signal
    time       // nothing
};

struct LayerHold
{
    std::string clip;
    double until = 0; // it fades out from then on
    double fade = 0;
    int layer = -1; // of the engine: the same clip may be on another one that still fades out
};

// The layer that is his face's alone, see face_layer.cpp. It is in no list of layers that end.
struct FaceLayer
{
    std::string clip; // on `layer`
    int layer = -1;
    std::string wanted; // empty: the one he has is the one asked for
    double weight = 1;
    double fade = 0;
    double wait_until = 0; // from then on it does not wait for a free layer to fade in on
    std::string leaving_clip; // fades out under it
    int leaving = -1;
};

// A throw from the order to the moment the grenade leaves his hand.
enum class ThrowStep
{
    none,
    ordered,
    running
};

// Everything held for 1 soldier.
// What the module itself moves a body for, by the names of "priorities" in actuation.json.
inline constexpr char kFlinchAction[] = "flinch";
inline constexpr char kSignalAction[] = "signal";
inline constexpr char kThrowAction[] = "throw";
inline constexpr char kMeleeAction[] = "melee";
inline constexpr char kCornerAction[] = "corner";
inline constexpr char kTurnAction[] = "turn";
inline constexpr char kLieAction[] = "lie";
inline constexpr char kDyingAction[] = "dying"; // nothing is asked for his body then

struct SoldierHands
{
    std::string rate; // a row of fire.json, empty: the weapon's own way
    FireHold hold;
    std::string_view gate; // what keeps his next shot back, as last told
    FireRanges own;    // as the game worked them out
    FireRanges shaped; // in force
    FireRanges forced; // by script
    bool has_forced = false;
    Lane line;
    LaneHit lane;
    double lane_since = 0;
    bool finds_lane = false; // his planner does, else the game
    double lane_left = -1;   // the lane_since for which the game had him move
    double lane_next = 0;
    double last_shot = -1;
    std::uint64_t bullets = 0;
    std::uint64_t stopped = 0;
    bool line_active = false;
    WeaponLowering lowering;
    bool told_low = false;

    AimModel aim;
    double stress = 0;
    FireSkill skill;
    AimPlace place;
    bool has_place = false;
    Vec3 part; // of his enemy, from the feet
    double part_share = 0;
    double part_next = 0;
    Handle part_of = kNoHandle; // kNoHandle: nothing of him can be hit
    Handle fired_at = kNoHandle;
    double fired_since = 0;
    std::uint64_t near_misses = 0;

    Vec3 look;
    double look_until = -1;
    bool look_told = false;
    bool look_turns = false;
    double turned_at = -1;

    Band band; // by script
    bool has_band = false;

    LegRequest leg;
    LegState leg_state = LegState::none;
    double leg_moved = 0; // ordered or seen moving last
    double leg_ordered = 0;
    bool leg_again = false; // the fallback schedule was tried
    // The game has 1 place for a goal, and a script's AssaultPoint or the game itself writes there too. This is the
    // goal the game kept of the last leg from here, so another one there is known as an order of someone else.
    bool goal_ours = false;
    Vec3 goal;
    HitFacts hit;
    bool was_hit = false;
    bool stood_down = false; // surrendered
    bool led = false;        // by a script, besides the game's own following
    bool melee_pairs = false; // the game's two-man melee is on for him
    bool downable = false;
    bool downed = false;
    bool lies = false;     // a clip was played with him since he went down
    double lies_at = 0;    // without another clip he lies there from then on, 0: he has one
    bool weapon_down = false; // it lies somewhere
    DroppedWeapon weapon;
    bool disabled = false; // that way, he had health left
    std::string dying;       // the clip he dies with, empty: none
    bool dies = false;       // it plays
    bool death_held = false; // the scripts keep the hit that would kill him from doing so
    bool death_told = false;
    bool riding = false;
    Handle ride_line = kNoHandle;
    bool leg_fights = false; // he faces his enemy and may fire on this leg
    double leg_fight_within = 0; // while the enemy is not further off than this
    bool way_clip_blends = false; // he moves with his model's blend over the way where the game asked for 1 way
    bool way_clips_own = false;   // a script wants the game's own clips of 1 way for him
    float throw_cycle = 0;  // where the clip of his throw was seen last

    ThrowStep throwing = ThrowStep::none;
    float throw_stamp = 0; // when it was ordered

    const ModelClip* pose = nullptr;
    bool pose_moves = false;
    std::string clip; // the use it was started for, or its own name
    double clip_until = 0;
    double clip_repeats = 0; // until then it begins again whenever it is over
    std::string clip_action; // what for: decides what may take its place
    std::string script_action; // what his body was freed for: that of the clip a script then plays
    ClipRule clip_rule = ClipRule::suspicion;
    double hurries_until = 0; // what fades out under it is still held to the time for a hit
    bool clip_cut = false; // it goes on after clip_until, so it is ended in the tick before
    bool clip_deadly = false; // what comes at clip_until would kill him
    bool kill_held = false; // an event of the clip that would kill him passes
    std::vector<LayerHold> layers;
    FaceLayer face;
    std::string wish;      // the hand signal he shows as soon as he can
    double wish_until = 0; // what it says is old then
    CornerTurn turn;
    bool guard = false;
    Handle salute_to = kNoHandle;
    std::string schedule; // for his next choice
    std::vector<std::string> conditions; // for his next schedule check

    CaptainStep captain = CaptainStep::none;
    bool captain_health = false;
    bool captain_shield = false;
    bool captain_weapon = false;
    bool captain_settings = false;
    std::string captain_left_out; // what he did not get, and why
};

class ActuationCore final : public Actuation, public ClipHands
{
  public:
    // Changes a value of a data file: file, JSON pointer, value, error.
    using Change = std::function<bool(const std::string&, std::string_view, const Value&, std::string&)>;

    ActuationCore(EngineHands& hands, Kernel& kernel);

    void set_fire(const FireSettings& fire, const AimSettings& aim, const EnvelopeSettings& envelope);
    void set_clips(ClipSettings clips);
    void set_captain(CaptainRecord captain);
    void set_settings(const ActuationSettings& settings);
    void set_combat_state(int value)
    {
        combat_ = value;
    }
    void set_change(Change change)
    {
        change_ = std::move(change);
    }
    // Off when this game build cannot stop a single bullet: then bursts never get longer than the weapon's own.
    void set_bullets_watched(bool on)
    {
        watched_ = on;
    }

    // Meets a soldier. False when he is not managed.
    bool see(Handle npc);
    void forget(Handle npc);
    void clear();
    void tick(double now);
    // After the game gathered his conditions.
    void decide(Handle npc, double now);
    // The schedule he was told to choose, handed out 1 time. Empty: his own choice.
    std::string take_schedule(Handle npc);
    // The burst and rest times the game worked out, shaped by his rate of fire.
    FireRanges shape(Handle npc, const FireRanges& own, int clip_size);
    double precision_bias(Handle npc) const;
    // False: this bullet stays in the barrel.
    bool bullet(Handle npc, double now);
    // Where the bullet leaves the weapon. False: the game's own way.
    // `perfect` is the game's own direction to the target, `level` the same without the lift for the shot's fall.
    bool aim(Handle npc, Handle target, const Vec3& from, const Vec3& perfect, const Vec3& level,
             double spread_degrees, Vec3& out);
    // The next corner the patrol goes on with. kNoHandle: the game's own choice.
    Handle outgoing(Handle npc) const;

    // What the shots that were aimed well enough should have taken from it within the last seconds.
    double aimed_damage(Handle target, double window_s) const;

    const SoldierHands* soldier(Handle npc) const;
    SoldierHands* soldier(Handle npc);
    std::vector<Handle> all() const;
    const ActuationSettings& settings() const
    {
        return settings_;
    }
    double now() const
    {
        return now_;
    }
    const FireSettings& fire() const
    {
        return fire_;
    }
    const ClipSettings& clip_settings() const
    {
        return clips_;
    }
    const CaptainRecord& captain() const
    {
        return captain_;
    }
    SaluteMemory& salutes()
    {
        return salutes_;
    }
    const ModelClips* clips(Handle npc) const;
    // The game's name of the sequence `wanted` means on this entity's model, see SequenceSearch. Empty: it has none.
    // False when the entity is gone or is not animated.
    bool sequence_name(Handle entity, std::string_view wanted, std::string& out) const;
    // Those of these names, with a space between them, the game has AI settings of.
    std::string known_ai_settings(std::string_view names) const;
    // Every kind of NPC there is, sorted by name.
    bool ai_types(std::vector<AiType>& out) const;
    bool model_loaded(const std::string& model) const
    {
        return hands_.model_loaded(model);
    }
    bool change(const std::string& file, std::string_view pointer, const Value& value, std::string& error) const;
    const std::string& why() const override
    {
        return why_;
    }
    // Answers false with this reason, for the entries that check what script hands in.
    bool refuse_with(std::string reason) const
    {
        return refuse(std::move(reason));
    }
    // A hand signal by the name of its activity. When he is on his way or in danger he shows it once he stands, but
    // not after `until`. False, and counted, when he cannot show it.
    bool gesture(Handle npc, std::string_view activity, double until = 0);
    std::uint64_t gestures_missed() const
    {
        return gestures_missed_;
    }
    void set_gestures_missed(std::uint64_t count)
    {
        gestures_missed_ = count;
    }
    // His traits by the squad. The captain's row makes him a captain, once in his life.
    void trait_row(Handle npc, std::string_view row);
    // Gives him the captain's values at the next tick, whatever his traits are.
    bool make_captain(Handle npc);
    bool set_ranges(Handle npc, const FireRanges* ranges);
    bool set_band(Handle npc, const Band* band);

    bool manages(Handle npc) const override;
    bool own_behavior(Handle npc) const override;
    bool mechanical(Handle npc) const override;
    Mechanics lacks(Handle npc) const override;
    bool soldiers_clips(Handle npc, std::string_view what) const override;
    bool unarmed(Handle npc) const override;
    bool move_to(Handle npc, const LegRequest& leg) override;
    bool stop_leg(Handle npc) override;
    LegState leg(Handle npc) const override;
    bool fighting_leg(Handle npc) const override;
    bool give_weapon(Handle npc, std::string_view weapon, std::string& error) override;
    bool wear_model(Handle npc, std::string_view from, const std::string& to, std::string& error) override;
    // Any NPC, steered or not. Refused when this level has not loaded the model.
    bool give_model(Handle npc, const std::string& model, bool own = false) override;
    bool fits(Handle npc, const std::string& model) const override;
    bool has_activity(Handle npc, std::string_view activity) const override;
    bool has_sequence(Handle npc, std::string_view sequence) const override;
    int clip_number(Handle npc, std::string_view sequence) const override;
    double sequence_seconds(Handle npc, std::string_view sequence) const override;
    bool play_sequence(Handle npc, std::string_view sequence, const double* yaw, bool holds = false,
                       std::string_view action = kPlainAction) override;
    bool play_activity(Handle npc, std::string_view activity, double& seconds,
                       std::string_view action = kPlainAction) override;
    CornerStep corner_step(int schedule) const override
    {
        return hands_.corner_step(schedule);
    }
    int corner_instead(Handle npc, CornerStep step) override
    {
        return hands_.corner_instead(npc, step);
    }
    bool allow_synced_melee(Handle npc, bool on) override;
    bool last_hit(Handle npc, HitFacts& out) const override;
    bool stand_down(Handle npc, bool on, std::string& error) override;
    bool stood_down(Handle npc) const override;
    bool led(Handle npc) const override;
    bool ordered(Handle npc) const override;
    bool set_led(Handle npc, bool on);
    bool ride(Handle npc, const RideRequest& ride, std::string& error) override;
    bool riding(Handle npc) const override;
    bool heal(Handle npc, double health) override;
    bool set_downable(Handle npc, bool on) override;
    bool drop_weapon(Handle npc, std::string& error) override;
    bool take_up_weapon(Handle npc, std::string& error) override;
    bool weapon_dropped(Handle npc, DroppedWeapon& out) const override;
    void note_weapon(Handle npc, const DroppedWeapon& weapon);
    bool disable(Handle npc, std::string& error) override;
    bool disabled(Handle npc) const override;
    bool lies(Handle npc) const override;
    bool get_up(Handle npc, double share) override;
    bool downed(Handle npc) const override;
    bool set_dying(Handle npc, std::string_view sequence) override;
    bool set_hackable(Handle npc, bool on) override;
    bool clip_facts(Handle who, std::string_view sequence, ClipFacts& out) const override;
    bool play_scene(const std::vector<ClipPart>& parts, const Vec3& at, double yaw, std::string& error) override;
    // The service "clips".
    std::string model_of(Handle who) const override;
    std::string model_of_type(const std::string& type) const override;
    bool clip_facts(Handle who, std::vector<ClipFacts>& out) const override;
    std::string current_clip(Handle who) const override;
    std::vector<std::string> modifiers(Handle npc) const override;
    int free_layers(Handle npc) const override;
    bool play_layer(Handle npc, const std::string& sequence, double weight, double seconds, double fade) override;
    bool stop_layer(Handle npc, const std::string& sequence, double fade) override;
    bool wear_face(Handle npc, const std::string& sequence, double weight, double fade, double wait) override;
    std::string worn_face(Handle npc) const override;
    // Takes a face that only fades out off its layer when somebody needs one and none is free.
    void make_room(Handle npc);
    // His clip goes on past what would kill him, so the game must not take his body there either.
    bool keeps_body(Handle npc) const;
    bool play_clip(const ClipPart& part, const double* yaw, bool hold_death, std::string& error) override;
    bool clip_begins(Handle npc, const std::string& sequence, Vec3& offset, double& turn) const override;
    bool clip_carries(Handle npc, const std::string& sequence, double seconds, Vec3& out) const override;
    bool may_play(const ClipPart& part, const double* yaw, std::string& error) const override;
    bool play_parts(const std::vector<ClipPart>& parts, const Vec3& at, double yaw, bool hold_death,
                    std::string& error) override;
    // The scripts kept a hit from killing him.
    void note_death_held(Handle npc, Handle attacker);
    // What the game's scripts told: a hit he took, and the end of his ride with how it ended.
    void note_hit(Handle npc, const HitFacts& hit);
    void ride_ended(Handle npc, std::string_view how);
    // The distance to his enemy up to which the game is to let him face and fire while he moves. 0: its own rule.
    double fight_within(Handle npc) const;
    // He sets off on a fighting leg with his enemy further to the side than `cosine`: he starts like a plain runner.
    // Whether he stands ready for a fight where the game would let him stand at ease.
    bool idles_alert(Handle npc, bool has_enemy) const;
    bool starts_plain(Handle npc, const Vec3& from, double yaw, const Vec3& enemy, double cosine) const;
    // The game looked for a clip to set off with.
    void start_tried(Handle npc, bool started, bool plain);
    // The game asks for a clip to move with. `one_way`: that clip of his model goes 1 way off his body whatever
    // way he moves. `blends`: his model has a clip of the same kind that follows the way. False: he moves with
    // that one, it shows every way his body can point on it. Without one, or for somebody the plugin does not
    // steer, the game's clip stays.
    bool takes_way_clip(Handle npc, bool one_way, bool blends);
    // False gives him the game's own clips of 1 way whatever the settings say, true the settings again.
    bool set_way_clips(Handle npc, bool on);
    bool reselect(Handle npc) override;
    bool choose_schedule(Handle npc, std::string_view schedule) override;
    bool raise_condition(Handle npc, std::string_view condition) override;
    bool think_at(Handle npc, double time) override;
    bool hold_fire_until(Handle npc, double time) override;
    bool stop_bullets_until(Handle npc, double time) override;
    bool cease_fire(Handle npc, bool on) override;
    bool set_rate_of_fire(Handle npc, std::string_view rate) override;
    std::string_view rate_of_fire(Handle npc) const override;
    LaneState lane(Handle npc) const override;
    bool friend_in_lane(Handle npc, const Vec3& feet) const override;
    void set_finds_lane(Handle npc, bool on) override;
    void set_stress(Handle npc, double stress) override;
    bool crosses_fire(Handle mover, const Vec3& from, const Vec3& to, Handle* shooter) const override;
    bool has_clip(Handle npc, ClipUse use) const override;
    bool play(Handle npc, ClipUse use, double seconds) override;
    bool clear_clip(Handle npc, std::string_view action = kPlainAction) override;
    bool lower_weapon(Handle npc, bool on) override;
    bool salute(Handle npc, Handle player) override;
    bool guard_post(Handle npc, bool on) override;
    bool free_body(Handle npc, std::string_view action = kPlainAction) override;
    bool may_react(Handle npc) const override;
    double react(Handle npc, double seconds) override;
    // What his body does for this plugin, empty when nothing. Over when the game has ended its clip.
    std::string_view action_of(Handle npc, const SoldierHands& row) const;
    bool throw_grenade(Handle npc, const Vec3* at, Handle weapon = kNoHandle) override;
    bool melee(Handle npc, Handle target) override;
    bool look_at(Handle npc, const Vec3* at, double seconds, bool turn) override;
    bool choose_enemy(Handle npc, Handle target) override;
    bool aim_at(Handle npc, const AimPlace* place) override;
    void set_skill(Handle npc, const FireSkill& skill) override;
    bool body(Handle who, BodyFacts& out) const override;
    bool weapon(Handle npc, WeaponFacts& out) const override;
    bool best_range(Handle npc, Handle enemy, RangeBand& out) const override;
    bool weapon_named(std::string_view name, WeaponFacts& out) const override;
    double damage_rate(const WeaponFacts& weapon, double distance, double error_degrees) const override;
    bool weapon_effect(Handle npc, double distance, WeaponEffect& out, Handle victim = kNoHandle) const override;
    bool heavy_armor(Handle who) const override
    {
        return hands_.heavy_armor(who);
    }
    bool enemy_effect(Handle npc, Handle enemy, double distance, WeaponEffect& out) const override;
    bool plan_throw(Handle npc, const Vec3& at, spatial::Throw& out) const override;

  private:
    struct AimedShot
    {
        double at = 0;
        double until = 0; // it counts for the shooter's own window
        double damage = 0;
    };

    // False when the target has had its share. A shot that is allowed is counted.
    bool spend(Handle npc, const FireSkill& skill, Handle target, double full_health, double away);
    // Null, with the reason in why_, when he is not managed.
    SoldierHands* find(Handle npc) const;
    void drop_pose(SoldierHands& row, Handle npc);
    bool refuse(std::string reason) const;
    void tell(std::string_view kind, Handle npc, std::string_view reason, Handle subject = kNoHandle,
              const Vec3* where = nullptr) const;
    const FireRate* rate(const SoldierHands& row) const;
    const ModelClips* table(Handle npc) const;
    void set_leg(Handle npc, SoldierHands& row, LegState state);
    bool at_leg_end(const LegRequest& leg, const BodyFacts& facts) const;
    void step_leg(Handle npc, SoldierHands& row, const BodyFacts& facts, double now);
    bool goal_of_another(const SoldierHands& row, const LegFacts& game) const;
    bool start_own_leg(Handle npc, SoldierHands& row, const LegRequest& leg);
    bool end_own_leg(Handle npc, SoldierHands& row);
    void step_fight(Handle npc, SoldierHands& row, const BodyFacts& facts);
    void leave_lane(Handle npc, SoldierHands& row);
    void step_lane(Handle npc, SoldierHands& row, const BodyFacts& facts, double now, bool always);
    void step_fire(Handle npc, SoldierHands& row, const BodyFacts& facts, double now);
    void step_pose(Handle npc, SoldierHands& row, const BodyFacts& facts);
    void step_clip(Handle npc, SoldierHands& row, double now);
    void step_layers(Handle npc, SoldierHands& row, double now);
    void step_face(Handle npc, SoldierHands& row, double now);
    struct ClipEnd
    {
        double seconds = 0;
        bool cut = false;                                          // before its own end
        double deadly = std::numeric_limits<double>::infinity(); // when something in it would kill him
        bool kill_held = false;                                    // that passes
        bool takes_body = false;                                   // the game would take his body in it
        bool at_deadly = false;                                    // it is cut where it would kill him
    };
    // In the game and alive, with a weapon to steer or without one because he is out of the fight.
    bool present(Handle npc, const SoldierHands& row) const;
    const std::vector<ClipFacts>* model_facts(Handle who) const;
    const ClipFacts* known_clip(Handle who, std::string_view sequence) const;
    SoldierHands* clip_row(Handle npc);
    double until_next(Handle who, std::string_view sequence, double seconds) const;
    bool clip_end(Handle who, const ClipPart& part, ClipEnd& out, std::string& error) const;
    bool survive(Handle npc, ClipEnd& end, std::string& error);
    bool repeat_clip(Handle npc, SoldierHands& row, double now);
    bool start_clip(const ClipPart& part, const Vec3* at, const double* yaw, bool hold_death, std::string& error);
    void hold_clip(Handle npc, SoldierHands& row, std::string name, const ClipEnd& end, ClipRule rule,
                   std::string_view action);
    // Whatever it is for.
    bool end_clip(Handle npc, SoldierHands& row);
    void release_kill(Handle npc, SoldierHands& row);
    bool hold_death(Handle npc, SoldierHands& row);
    bool let_die(Handle npc, SoldierHands& row, bool lies);
    std::string lying_clip(Handle npc) const;
    void lie(Handle npc);
    void step_down(Handle npc, SoldierHands& row, double now);
    void tell_death(Handle npc, SoldierHands& row, const BodyFacts& facts);
    void step_salute(Handle npc, SoldierHands& row, const BodyFacts& facts, double now);
    void step_turn(Handle npc, SoldierHands& row, double now);
    enum class Shown : std::uint8_t
    {
        yes,
        not_now,
        never
    };
    bool carried(Handle npc, const BodyFacts& facts) const; // by a clip that is no loop
    Shown show_gesture(Handle npc, std::string_view activity);
    bool find_signal(Handle npc, std::string_view activity, bool crouched, double speed, ModelClip& out,
                     double& seconds) const;
    void step_gesture(Handle npc, SoldierHands& row, double now);
    void step_throw(Handle npc, SoldierHands& row, const BodyFacts& facts);
    void throw_fails(Handle npc, SoldierHands& row, std::string_view reason);
    // What no action takes his body off, empty when nothing does.
    std::string busy_with(Handle npc, const SoldierHands& row, const BodyFacts& facts) const;
    // Why an action does not get his body from the clip that runs, empty when it does. Told to who traces.
    std::string kept_from(Handle npc, const SoldierHands& row, std::string_view action) const;
    // Why an action that needs his whole body cannot begin now, empty when it can.
    std::string taken_by(Handle npc, const SoldierHands& row, const BodyFacts& facts, std::string_view action) const;
    void step_captain(Handle npc, SoldierHands& row);
    void step_part(SoldierHands& row, const BodyFacts& facts, double now);
    void step_look(Handle npc, SoldierHands& row, const BodyFacts& facts, double now);
    // False: neither a place nor a part of him is known, `out` is his eye then.
    bool aim_point(const SoldierHands& row, Handle target, const BodyFacts& enemy, Vec3& out) const;

    EngineHands& hands_;
    Kernel& kernel_;
    Change change_;
    ActuationSettings settings_;
    FireSettings fire_;
    AimSettings aim_;
    EnvelopeSettings envelope_;
    ClipSettings clips_;
    CaptainRecord captain_;
    SaluteMemory salutes_;
    std::map<Handle, SoldierHands> soldiers_;
    std::map<Handle, std::vector<AimedShot>> aimed_; // by target
    mutable std::map<std::string, ModelClips, std::less<>> models_;
    mutable std::map<std::string, std::vector<ClipFacts>, std::less<>> facts_; // by model
    std::map<Handle, SoldierHands> guests_; // NPCs that are not managed, while a clip plays
    mutable std::set<std::string> withheld_; // model and use of the clips a machine did without, each told once
    mutable std::string why_;
    mutable Handle asked_ = kNoHandle; // whom the order at work is about, for the debugger
    double now_ = 0;
    double ticked_ = -1; // the last tick
    double tick_ = 0;    // seconds from the one before to it
    std::uint64_t gestures_missed_ = 0;
    int combat_ = 0;
    bool watched_ = false;
};

// The weapon a new one takes the place of. `slots` are the main weapons he carries, kNoHandle where there is none;
// slot `heavy_slot` alone holds one against heavy armor, and those never replace a gun of the other kind or are
// replaced by one. `given` is the new weapon when he carries it already, else kNoHandle. kNoHandle: nothing goes.
Handle superseded_weapon(const std::vector<Handle>& slots, std::size_t heavy_slot, Handle held, Handle given,
                         bool heavy);

const char* leg_name(LegState state);
const char* captain_name(CaptainStep step);
const char* clip_use_name(ClipUse use);
bool clip_use(std::string_view name, ClipUse& out);
const char* lowering_name(WeaponLowering::Phase phase);
const char* turn_name(CornerTurn::Phase phase);

// Every value, question, action and event of the module.
void register_actuation(Registry& registry, ActuationCore& core, Problems& problems);
} // namespace npci
