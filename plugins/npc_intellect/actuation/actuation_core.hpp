// The hands of every soldier, without the game: legs, fire, lowering, aim, clips, salutes and guard posts. It decides
// when something happens and asks EngineHands to do it, so the same rules run in the game and in the tests.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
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
};

// What only the game can do. Every call answers false when this NPC or this game build cannot do it.
class EngineHands
{
  public:
    virtual bool manages(Handle npc) const = 0;
    virtual bool body(Handle who, BodyFacts& out) const = 0;
    virtual bool weapon(Handle npc, WeaponFacts& out) const = 0;

    virtual bool start_leg(Handle npc, const LegRequest& leg) = 0;
    virtual bool end_leg(Handle npc) = 0;
    virtual bool leg_facts(Handle npc, LegFacts& out) const = 0;

    virtual bool reselect(Handle npc) = 0;
    virtual bool knows_schedule(std::string_view name) const = 0;
    virtual bool knows_condition(std::string_view name) const = 0;
    // Only right after the game gathered the conditions, else they are cleared again.
    virtual bool raise(Handle npc, std::string_view condition) = 0;
    virtual bool think_at(Handle npc, double time) = 0;

    virtual bool allow_shoot(Handle npc, bool on) = 0;
    virtual bool shots(Handle npc, ShotState& out) const = 0;
    virtual bool set_next_shot(Handle npc, double time) = 0;
    virtual bool continue_burst(Handle npc, int shots_left) = 0;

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
    virtual bool stop_clip(Handle npc) = 0;
    virtual bool clip_runs(Handle npc) const = 0;
    // The clip his own model has for a hand signal, picked by the game: for his stance, his weapon and by the weights
    // in the model. False when the model has none.
    virtual bool signal_clip(Handle, std::string_view, ModelSequence&) const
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
    virtual bool set_enemy(Handle npc, Handle target, std::string& error) = 0;

    // The highest value, and the present one is filled up to it.
    virtual bool set_health(Handle npc, int most, std::string& error) = 0;
    virtual bool set_shield(Handle npc, int most, std::string& error) = 0;
    // Gives him the weapon and puts it into his hands. When it fails he keeps the one he has.
    virtual bool give_weapon(Handle npc, const std::string& name, std::string& error) = 0;
    // The game's record of what this kind of NPC can do. It is taken before health, shield and weapon.
    virtual bool set_ai_settings(Handle npc, const std::string& name, std::string& error) = 0;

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

  protected:
    ~EngineHands() = default;
};

enum class CaptainStep : std::uint8_t
{
    none,
    due, // at the next tick
    done
};

// A throw from the order to the moment the grenade leaves his hand.
enum class ThrowStep
{
    none,
    ordered,
    running
};

// Everything held for 1 soldier.
struct SoldierHands
{
    std::string rate; // a row of fire.json, empty: the weapon's own way
    FireHold hold;
    FireRanges own;    // as the game worked them out
    FireRanges shaped; // in force
    FireRanges forced; // by script
    bool has_forced = false;
    Lane line;
    LaneHit lane;
    double lane_since = 0;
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
    float throw_cycle = 0;  // where the clip of his throw was seen last

    ThrowStep throwing = ThrowStep::none;
    float throw_stamp = 0; // when it was ordered

    const ModelClip* pose = nullptr;
    bool pose_moves = false;
    std::string clip; // the use it was started for
    double clip_until = 0;
    bool gesture = false; // the clip is a hand signal: suspicion does not cut it, danger does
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

class ActuationCore final : public Actuation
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
    bool move_to(Handle npc, const LegRequest& leg) override;
    bool stop_leg(Handle npc) override;
    LegState leg(Handle npc) const override;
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
    void set_stress(Handle npc, double stress) override;
    bool crosses_fire(Handle mover, const Vec3& from, const Vec3& to, Handle* shooter) const override;
    bool has_clip(Handle npc, ClipUse use) const override;
    bool play(Handle npc, ClipUse use, double seconds) override;
    bool clear_clip(Handle npc) override;
    bool lower_weapon(Handle npc, bool on) override;
    bool salute(Handle npc, Handle player) override;
    bool guard_post(Handle npc, bool on) override;
    bool free_body(Handle npc) override;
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
    bool weapon_effect(Handle npc, double distance, WeaponEffect& out) const override;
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
    bool refuse(std::string reason) const;
    void tell(std::string_view kind, Handle npc, std::string_view reason, Handle subject = kNoHandle,
              const Vec3* where = nullptr) const;
    const FireRate* rate(const SoldierHands& row) const;
    const ModelClips* table(Handle npc) const;
    void set_leg(Handle npc, SoldierHands& row, LegState state);
    void step_leg(Handle npc, SoldierHands& row, const BodyFacts& facts, double now);
    void step_lane(Handle npc, SoldierHands& row, const BodyFacts& facts, double now, bool always);
    void step_fire(Handle npc, SoldierHands& row, const BodyFacts& facts, double now);
    void step_pose(Handle npc, SoldierHands& row, const BodyFacts& facts);
    void step_clip(Handle npc, SoldierHands& row, double now);
    void step_salute(Handle npc, SoldierHands& row, const BodyFacts& facts, double now);
    void step_turn(Handle npc, SoldierHands& row, double now);
    enum class Shown : std::uint8_t
    {
        yes,
        not_now,
        never
    };
    Shown show_gesture(Handle npc, std::string_view activity);
    bool find_signal(Handle npc, std::string_view activity, bool crouched, ModelClip& out, double& seconds) const;
    void step_gesture(Handle npc, SoldierHands& row, double now);
    void step_throw(Handle npc, SoldierHands& row, const BodyFacts& facts);
    void throw_fails(Handle npc, SoldierHands& row, std::string_view reason);
    // Why something that needs his whole body cannot begin now, empty when it can.
    std::string taken_by(Handle npc, const SoldierHands& row, const BodyFacts& facts) const;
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
    mutable std::string why_;
    double now_ = 0;
    std::uint64_t gestures_missed_ = 0;
    int combat_ = 0;
    bool watched_ = false;
};

const char* leg_name(LegState state);
const char* captain_name(CaptainStep step);
const char* clip_use_name(ClipUse use);
bool clip_use(std::string_view name, ClipUse& out);
const char* lowering_name(WeaponLowering::Phase phase);
const char* turn_name(CornerTurn::Phase phase);

// Every value, question, action and event of the module.
void register_actuation(Registry& registry, ActuationCore& core, Problems& problems);
} // namespace npci
