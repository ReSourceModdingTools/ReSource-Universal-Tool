// Module "actuation": the hands of every soldier in the game. This file is the only part that touches the game: it
// reads and writes the fields the bindings name, calls the game's own functions and hands their events to the core.
// A place in the game that cannot be trusted switches off only the part that needs it.
#include "../core/module.hpp"
#include "../knowledge/knowledge_api.hpp"
#include "../plugin.hpp"
#include "../remains/remains_api.hpp"
#include "../repertoire/repertoire_api.hpp"
#include "../script_bridge/script_bridge_api.hpp"
#include "../squad/squad_api.hpp"
#include "../world/world_api.hpp"
#include "actuation_core.hpp"
#include "clip_reader.hpp"
#include "model_fit.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <iterator>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace npci
{
namespace
{
constexpr char kFireFile[] = "fire.json";
constexpr char kSettingsFile[] = "actuation.json";
constexpr char kClipFile[] = "patrol-animation.json";
constexpr char kCaptainFile[] = "captain.json";
constexpr double kRadians = 0.017453292519943295;

using GetBehaviorFn = char (*)(void*, void**);
using OnBehaviorFn = void (*)(void*);
using SetPointFn = void (*)(void*, const Vec3*);
using SetFloatFn = void (*)(void*, float);
using NextThinkFn = void (*)(void*, float, void*);
using SequenceSecondsFn = float (*)(void*, const char*);
using SequenceNameFn = const char* (*)(void*, int);
using WeightedSequenceFn = int (*)(void*, int, const void*, int);
using ActivityIdFn = int (*)(const char*);
using TranslateFn = int (*)(void*, int, int*);
using StanceActivityFn = int (*)(void*, int);
using SmoothedVelocityFn = Vec3* (*)(void*, Vec3*);
using OnNpcFn = void (*)(void*);
using NamedClipFn = void (*)(void*, const char*);
using PlacedClipFn = void (*)(void*, const char*, const Vec3*, const Vec3*, float);
using InterruptibleFn = bool (*)(void*);
using FireShotFn = void (*)(void* weapon, void* from, void* way, void* info);
// The three calls that make a projectile. A value on the stack takes a whole place of 8 bytes, whatever its type is.
using Slot = std::uint64_t;
using BoltFn = void* (*)(void*, void*, void*, float, Slot, Slot, Slot, Slot predicted, Slot, Slot, Slot);
using MissileFn = void* (*)(void*, Slot, void*, void*, Slot, Slot, Slot, Slot, Slot predicted, Slot, Slot, Slot, Slot);
using GrenadeFn = void* (*)(void*, void*, void*, float, Slot, Slot, Slot, Slot predicted, Slot);
using ShotDirectionFn = void (*)(void*, void*, const Vec3*, const Vec3*, void*, unsigned, Vec3*);
using TrajectoryFn = void (*)(void*, void*, const Vec3*, void*, Vec3*);
using ModelHeaderFn = const void* (*)(void*);
using ClipRecordFn = const void* (*)(const void*, int);
using ClipLengthFn = float (*)(void*, const void*, int);
using ClipStartFn = void (*)(void*, int, const Vec3*, Vec3*, Placement*);
using PlantingFn = void (*)(void*);
using LookupAttachmentFn = int (*)(void*, const char*);
// The 4th argument is not read. The last 2 are lists of 1.
using ClipAttachmentFn = bool (*)(void*, int, float, std::uint64_t, const int*, Placement* const*);
using ClipMovementFn = bool (*)(const void*, int, float, float, const float*, Vec3*, Vec3*);
using AddLayerFn = int (*)(void*, int, bool, int);
using AnimEventFn = bool (*)(void*, const void*, int);
using OnLayerFn = void (*)(void*, int);
using StartTimeFn = void (*)(void*, float);
using BeginBlendFn = void (*)(void*, int, int);
using RewindFn = void (*)(void*, void*, void*, void*, void*, float);
using RestoreFn = void (*)(void*, void*, void*, void*, void*);
using WeighLayerFn = void (*)(void*, int, float);
using RemoveLayerFn = void (*)(void*, int, float, float);
using DropLayerFn = void (*)(void*, int);
using PrecisionFn = float (*)(void*, void*);
using ParseWeaponFn = void (*)(void*, void*, void*, void*);
using ModdedSettingsFn = bool (*)(unsigned, void*, void*, bool, bool, unsigned);
using KeyFindFn = void* (*)(void*, const char*, bool);
using ActivityFn = int (*)(void*);
using PatrolCornerFn = void* (*)(void*, float);
using GrenadeTargetFn = const float* (*)(void*);
using CanThrowFn = bool (*)(void*, void*, const Vec3*, float, char);
using SetEnemyFn = void (*)(void*, void*);
using ShootPositionFn = void (*)(void*, Vec3*);
using SetNumberFn = void (*)(void*, int);
using FindWeaponFn = void* (*)(const char*);
using GiveWeaponFn = void (*)(void*, const char*);
using SetModelFn = void (*)(void*, const char*);
using ModelIndexFn = int (*)(void*, const char*);
using ModelByIndexFn = const void* (*)(void*, int);
using OfModelFn = const void* (*)(void*, const void*);
using HoldWeaponFn = void (*)(void*, unsigned, const char*);
using FollowBehaviorFn = bool (*)(void*, void**);
using FreeSlotFn = unsigned char (*)(void*, const void*);
using CarriedWeaponFn = void* (*)(void*, const char*);
using TakeWeaponFn = void (*)(void*, void*);
using LookTargetFn = void (*)(void*, const Vec3*, float, float, float);
using IdealYawFn = void (*)(void*, const Vec3*);
using NamedSettingsFn = void (*)(void*, const char*);
using FindSettingsFn = int (*)(const char*);
using MoveAndShootFn = bool (*)(void*, bool);
using TryStartMoveFn = bool (*)(void*, bool);
constexpr int kOverlayHolds = 2; // the overlay's state while it neither aims nor fires
using SetActivityFn = void (*)(void*, int);
using HasPoseFn = bool (*)(void*, int, int);

class ActuationModule final : public Module, public EngineHands
{
  public:
    bool load(Host& host) override;
    void unload() override;
    void configure(Host& host) override;
    void level_start(Host& host) override;
    bool leaves_alone(void* npc) override;
    void decision(Host& host, void* npc, const Snapshot& snapshot) override;
    void removed(void* npc) override;
    void tick(Host& host, double now) override;
    void* selected(Host& host, void* npc, void* record, int id, const char* selector) override;
    void event(Host& host, const Event& event) override;

    bool manages(Handle npc) const override;
    bool bears_arms(Handle npc) const override;
    bool mechanical(Handle npc) const override;
    void report(const std::string& line) const override;
    bool type_flag(Handle npc, const std::string& name, bool& out) const override;
    bool body(Handle who, BodyFacts& out) const override;
    bool weapon(Handle npc, WeaponFacts& out) const override;
    bool start_leg(Handle npc, const LegRequest& leg) override;
    bool end_leg(Handle npc) override;
    void leg_over(Handle npc) override;
    bool leg_facts(Handle npc, LegFacts& out) const override;
    bool reselect(Handle npc) override;
    bool knows_schedule(std::string_view name) const override;
    bool knows_condition(std::string_view name) const override;
    bool raise(Handle npc, std::string_view condition) override;
    bool swap_condition(Handle npc, std::string_view from, std::string_view to) override;
    void keep_clip(Handle npc) override;
    bool think_at(Handle npc, double time) override;
    bool allow_shoot(Handle npc, bool on) override;
    bool shots(Handle npc, ShotState& out) const override;
    bool set_next_shot(Handle npc, double time) override;
    bool continue_burst(Handle npc, int shots_left) override;
    bool end_burst(Handle npc) override;
    std::string model(Handle npc) const override;
    bool each_sequence(Handle entity, const std::function<bool(int index, const char* name)>& take) const override;
    void sequences(Handle npc, const ClipSettings& settings, std::vector<ModelSequence>& out) const override;
    bool pose(Handle npc, const ModelClip* clip, bool moving) override;
    bool play_clip(Handle npc, const ModelClip& clip, const double* yaw) override;
    bool place_clip(Handle npc, const ModelClip& clip, const Vec3& at, double yaw) override;
    bool clip_begins(Handle npc, const std::string& name, Vec3& offset, double& turn) const override;
    bool clip_carries(Handle npc, const std::string& name, double seconds, Vec3& out) const override;
    bool clip_lowest(Handle npc, const std::string& name, const std::string& point, double step,
                     double& share) const override;
    bool way_clear(const Vec3& from, const Vec3& to) const override;
    bool play_at(void* npc, int number, const Vec3& at, const Vec3& angles, double blend = 0);
    bool stop_clip(Handle npc) override;
    bool clip_facts(Handle who, std::vector<ClipFacts>& out) const override;
    std::string current_clip(Handle who) const override;
    int free_layers(Handle npc) const override;
    int play_layer(Handle npc, const std::string& sequence, double weight, double fade, bool holds) override;
    bool stop_layer(Handle npc, int layer, const std::string& sequence, double fade) override;
    bool layer_plays(Handle npc, int layer, const std::string& sequence) const override;
    bool drop_layer(Handle npc, int layer, const std::string& sequence) override;
    bool is_body(Handle who) const override;
    bool pose_body(Handle body, const std::string& sequence, const Vec3& at, double yaw, double until) override;
    bool script_event(const std::string& job, const Event& facts) override;
    bool set_present_health(Handle npc, int health) override;
    double skip_ahead(Handle npc, double seconds) override;
    void begin_fade(Handle npc) override;
    bool follow_ended_clip(Handle npc) override;
    void hurry_fades(Handle npc, double seconds) override;
    bool clip_runs(Handle npc) const override;
    bool signal_clip(Handle npc, std::string_view activity, ModelSequence& out) const override;
    bool listed_signal(Handle npc, std::string_view use, ModelSequence& out) const override;
    bool endangered(Handle npc) const override;
    bool can_fight_moving(Handle npc) const override;
    bool enemy_distance(Handle npc, double& out) const override;
    bool keep_running(Handle npc) override;
    double clip_seconds(Handle npc, std::string_view name) const override;
    double clip_gives_way(Handle npc, std::string_view name) const override;
    bool script_job(const std::string& job, Handle npc, Handle subject, const Vec3* at, double on) override;
    void friends(Handle npc, std::vector<LaneBody>& out) const override;
    void players(std::vector<Handle>& out) const override;
    int clip_number(Handle npc, std::string_view name) const override
    {
        void* const body = npc_of(npc);
        return body ? number_of(body, name) : -1;
    }
    bool relaxed(Handle npc) const override;
    bool threatened(Handle npc) const override;
    bool signals(Handle npc) const override;
    std::uint64_t squad(Handle npc) const override;
    bool corner(Handle npc, CornerTurn::Input& out) const override;
    Handle carrier(Handle weapon) const override;
    bool aim_throw(Handle npc, const Vec3* at, Handle weapon, std::string& error) override;
    float throw_stamp(Handle npc) const override;
    bool at_corner_step(Handle npc) const override;
    CornerStep corner_step(int schedule) const override;
    int corner_instead(Handle npc, CornerStep step) override;
    void end_throw(Handle who);
    bool set_enemy(Handle npc, Handle target, std::string& error) override;
    bool set_health(Handle npc, int most, std::string& error) override;
    bool set_shield(Handle npc, int most, std::string& error) override;
    bool give_weapon(Handle npc, const std::string& name, std::string& error) override;
    bool fits(Handle npc, const std::string& name, std::string& error) const override;
    bool set_model(Handle npc, const std::string& name, std::string& error) override;
    bool set_ai_settings(Handle npc, const std::string& name, std::string& error) override;
    bool has_ai_settings(const std::string& name) const override;
    std::string ai_settings_model(const std::string& name) const override;
    bool ai_types(std::vector<AiType>& out) const override;
    bool model_loaded(const std::string& model) const override;
    bool look(Handle npc, const Vec3& at, double seconds) override;
    bool turn_to(Handle npc, const Vec3& at) override;
    bool visible_part(const Vec3& eye, Handle target, Vec3& out, double& share) const override;
    bool free_length(const Vec3& from, const Vec3& to, double& out) const override;
    bool throw_plan(Handle npc, const Vec3& at, spatial::Throw& out) const override;
    bool seen_weapon(Handle npc, Handle enemy, std::string& name) const override;
    bool named_weapon(std::string_view name, WeaponFacts& out) const override;
    bool heavy_armor(Handle who) const override;
    bool follows_player(Handle who) const override;

  private:
    struct Throw
    {
        Vec3 at;
        bool started = false;
        Handle weapon = kNoHandle; // not his own, only for this throw
        Handle own = kNoHandle;    // what he gets back
    };

    // Offsets of the fields, all of the sizes the code reads.
    struct Offsets
    {
        std::uint32_t handle = 0, origin = 0, team = 0, velocity = 0, view_offset = 0, angles = 0, health = 0,
                      max_health = 0, model_name = 0;
        std::uint32_t connected = 0;
        std::uint32_t state = 0, conditions = 0, flags = 0, enemy = 0, navigator = 0, squad = 0, settings_index = 0;
        std::uint32_t active_weapon = 0, shots_left = 0, burst_min = 0, burst_max = 0, next_shot = 0, rest_min = 0,
                      rest_max = 0, resting = 0, allow_shoot = 0, crouching = 0, aim_direction = 0, aim_valid = 0,
                      miss_time = 0, scripted_anim = 0, grenade_weapon = 0, schedule = 0, schedule_id = 0, cycle = 0,
                      next_throw = 0, next_decision = 0, engage_min = 0, engage_max = 0;
        std::uint32_t nav_type = 0, path = 0, first_waypoint = 0, goal_type = 0, path_activity = 0;
        std::uint32_t way_position = 0, way_corner = 0, way_flags = 0, way_next = 0;
        std::uint32_t leg_arrived = 0, leg_goal = 0, leg_tolerance = 0, leg_point = 0;
        std::uint32_t clip = 0, clip_size = 0, fire_rate = 0, w_burst_min = 0, w_burst_max = 0, w_rest_min = 0,
                      w_rest_max = 0, range_max = 0, damage_near = 0, damage_far = 0, near_distance = 0,
                      far_distance = 0, w_engage_min = 0, w_engage_max = 0,
                      plain_damage_near = 0, plain_damage_far = 0, heavy_damage_near = 0, heavy_damage_far = 0,
                      plain_heavy_near = 0, plain_heavy_far = 0, plain_near_distance = 0,
                      plain_far_distance = 0, spread_low = 0, spread_high = 0, projectile_speed = 0,
                      gravity_scale = 0, compensates_gravity = 0, suppresses = 0, weapon_owner = 0;
        std::uint32_t asset_base = 0, plain_min = 0, plain_max = 0, low_min = 0, low_max = 0, high_min = 0,
                      high_max = 0;
        std::uint32_t list_items = 0, list_count = 0, max_clients = 0, allow_signals = 0, slot_entity = 0,
                      default_weapon = 0, mechanical = 0; // 0: this build does not tell
    };

    bool read_offsets(const Build& build);
    template <class Function> void take(Host& host, const char* site, Function& out)
    {
        out = reinterpret_cast<Function>(host.callable(site));
    }
    template <class Function> void hook(Host& host, const char* site, Function replacement, Function& original)
    {
        // The host keeps the address of `original` until unload, so it is passed itself, never a copy.
        host.subscribe(site, reinterpret_cast<void*>(replacement), reinterpret_cast<void**>(&original));
    }

    Handle handle_of(const void* entity) const
    {
        return entity ? read<Handle>(entity, at_.handle) : kNoHandle;
    }
    void* npc_of(Handle npc) const
    {
        return npc == kNoHandle ? nullptr : host_->npc(npc);
    }
    // A soldier, another NPC, or a body of the service "remains".
    void* animated(Handle who) const
    {
        void* const npc = npc_of(who);
        return npc || !is_body(who) ? npc : host_->entity(who);
    }
    // The clips of a model by the plain name in small letters, and as the game knows them by their number.
    struct ModelNames
    {
        std::vector<std::string> names;
        std::map<std::string, int, std::less<>> by_name;
        mutable std::map<int, double> lowest; // by number, asked for before
    };
    const ModelNames* names_of(void* entity) const;
    // The game's record of the model with this number, whether somebody wears it or not. Null: it has none.
    const void* model_record(void* models, int index) const;
    std::shared_ptr<const ModelFacts> model_facts(void* models, int index) const;
    void read_fit(Host& host);
    // -1 when the model has none of that name.
    int number_of(void* entity, std::string_view name) const;
    void read_layout(Host& host);
    void* behavior(void* npc) const;
    bool has_condition(const void* npc, int bit) const
    {
        const int held = read<unsigned char>(npc, at_.conditions + static_cast<std::size_t>(bit / 8));
        return ((held >> (bit % 8)) & 1) != 0;
    }
    void* weapon_of(const void* npc) const
    {
        const Handle held = read<Handle>(npc, at_.active_weapon);
        return held == kNoHandle ? nullptr : host_->entity(held);
    }
    template <class Function> Function virtual_at(void* object, std::int64_t offset) const
    {
        const auto* const table = read<const unsigned char*>(object, 0);
        return reinterpret_cast<Function>(read<void*>(table, static_cast<std::size_t>(offset)));
    }
    Vec3 eye_of(void* npc) const
    {
        Vec3 out;
        virtual_at<ShootPositionFn>(npc, shoot_position_)(npc, &out);
        return out;
    }
    // The game moves an NPC with his motor. The velocity of the entity itself stays 0 while he walks.
    Vec3 velocity_of(void* entity) const
    {
        Vec3 out = read<Vec3>(entity, at_.velocity);
        if (smoothed_velocity_ && host_->npc(handle_of(entity)) == entity)
            smoothed_velocity_(entity, &out);
        return out;
    }
    const void* globals() const
    {
        return read<const void*>(reinterpret_cast<const void*>(host_->image().base + globals_pointer_), 0);
    }
    double precision(void* npc, void* target) const;
    // `held` is a weapon, or a place before a weapon's data such that the same offsets fit. The clip is not read.
    WeaponFacts facts_of(const void* held) const;
    const ModelClip* relaxed_walk(void* npc) const;
    template <class Settings, class Read>
    bool file(Host& host, const char* name, bool known, Settings& settings, Read read_text);

    // The detours. Each of them runs outside the core's callbacks and so holds the plugin's lock itself.
    static void on_regulator(void* npc);
    static void on_fire(void* weapon, void* from, void* way, void* info);
    // A client foresees only the shots of its own player. A weapon file without an attack function for NPCs makes the
    // game call the one for players, which claims a foreseen shot, and the game ends the match over that.
    static Slot foreseen(void* weapon, Slot claimed);
    static void* on_bolt(void* weapon, void* from, void* way, float speed, Slot a, Slot b, Slot c, Slot predicted,
                         Slot d, Slot e, Slot f);
    static void* on_missile(void* weapon, Slot a, void* from, void* way, Slot b, Slot c, Slot d, Slot e,
                            Slot predicted, Slot f, Slot g, Slot h, Slot i);
    static void* on_grenade(void* weapon, void* from, void* way, float fuse, Slot a, Slot b, Slot c, Slot predicted,
                            Slot d);
    static void on_trajectory(void* npc, void* target, const Vec3* source, void* weapon, Vec3* out);
    static float on_precision(void* npc, void* target);
    static void on_parse(void* asset, void* keys, void* out, void* context);
    static bool on_mods(unsigned bits, void* asset, void* out, bool single, bool pve, unsigned extra);
    static int on_sequence(void* npc, int activity, const void* modifiers, int count);
    static int on_start_activity(void* npc);
    static int on_add_layer(void* npc, int sequence, bool ends_itself, int extra);
    static bool on_anim_event(void* npc, const void* event, int arg);
    bool takes_body(const void* npc, const void* event) const;
    bool keeps_bodies() const override
    {
        return anim_event_ != nullptr;
    }
    static void* on_corner(void* npc, float range);
    static const float* on_grenade_target(void* npc);
    static bool on_move_and_shoot(void* overlay, bool strict);
    static bool on_try_start_move(void* npc, bool turns_only);
    static int on_stance_activity(void* npc, int activity);
    static void on_movement_activity(void* navigator, int activity);
    int way_activity(void* npc, int activity) const;
    bool starts_plain(const void* npc) const;
    static void on_rewind(void* all, void* entity, void* older, void* newer, void* kept, float share);
    static void on_restore(void* all, void* entity, void* track, void* kept, void* changed);
    void read_fighting(const FightingLegSettings& rule);
    void watch_hits();
    void tell_hit_rules();
    static ActuationModule* self;

    Host* host_ = nullptr;
    std::unique_ptr<ActuationCore> core_;
    Offsets at_;
    std::string missing_;
    mutable std::map<Handle, void*> behaviors_;
    std::map<Handle, Throw> throws_;
    std::map<int, CornerStep> corner_steps_; // by the game's number of the schedule
    int corner_first_[std::size(kCornerSteps)] = {-1, -1, -1, -1, -1, -1}; // of each step, below 0: none
    std::set<Handle> out_; // stepped out from a corner and not back yet
    int throw_schedule_ = -1; // the game's number of the grenade schedule
    std::set<std::string> told_captain_; // what a captain did not get, each reason is logged once
    const Field* max_shield_ = nullptr;
    const Field* shield_ = nullptr;
    const Field* motor_ = nullptr;
    std::int64_t look_slot_ = 0;
    std::set<const void*> repaired_; // weapon assets the burst rule holds for

    std::uint32_t globals_pointer_ = 0, entity_list_ = 0, entity_stride_ = 0, ai_list_ = 0, ai_settings_ = 0,
                  ai_settings_stride_ = 0;
    std::int64_t idle_ = 0, scripted_ = 0, dead_ = 0, disconnected_ = 0, signals_flag_ = 0, pain_flag_ = 0, corner_flag_ = 0,
                 corner_goal_ = 0, shoot_position_ = 0, walk_casual_ = 0, walk_ = 0, start_move_ = 0, start_walk_ = 0,
                 shot_standard_ = 0, shot_gravity_ = 0;
    std::vector<std::int64_t> traverse_;
    int hurt_light_ = -1, hurt_heavy_ = -1, in_danger_ = -1, danger_area_ = -1;
    const Field* modifiers_ = nullptr;
    const Field* modifier_count_ = nullptr;
    std::set<std::string> told_signals_;
    bool fire_known_ = false, clips_known_ = false, settings_known_ = false, captain_known_ = false;

    GetBehaviorFn get_behavior_ = nullptr;
    OnBehaviorFn clear_point_ = nullptr;
    SetPointFn set_point_ = nullptr;
    SetFloatFn set_goal_radius_ = nullptr, set_fight_radius_ = nullptr, set_tolerance_ = nullptr;
    struct Tolerance
    {
        float before = 0; // what a script had set
        float ours = 0;
    };
    std::map<Handle, Tolerance> tolerances_; // of those on a leg
    NextThinkFn next_think_ = nullptr;
    SequenceSecondsFn sequence_seconds_ = nullptr;
    SequenceNameFn sequence_name_ = nullptr;
    std::int64_t animating_slot_ = 0; // of the game's own question whether an entity is animated, 0 not known
    OnNpcFn anim_stop_ = nullptr, clear_idle_ = nullptr, clear_move_ = nullptr;
    NamedClipFn anim_play_ = nullptr, set_idle_ = nullptr, set_move_ = nullptr;
    PlacedClipFn placed_play_ = nullptr;
    ClipStartFn clip_start_ = nullptr;
    PlantingFn plant_ = nullptr;
    ClipAttachmentFn clip_attachment_ = nullptr;
    std::int64_t attachment_slot_ = 0;
    const Field* clip_fade_out_ = nullptr;
    InterruptibleFn interruptible_ = nullptr;
    ActivityIdFn activity_id_ = nullptr;
    TranslateFn translate_ = nullptr;
    StanceActivityFn stance_activity_ = nullptr;
    SmoothedVelocityFn smoothed_velocity_ = nullptr;
    std::int64_t idle_casual_ = -1, idle_combat_ = -1;
    ShotDirectionFn shot_direction_ = nullptr;
    KeyFindFn key_find_ = nullptr;
    CanThrowFn can_throw_ = nullptr;
    SetEnemyFn set_enemy_ = nullptr;
    SetNumberFn set_max_health_ = nullptr, set_health_ = nullptr, set_shield_health_ = nullptr;
    FindWeaponFn find_weapon_ = nullptr;
    GiveWeaponFn give_weapon_ = nullptr;
    SetModelFn set_model_ = nullptr;
    std::uint32_t model_info_ = 0;
    std::int64_t model_index_slot_ = 0;
    std::int64_t armor_slot_ = 0; // of the game's own question for the armor of anybody
    std::int64_t heavy_ = 0;
    const Field* model_index_ = nullptr;
    const Field* type_model_ = nullptr;
    std::uint32_t ai_settings_count_ = 0;
    // The letters of AiType in the game's record, in the order of its members.
    std::array<const Field*, 5> type_words_{};
    std::array<const Field*, 2> type_flags_{};
    const Field* idle_sequence_ = nullptr;
    const Field* move_sequence_ = nullptr;
    const Field* path_ = nullptr;
    HoldWeaponFn hold_weapon_ = nullptr;
    FreeSlotFn free_slot_ = nullptr;
    FollowBehaviorFn follow_behavior_ = nullptr;
    const Field* follow_on_ = nullptr;
    const Field* follow_target_ = nullptr;
    CarriedWeaponFn carried_weapon_ = nullptr;
    TakeWeaponFn take_weapon_ = nullptr;
    const Field* inventory_ = nullptr;
    const Field* weapons_ = nullptr;   // the main ones he carries, by slot
    const Field* slot_kind_ = nullptr; // of a weapon's data
    std::int64_t heavy_slot_kind_ = 0, heavy_slot_ = 0;
    LookTargetFn add_look_ = nullptr;
    IdealYawFn ideal_yaw_ = nullptr;
    NamedSettingsFn set_ai_settings_ = nullptr;
    FindSettingsFn find_ai_settings_ = nullptr;

    OnNpcFn regulator_ = nullptr;
    FireShotFn fire_ = nullptr;
    BoltFn bolt_ = nullptr;
    MissileFn missile_ = nullptr;
    GrenadeFn grenade_ = nullptr;
    TrajectoryFn trajectory_ = nullptr;
    PrecisionFn precision_ = nullptr;
    ParseWeaponFn parse_ = nullptr;
    ModdedSettingsFn mods_ = nullptr;
    WeightedSequenceFn sequence_ = nullptr;
    ActivityFn start_activity_ = nullptr;
    PatrolCornerFn corner_ = nullptr;
    GrenadeTargetFn grenade_target_ = nullptr;

    // Facing and firing while he moves.
    MoveAndShootFn move_and_shoot_ = nullptr;
    TryStartMoveFn try_start_move_ = nullptr;
    const Field* faces_to_start_ = nullptr; // the cosine of the game's widest angle to the enemy for such a start
    const Field* start_plays_ = nullptr;
    const Field* overlay_state_ = nullptr;
    const Field* overlay_until_ = nullptr;
    const void* starting_ = nullptr; // the game picks the start clip of this NPC right now
    bool started_plain_ = false;
    std::ptrdiff_t overlay_at_ = 0; // of an NPC
    std::vector<Handle> plain_starts_; // they began with their back or side to the enemy
    SetActivityFn set_movement_activity_ = nullptr;
    const Field* enemy_distance_ = nullptr;
    const Field* overlay_outer_ = nullptr;
    int backward_ = -1, fight_run_ = -1; // activities by the names of actuation.json
    std::string backward_name_;
    std::vector<int> sprints_;
    FightingLegSettings fighting_rule_;
    // The clip he moves with has to show the way he moves.
    struct WayGroup
    {
        int blend = -1;
        std::vector<int> clips;
    };
    SetActivityFn movement_activity_ = nullptr; // the game's own, behind the hook
    HasPoseFn has_pose_ = nullptr;
    const Field* navigator_outer_ = nullptr;
    const Field* way_pose_ = nullptr; // of an NPC: the pose parameter the game turns his legs into the way with
    WayClipSettings way_rule_;
    std::vector<WayGroup> way_groups_; // activities by the names of actuation.json
    bool fighting_due_ = false; // the names have to be looked up
    bool told_fighting_ = false;

    // The body turns with the clip it moves in.
    const Field* local_angles_ = nullptr;

    // What the models say of their clips, and the clips on top of others.
    ClipLayout layout_;
    bool layout_known_ = false;
    std::uint32_t model_bones_ = 0, model_shared_ = 0, shared_groups_ = 0, shared_layers_ = 0, group_first_layer_ = 0,
                  group_size_ = 0;
    mutable std::map<std::string, ModelNames, std::less<>> names_; // by model

    // What a model must have to take the place of another.
    HitBoxLayout hit_boxes_;
    bool fit_known_ = false;
    std::uint32_t own_clip_count_ = 0, shared_clip_count_ = 0;
    std::int64_t model_by_index_slot_ = 0, model_record_slot_ = 0, shared_model_slot_ = 0, activities_ = 0;
    mutable std::map<int, std::shared_ptr<const ModelFacts>> model_facts_; // by number of the model
    mutable bool fit_doubt_told_ = false;
    ModelHeaderFn model_header_ = nullptr;
    ClipRecordFn clip_record_ = nullptr;
    ClipLengthFn clip_length_ = nullptr;
    ClipMovementFn clip_movement_ = nullptr;
    AddLayerFn add_layer_ = nullptr;
    OnLayerFn latch_layer_ = nullptr;
    WeighLayerFn weigh_layer_ = nullptr;
    RemoveLayerFn remove_layer_ = nullptr;
    DropLayerFn drop_layer_ = nullptr;
    AddLayerFn game_layer_ = nullptr; // past the detour
    AnimEventFn anim_event_ = nullptr; // the same
    const Field* life_state_ = nullptr;
    const Field* event_id_ = nullptr;
    const Field* event_short_id_ = nullptr;
    const Field* event_flags_ = nullptr;
    std::int64_t alive_ = 0, short_id_ = 0, ragdoll_ = 0;
    const Field* sequence_now_ = nullptr;
    StartTimeFn start_time_ = nullptr;
    BeginBlendFn begin_blend_ = nullptr;
    const Field* transition_ = nullptr;
    const Field* blends_off_ = nullptr;
    const Field* blend_flags_ = nullptr;
    const Field* idle_tick_ = nullptr;
    std::int64_t blend_skips_ = 0;
    // The game puts everybody back to where a shooter saw him, for the time of the shot.
    RewindFn rewind_ = nullptr;
    RestoreFn restore_ = nullptr;
    const Field* restarts_ = nullptr;
    // What still fades out under the clip of a body.
    const Field* fades_ = nullptr;
    const Field* fade_count_ = nullptr;
    const Field* fade_active_ = nullptr;
    const Field* fade_seconds_ = nullptr;
    std::uint32_t fade_stride_ = 0;
    std::int64_t fades_most_ = 0;
    const Field* layer_count_ = nullptr;
    const Field* layer_active_ = nullptr;
    const Field* layer_sequence_ = nullptr;
    const Field* layer_fade_in_ = nullptr;
    const Field* layer_fade_out_ = nullptr;

    ScriptBridge* script_ = nullptr;
    std::set<Handle> hits_watched_;
    bool hit_rules_told_ = false;
};

ActuationModule* ActuationModule::self = nullptr;

bool ActuationModule::read_offsets(const Build& build)
{
    missing_.clear();
    const auto lack = [this](const char* name) {
        missing_ += missing_.empty() ? "" : ", ";
        missing_ += name;
    };
    struct Row
    {
        const char* name;
        std::uint32_t size;
        std::uint32_t* out;
    };
    Offsets& o = at_;
    for (const Row& row : std::initializer_list<Row>{
             {"entity.handle", 4, &o.handle},
             {"entity.origin", 12, &o.origin},
             {"entity.team", 4, &o.team},
             {"entity.velocity", 12, &o.velocity},
             {"entity.view_offset", 12, &o.view_offset},
             {"entity.angles", 12, &o.angles},
             {"entity.health", 4, &o.health},
             {"entity.model_name", 8, &o.model_name},
             {"player.connected", 4, &o.connected},
             {"npc.max_health", 4, &o.max_health},
             {"npc.state", 4, &o.state},
             {"npc.conditions", 12, &o.conditions},
             {"npc.flags", 4, &o.flags},
             {"npc.enemy", 4, &o.enemy},
             {"npc.navigator", 8, &o.navigator},
             {"npc.squad", 8, &o.squad},
             {"npc.settings_index", 4, &o.settings_index},
             {"npc.active_weapon", 4, &o.active_weapon},
             {"npc.shots_left", 4, &o.shots_left},
             {"npc.burst_min", 4, &o.burst_min},
             {"npc.burst_max", 4, &o.burst_max},
             {"npc.next_shot", 4, &o.next_shot},
             {"npc.rest_min", 4, &o.rest_min},
             {"npc.rest_max", 4, &o.rest_max},
             {"npc.resting", 1, &o.resting},
             {"npc.allow_shoot", 1, &o.allow_shoot},
             {"npc.crouching", 1, &o.crouching},
             {"npc.aim_direction", 12, &o.aim_direction},
             {"npc.aim_valid", 1, &o.aim_valid},
             {"npc.miss_time", 4, &o.miss_time},
             {"npc.scripted_anim", 1, &o.scripted_anim},
             {"npc.grenade_weapon", 8, &o.grenade_weapon},
             {"npc.schedule", 8, &o.schedule},
             {"schedule.id", 4, &o.schedule_id},
             {"npc.cycle", 4, &o.cycle},
             {"npc.next_throw", 4, &o.next_throw},
             {"npc.next_decision", 4, &o.next_decision},
             {"npc.engage_min", 4, &o.engage_min},
             {"npc.engage_max", 4, &o.engage_max},
             {"navigator.nav_type", 4, &o.nav_type},
             {"navigator.path", 8, &o.path},
             {"path.first_waypoint", 8, &o.first_waypoint},
             {"path.goal_type", 4, &o.goal_type},
             {"path.activity", 4, &o.path_activity},
             {"waypoint.position", 12, &o.way_position},
             {"waypoint.corner", 4, &o.way_corner},
             {"waypoint.flags", 4, &o.way_flags},
             {"waypoint.next", 8, &o.way_next},
             {"assault.arrived", 1, &o.leg_arrived},
             {"assault.has_goal", 1, &o.leg_goal},
             {"assault.arrival_tolerance", 4, &o.leg_tolerance},
             {"assault.point", 12, &o.leg_point},
             {"weapon.clip", 4, &o.clip},
             {"weapon.clip_size", 4, &o.clip_size},
             {"weapon.fire_rate", 4, &o.fire_rate},
             {"weapon.burst_min", 4, &o.w_burst_min},
             {"weapon.burst_max", 4, &o.w_burst_max},
             {"weapon.rest_min", 4, &o.w_rest_min},
             {"weapon.rest_max", 4, &o.w_rest_max},
             {"weapon.engage_min", 4, &o.w_engage_min},
             {"weapon.engage_max", 4, &o.w_engage_max},
             {"weapon.range_max", 4, &o.range_max},
             {"weapon.damage_near", 4, &o.damage_near},
             {"weapon.damage_far", 4, &o.damage_far},
             {"weapon.near_distance", 4, &o.near_distance},
             {"weapon.far_distance", 4, &o.far_distance},
             {"weapon.plain_damage_near", 4, &o.plain_damage_near},
             {"weapon.plain_damage_far", 4, &o.plain_damage_far},
             {"weapon.heavy_damage_near", 4, &o.heavy_damage_near},
             {"weapon.heavy_damage_far", 4, &o.heavy_damage_far},
             {"weapon.plain_heavy_damage_near", 4, &o.plain_heavy_near},
             {"weapon.plain_heavy_damage_far", 4, &o.plain_heavy_far},
             {"weapon.plain_near_distance", 4, &o.plain_near_distance},
             {"weapon.plain_far_distance", 4, &o.plain_far_distance},
             {"weapon.spread_low", 4, &o.spread_low},
             {"weapon.spread_high", 4, &o.spread_high},
             {"weapon.projectile_speed", 4, &o.projectile_speed},
             {"weapon.gravity_scale", 4, &o.gravity_scale},
             {"weapon.compensates_gravity", 1, &o.compensates_gravity},
             {"weapon.suppresses", 1, &o.suppresses},
             {"weapon.owner", 4, &o.weapon_owner},
             {"weapon_asset.base", 0, &o.asset_base},
             {"weapon_settings.plain_min", 4, &o.plain_min},
             {"weapon_settings.plain_max", 4, &o.plain_max},
             {"weapon_settings.low_min", 4, &o.low_min},
             {"weapon_settings.low_max", 4, &o.low_max},
             {"weapon_settings.high_min", 4, &o.high_min},
             {"weapon_settings.high_max", 4, &o.high_max},
             {"ai_list.items", 8, &o.list_items},
             {"ai_list.count", 4, &o.list_count},
             {"globals.max_clients", 4, &o.max_clients},
             {"ai_settings.allow_signals", 1, &o.allow_signals},
             {"entity_entry.entity", 8, &o.slot_entity}})
    {
        const Field* const field = build.field(row.name);
        if (field && field->size == row.size)
            *row.out = field->at;
        else
            lack(row.name);
    }
    if (const Field* const own = build.field("ai_settings.default_weapon"))
        o.default_weapon = own->at;
    if (const Field* const machine = build.field("ai_settings.mechanical"); machine && machine->size == 1)
        o.mechanical = machine->at;
    else
        plugin::warn("actuation: the bindings lack ai_settings.mechanical, so machines are treated like men");
    for (const auto& [name, out] : std::initializer_list<std::pair<const char*, std::uint32_t*>>{
             {"globals_pointer", &globals_pointer_},
             {"entity_list", &entity_list_},
             {"ai_list", &ai_list_},
             {"ai_settings", &ai_settings_}})
        if (!build.global(name, *out))
            lack(name);
    for (const auto& [name, out] : std::initializer_list<std::pair<const char*, std::uint32_t*>>{
             {"entity_entry", &entity_stride_}, {"ai_settings", &ai_settings_stride_}})
        if (!build.size(name, *out))
            lack(name);
    for (const auto& [name, out] : std::initializer_list<std::pair<const char*, std::int64_t*>>{
             {"state.idle", &idle_},
             {"state.script", &scripted_},
             {"state.dead", &dead_},
             {"player.disconnected", &disconnected_},
             {"npc_flag.signals", &signals_flag_},
             {"npc_flag.pain_in_scripted_anim", &pain_flag_},
             {"waypoint_flag.path_corner", &corner_flag_},
             {"goal_type.path_corner", &corner_goal_},
             {"vtable.shoot_position", &shoot_position_},
             {"vtable.armor_type", &armor_slot_},
             {"armor.heavy", &heavy_},
             {"activity.walk_casual", &walk_casual_},
             {"activity.walk", &walk_},
             {"activity.start_move", &start_move_},
             {"activity.start_walk", &start_walk_},
             {"shot_flag.standard", &shot_standard_},
             {"shot_flag.gravity", &shot_gravity_}})
        if (!build.value(name, *out))
            lack(name);
    // Without it only the animations of scripts cannot be looked up.
    if (!build.value("entity_slot.animating", animating_slot_))
        plugin::warn("actuation: the bindings lack entity_slot.animating, scripts cannot look up animations");
    if (const std::vector<std::int64_t>* const kinds = build.list("nav_type.traverse"))
        traverse_ = *kinds;
    else
        lack("nav_type.traverse");
    hurt_light_ = build.condition("LIGHT_DAMAGE");
    hurt_heavy_ = build.condition("HEAVY_DAMAGE");
    in_danger_ = build.condition("IN_DANGER");
    danger_area_ = build.condition("INSIDE_DANGEROUS_AREA");
    return missing_.empty();
}

bool ActuationModule::load(Host& host)
{
    if (!host.decisions() || !host.entities() || !host.ticks())
    {
        plugin::warn("actuation: needs decision events, entities and ticks, 1 of them is off");
        return false;
    }
    if (!read_offsets(host.build()))
    {
        plugin::warn("actuation: the bindings lack %s", missing_.c_str());
        return false;
    }
    host_ = &host;
    take(host, "get_assault_behavior", get_behavior_);
    if (!get_behavior_)
    {
        plugin::warn("actuation: the game's assault behavior cannot be asked for, so no soldier can be steered");
        return false;
    }
    self = this;
    take(host, "assault_point_native", set_point_);
    take(host, "clear_assault_point", clear_point_);
    take(host, "assault_goal_radius", set_goal_radius_);
    take(host, "assault_arrival_tolerance", set_tolerance_);
    take(host, "assault_fight_radius", set_fight_radius_);
    take(host, "set_next_think", next_think_);
    take(host, "sequence_seconds", sequence_seconds_);
    take(host, "sequence_name", sequence_name_);
    take(host, "anim_stop", anim_stop_);
    take(host, "anim_play", anim_play_);
    take(host, "scripted_play", placed_play_);
    take(host, "clip_start", clip_start_);
    if (!clip_start_)
        plugin::warn("actuation: where a clip begins cannot be asked in this game build, so nobody is turned by one");
    take(host, "anim_enable_planting", plant_);
    if (!plant_)
        plugin::warn("actuation: clips are not stopped by walls, this game build lacks the call");
    take(host, "clip_attachment", clip_attachment_);
    if (!clip_attachment_ || !host.build().value("vtable.lookup_attachment", attachment_slot_))
    {
        clip_attachment_ = nullptr;
        plugin::warn("actuation: which clips lay a soldier down cannot be measured in this game build");
    }
    take(host, "set_idle_anim", set_idle_);
    take(host, "clear_idle_anim", clear_idle_);
    take(host, "set_move_anim", set_move_);
    take(host, "clear_move_anim", clear_move_);
    take(host, "is_interruptable", interruptible_);
    take(host, "activity_by_name", activity_id_);
    take(host, "translate_activity", translate_);
    take(host, "smoothed_velocity", smoothed_velocity_);
    if (!smoothed_velocity_)
        plugin::warn("actuation: soldiers on their way count as standing, this game build lacks the call");
    if (host.build().value("activity.idle_casual", idle_casual_) &&
        host.build().value("activity.idle_combat", idle_combat_))
        hook(host, "stance_activity", &on_stance_activity, stance_activity_);
    if (!stance_activity_)
        plugin::warn("actuation: after a clip a soldier in a fight may stand at ease for a moment, this game build "
                     "lacks the call");
    modifiers_ = host.build().field("npc.activity_modifiers");
    take(host, "compute_shot_direction", shot_direction_);
    take(host, "key_values_find", key_find_);
    take(host, "can_throw_grenade", can_throw_);
    take(host, "script_set_enemy", set_enemy_);
    take(host, "set_max_health", set_max_health_);
    take(host, "set_health", set_health_);
    take(host, "set_shield_health", set_shield_health_);
    take(host, "find_weapon_info", find_weapon_);
    take(host, "npc_give_weapon", give_weapon_);
    take(host, "set_active_weapon_by_name", hold_weapon_);
    take(host, "free_weapon_slot", free_slot_);
    take(host, "npc_follow_behavior", follow_behavior_);
    follow_on_ = host.build().field("follow.enabled");
    follow_target_ = host.build().field("follow.target");
    take(host, "carried_weapon_by_name", carried_weapon_);
    take(host, "take_weapon", take_weapon_);
    inventory_ = host.build().field("character.inventory");
    weapons_ = host.build().field("character.weapons");
    slot_kind_ = host.build().field("weapon_info.slot_kind");
    if (!host.build().value("weapon_slot.heavy_kind", heavy_slot_kind_) ||
        !host.build().value("weapon_slot.heavy", heavy_slot_) || !slot_kind_ || slot_kind_->size != sizeof(int))
        slot_kind_ = nullptr;
    take(host, "set_model", set_model_);
    model_index_ = host.build().field("entity.model_index");
    type_model_ = host.build().field("ai_settings.default_model");
    type_words_ = {host.build().field("ai_settings.name"), host.build().field("ai_settings.base_class"),
                   host.build().field("ai_settings.title"), type_model_, host.build().field("ai_settings.default_weapon")};
    type_flags_ = {host.build().field("ai_settings.mechanical"), host.build().field("ai_settings.non_combat")};
    const auto lacks = [](const Field* field) { return !field; };
    if (!host.build().global("ai_settings_count", ai_settings_count_) ||
        std::any_of(type_words_.begin(), type_words_.end(), lacks) ||
        std::any_of(type_flags_.begin(), type_flags_.end(), lacks))
    {
        ai_settings_count_ = 0;
        plugin::warn("actuation: the bindings lack a part of ai_settings, scripts cannot list the kinds of NPC");
    }
    idle_sequence_ = host.build().field("npc.idle_sequence");
    move_sequence_ = host.build().field("path.move_sequence");
    path_ = host.build().field("navigator.path");
    if (!host.build().global("model_info", model_info_) ||
        !host.build().value("vtable.model_index", model_index_slot_) || !model_index_ ||
        model_index_->size != sizeof(short) || !idle_sequence_ || idle_sequence_->size != sizeof(int) ||
        !move_sequence_ || move_sequence_->size != sizeof(int) || !path_ || !sequence_name_ || !set_idle_ ||
        !clear_idle_ || !set_move_ || !clear_move_)
        set_model_ = nullptr;
    take(host, "add_look_target", add_look_);
    take(host, "set_ideal_yaw", ideal_yaw_);
    take(host, "set_ai_settings", set_ai_settings_);
    take(host, "find_ai_settings", find_ai_settings_);
    motor_ = host.build().field("npc.motor");
    if (motor_ && motor_->size != sizeof(void*))
        motor_ = nullptr;
    if (!host.build().value("vtable.add_look_target", look_slot_))
        look_slot_ = 0;
    if (!add_look_ || look_slot_ == 0)
        plugin::warn("actuation: soldiers cannot turn their heads to a place, this game build lacks the call");
    if (!ideal_yaw_ || !motor_)
        plugin::warn("actuation: soldiers cannot turn to a watched place, this game build lacks the call");
    // Only the captain needs these, so nothing else stops without them.
    const auto whole_number = [&host](const char* name) {
        const Field* const field = host.build().field(name);
        return field && field->size == sizeof(int) ? field : nullptr;
    };
    modifier_count_ = whole_number("npc.activity_modifier_count");
    max_shield_ = whole_number("npc.max_shield");
    shield_ = whole_number("npc.shield");

    hook(host, "update_shot_regulator", &on_regulator, regulator_);
    hook(host, "npc_fire_shot", &on_fire, fire_);
    hook(host, "fire_weapon_bolt", &on_bolt, bolt_);
    hook(host, "fire_weapon_missile", &on_missile, missile_);
    hook(host, "fire_weapon_grenade", &on_grenade, grenade_);
    hook(host, "shot_precision", &on_precision, precision_);
    if (shot_direction_ && precision_)
        hook(host, "shoot_trajectory", &on_trajectory, trajectory_);
    if (key_find_)
        hook(host, "parse_weapon_settings", &on_parse, parse_);
    if (parse_)
        hook(host, "compute_modded_settings", &on_mods, mods_);
    hook(host, "weighted_sequence", &on_sequence, sequence_);
    if (sequence_)
        hook(host, "move_start_activity", &on_start_activity, start_activity_);
    hook(host, "resolve_patrol_corner", &on_corner, corner_);
    hook(host, "grenade_target", &on_grenade_target, grenade_target_);
    take(host, "set_movement_activity", set_movement_activity_);
    enemy_distance_ = host.build().field("npc.enemy_distance");
    if (enemy_distance_ && enemy_distance_->size != sizeof(float))
        enemy_distance_ = nullptr;
    overlay_outer_ = host.build().field("move_shoot_overlay.outer");
    if (overlay_outer_ && overlay_outer_->size != sizeof(void*))
        overlay_outer_ = nullptr;
    if (enemy_distance_ && overlay_outer_)
        hook(host, "can_move_and_shoot", &on_move_and_shoot, move_and_shoot_);
    const auto start_field = [&host](const char* name, std::uint32_t size) {
        const Field* const field = host.build().field(name);
        return field && field->size == size ? field : nullptr;
    };
    faces_to_start_ = start_field("ai_settings.aim_angle_forward_cos", sizeof(float));
    start_plays_ = start_field("navigator.transition", sizeof(int));
    overlay_state_ = start_field("move_shoot_overlay.state", sizeof(int));
    overlay_until_ = start_field("move_shoot_overlay.until", sizeof(float));
    if (move_and_shoot_ && faces_to_start_ && start_plays_ && overlay_state_ && overlay_until_)
        hook(host, "try_start_move", &on_try_start_move, try_start_move_);
    take(host, "has_pose_parameter", has_pose_);
    navigator_outer_ = start_field("navigator.outer", sizeof(void*));
    way_pose_ = start_field("npc.move_yaw_parameter", sizeof(int));
    if (has_pose_ && navigator_outer_ && way_pose_ && sequence_)
        hook(host, "set_movement_activity", &on_movement_activity, movement_activity_);
    if (!movement_activity_)
        plugin::warn("actuation: a soldier moves with a clip that goes 1 way before his body points there, this game "
                     "build lacks the calls");
    if (!try_start_move_)
        plugin::warn("actuation: a soldier who sets off with his side to the enemy gets no start clip, this game "
                     "build lacks the calls");
    local_angles_ = start_field("npc.local_angles", sizeof(Vec3));

    read_layout(host);

    if (!core_)
        core_ = std::make_unique<ActuationCore>(*this, host.kernel());
    core_->set_bullets_watched(fire_ != nullptr && at_.weapon_owner != 0);
    std::int64_t combat = 0;
    if (host.build().value("state.combat", combat))
        core_->set_combat_state(static_cast<int>(combat));
    core_->set_change([this](const std::string& name, std::string_view pointer, const Value& value,
                             std::string& error) { return host_->set_setting(name, pointer, value, error); });
    if (!fire_)
        plugin::warn("actuation: single bullets cannot be stopped in this game build, so no burst gets longer");
    if (!regulator_)
        plugin::warn("actuation: bursts keep the weapon's own length and rest");
    if (!trajectory_)
        plugin::warn("actuation: the aim model is off, the game's own spread stays");
    if (!parse_)
        plugin::warn("actuation: weapon files with only the plain burst keys are not repaired");
    if (!sequence_name_ || !sequence_seconds_)
        plugin::warn("actuation: the clips of a model cannot be read, so only the game's own clips play");
    if (!activity_id_ || !translate_ || !sequence_ || !modifiers_ || !modifier_count_)
        plugin::warn("actuation: a model cannot be asked for its hand signals, only the measured ones are shown");

    Problems problems;
    register_actuation(host.registry(), *core_, problems);
    for (const std::string& problem : problems)
        plugin::warn("actuation: %s", problem.c_str());
    host.provide("actuation", static_cast<Actuation*>(core_.get()));
    host.provide("clips", static_cast<ClipHands*>(core_.get()));
    return true;
}

void ActuationModule::read_fit(Host& host)
{
    const Build& build = host.build();
    fit_known_ = layout_known_ && model_index_ && model_index_slot_ && model_info_ && activity_id_;
    for (const auto& [name, out] : std::initializer_list<std::pair<const char*, std::uint32_t*>>{
             {"model_bones.hit_sets", &hit_boxes_.sets},
             {"model_bones.first_hit_set", &hit_boxes_.first_set},
             {"model_bones.clip_count", &own_clip_count_},
             {"shared_model.clip_count", &shared_clip_count_},
             {"hit_set.count", &hit_boxes_.boxes},
             {"hit_set.first", &hit_boxes_.first_box},
             {"hit_box.bone", &hit_boxes_.bone},
             {"hit_box.group", &hit_boxes_.group}})
    {
        const Field* const field = build.field(name);
        fit_known_ = fit_known_ && field && field->size == sizeof(int);
        if (field)
            *out = field->at;
    }
    fit_known_ = build.size("hit_set", hit_boxes_.set_size) && fit_known_;
    fit_known_ = build.size("hit_box", hit_boxes_.box_size) && fit_known_;
    fit_known_ = build.value("vtable.model_by_index", model_by_index_slot_) && fit_known_;
    fit_known_ = build.value("vtable.model_record", model_record_slot_) && fit_known_;
    fit_known_ = build.value("vtable.shared_model", shared_model_slot_) && fit_known_;
    fit_known_ = build.value("activity.count", activities_) && fit_known_;
    if (!fit_known_)
        plugin::warn("actuation: whether a model fits who gets it cannot be asked in this game build, so every loaded "
                     "one is given");
}

void ActuationModule::read_layout(Host& host)
{
    const Build& build = host.build();
    take(host, "model_header", model_header_);
    take(host, "clip_record", clip_record_);
    take(host, "clip_length", clip_length_);
    take(host, "clip_movement", clip_movement_);
    layout_known_ = model_header_ && clip_record_ && clip_length_ && sequence_name_;
    ClipLayout& o = layout_;
    for (const auto& [name, out] : std::initializer_list<std::pair<const char*, std::uint32_t*>>{
             {"clip_record.name", &o.name},
             {"clip_record.activity", &o.activity},
             {"clip_record.flags", &o.flags},
             {"clip_record.activity_weight", &o.activity_weight},
             {"clip_record.event_count", &o.event_count},
             {"clip_record.events", &o.events},
             {"clip_record.blends", &o.blends},
             {"clip_record.parameters", &o.parameters},
             {"clip_record.layer_count", &o.layer_count},
             {"clip_record.bone_weights", &o.bone_weights},
             {"clip_record.modifiers", &o.modifiers},
             {"clip_record.modifier_count", &o.modifier_count},
             {"clip_event.at", &o.event_at},
             {"clip_event.options", &o.event_options},
             {"clip_event.name", &o.event_name},
             {"clip_modifier.negated", &o.modifier_negated},
             {"model_bones.count", &o.bone_count},
             {"model_bones.first", &o.bones},
             {"model_bone.name", &o.bone_name},
             {"model_header.bones", &model_bones_},
             {"model_header.shared", &model_shared_},
             {"shared_model.groups", &shared_groups_},
             {"shared_model.layers", &shared_layers_},
             {"shared_group.first_layer", &group_first_layer_}})
    {
        const Field* const field = build.field(name);
        layout_known_ = layout_known_ && field;
        if (field)
            *out = field->at;
    }
    for (const auto& [name, out] : std::initializer_list<std::pair<const char*, std::uint32_t*>>{
             {"clip_event", &o.event_size},
             {"clip_modifier", &o.modifier_size},
             {"model_bone", &o.bone_size},
             {"shared_group", &group_size_}})
        layout_known_ = build.size(name, *out) && layout_known_;
    layout_known_ = build.value("clip_flag.loops", o.loops) && layout_known_;
    layout_known_ = build.value("clip_flag.additive", o.additive) && layout_known_;
    if (!layout_known_)
        plugin::warn("actuation: the models cannot be asked about their clips in this game build, so no clip is chosen "
                     "by what it does");

    read_fit(host);

    take(host, "add_layer", add_layer_);
    take(host, "latch_layer", latch_layer_);
    take(host, "weigh_layer", weigh_layer_);
    take(host, "remove_layer", remove_layer_);
    take(host, "drop_layer", drop_layer_);
    const auto field = [&build](const char* name, std::uint32_t size) {
        const Field* const known = build.field(name);
        return known && known->size == size ? known : nullptr;
    };
    sequence_now_ = field("entity.sequence", 4);
    clip_fade_out_ = field("clip_record.fade_out", 4);
    fades_ = field("body.blends", 4);
    fade_count_ = field("body.blend_count", 4);
    fade_active_ = field("blend.active", 1);
    fade_seconds_ = field("blend.fade_out", 4);
    take(host, "anim_start_time", start_time_);
    if (!start_time_ || !sequence_now_ || !clip_length_ || !model_header_)
    {
        start_time_ = nullptr;
        plugin::warn("actuation: a clip that shows a hit begins at its start in this game build");
    }
    idle_tick_ = field("body.idle_tick", 1);
    if (!idle_tick_)
        plugin::warn("actuation: a clip that stood at its end is cut off without a fade in this game build");
    take(host, "begin_blend", begin_blend_);
    transition_ = build.field("body.transition");
    blends_off_ = field("body.blends_off", 1);
    blend_flags_ = field("body.blend_flags", 4);
    restarts_ = field("body.restarts", 4);
    if (!build.value("blend_flag.skips", blend_skips_) || !transition_ || !blends_off_ || !blend_flags_ ||
        !restarts_ || !sequence_now_)
        begin_blend_ = nullptr;
    if (!begin_blend_)
        plugin::warn("actuation: the clip before a hit begins to fade 1 tick late in this game build");
    if (restarts_ && sequence_now_)
    {
        hook(host, "restore_animation", &on_restore, restore_);
        if (restore_)
            hook(host, "rewind_animation", &on_rewind, rewind_);
    }
    if (!rewind_)
        plugin::warn("actuation: each shot near a soldier starts the blend of his clip again in this game build");
    if (!build.size("blend", fade_stride_) || !build.value("body.blends", fades_most_) || !fades_ || !fade_count_ ||
        !fade_active_ || !fade_seconds_)
    {
        fades_most_ = 0;
        plugin::warn("actuation: clips fade under a hit at the game's own speed in this game build");
    }
    layer_count_ = field("layer.count", 4);
    layer_active_ = field("layer.active", 1);
    layer_sequence_ = field("layer.sequence", 4);
    layer_fade_in_ = field("layer.fade_in", 4);
    layer_fade_out_ = field("layer.fade_out", 4);
    if (!add_layer_ || !latch_layer_ || !weigh_layer_ || !remove_layer_ || !layer_count_ || !layer_active_ ||
        !layer_sequence_ || !layer_fade_in_ || !layer_fade_out_ || !clip_length_ || !model_header_)
    {
        add_layer_ = nullptr;
        plugin::warn("actuation: no clip can be put on top of another in this game build");
    }
    // Everything of the game that puts a clip on top comes through here.
    if (add_layer_ && drop_layer_)
        hook(host, "add_layer", &on_add_layer, game_layer_);
    if (add_layer_ && !game_layer_)
        plugin::warn("actuation: a face that changes can keep the game's own gestures off a body in this game build");
    life_state_ = field("entity.life_state", 1);
    event_id_ = field("anim_event.id", 4);
    event_short_id_ = field("anim_event.short_id", 2);
    event_flags_ = field("anim_event.flags", 4);
    if (life_state_ && event_id_ && event_short_id_ && event_flags_ && build.value("life_state.alive", alive_) &&
        build.value("anim_event_flag.short_id", short_id_) && build.value("anim_event_id.ragdoll", ragdoll_))
        hook(host, "npc_anim_event", &on_anim_event, anim_event_);
    if (!anim_event_)
        plugin::warn("actuation: whoever falls and lives lies down before he has landed in this game build");
}

void ActuationModule::unload()
{
    if (core_)
        core_->clear();
    behaviors_.clear();
    while (!throws_.empty())
        end_throw(throws_.begin()->first);
    repaired_.clear();
    told_captain_.clear();
    fire_known_ = clips_known_ = settings_known_ = captain_known_ = false;
    // `self` stays: a call that is already on its way through a detour still finds its original.
}

template <class Settings, class Read>
bool ActuationModule::file(Host& host, const char* name, bool known, Settings& settings, Read read_text)
{
    std::string text_in;
    bool changed = false;
    if (!host.data(name, text_in, changed) || (!changed && known))
        return false;
    Problems problems;
    const bool good = read_text(text_in, settings, problems);
    for (const std::string& problem : problems)
        plugin::warn("%s: %s", name, problem.c_str());
    if (!good)
        plugin::warn("%s was not used%s", name, known ? ". The previous settings stay" : "");
    return good;
}

void ActuationModule::configure(Host& host)
{
    struct FireFile
    {
        FireSettings fire;
        AimSettings aim;
        EnvelopeSettings envelope;
    } fire;
    const auto read_fire = [](std::string_view text_in, FireFile& out, Problems& problems) {
        const bool first = read_fire_settings(text_in, out.fire, problems);
        return read_aim_file(text_in, out.aim, out.envelope, problems) && first;
    };
    if (file(host, kFireFile, fire_known_, fire, read_fire))
    {
        core_->set_fire(fire.fire, fire.aim, fire.envelope);
        fire_known_ = true;
        plugin::log("actuation: %zu rates of fire", fire.fire.rates.size());
    }
    ActuationSettings settings;
    if (file(host, kSettingsFile, settings_known_, settings, read_actuation_settings))
    {
        core_->set_settings(settings);
        hit_rules_told_ = false;
        settings_known_ = true;
        fighting_rule_ = settings.fighting;
        way_rule_ = settings.way_clips;
        fighting_due_ = true;
        throw_schedule_ = host.build().schedule(settings.grenade_schedule);
        corner_steps_.clear();
        for (std::size_t at = 0; at < std::size(kCornerSteps); ++at)
        {
            corner_first_[at] = -1;
            const auto names = settings.corner.find(kCornerSteps[at]);
            if (names == settings.corner.end())
                continue;
            for (const std::string& name : names->second)
                if (const int number = host.build().schedule(name); number >= 0)
                {
                    corner_steps_[number] = static_cast<CornerStep>(at + 1);
                    corner_first_[at] = corner_first_[at] < 0 ? number : corner_first_[at];
                }
                else
                    plugin::warn("%s: the game has no schedule %s", kSettingsFile, name.c_str());
        }
        for (const std::string& name : {settings.leg_fallback, settings.leg_fallback_combat,
                                        settings.grenade_schedule, settings.melee_schedule, settings.turn_schedule})
            if (!knows_schedule(name))
                plugin::warn("%s: the game has no schedule %s", kSettingsFile, name.c_str());
        for (const std::string& name :
             {settings.salute_condition, settings.can_shoot_condition, settings.friend_in_way_condition})
            if (!knows_condition(name))
                plugin::warn("%s: the game has no condition %s", kSettingsFile, name.c_str());
    }
    ClipSettings clips;
    if (file(host, kClipFile, clips_known_, clips, read_clip_settings))
    {
        plugin::log("actuation: %zu measured clips", clips.clips.size());
        core_->set_clips(std::move(clips));
        clips_known_ = true;
    }
    CaptainRecord captain;
    if (file(host, kCaptainFile, captain_known_, captain, read_captain_record))
    {
        core_->set_captain(std::move(captain));
        captain_known_ = true;
    }
}

void ActuationModule::level_start(Host&)
{
    hits_watched_.clear();
    hit_rules_told_ = false;
    names_.clear();
    model_facts_.clear();
    core_->clear();
    behaviors_.clear();
    throws_.clear();
    // The game fills its list of activities anew.
    fighting_due_ = settings_known_;
}

void ActuationModule::decision(Host& host, void* npc, const Snapshot&)
{
    // The game has no activities before a level is up, and somebody who decides is proof that it is.
    if (std::exchange(fighting_due_, false))
        read_fighting(fighting_rule_);
    const Handle who = handle_of(npc);
    core_->decide(who, host.time());
    const SoldierHands* const row = core_->soldier(who);
    const SquadService* const squads = service_of<SquadService>(host, "squad");
    MemberView view;
    if (row && row->captain == CaptainStep::none && squads && squads->member(who, view))
        core_->trait_row(who, view.traits.id);
}

void ActuationModule::event(Host&, const Event& event)
{
    const ScriptJobs& jobs = core_->settings().jobs;
    if (!jobs.hit_event.empty() && event.kind == jobs.hit_event)
    {
        HitFacts hit;
        hit.attacker = event.subject;
        hit.group = static_cast<int>(event.number("group"));
        hit.kind = static_cast<int>(event.number("kind"));
        hit.damage = event.number("damage");
        hit.at = event.time;
        core_->note_hit(event.source, hit);
    }
    else if (!jobs.death_event.empty() && event.kind == jobs.death_event)
        core_->note_death_held(event.source, event.subject);
    else if (!jobs.weapon_event.empty() && event.kind == jobs.weapon_event)
    {
        DroppedWeapon weapon;
        weapon.gone = event.number("gone") > 0;
        weapon.known = !weapon.gone;
        weapon.at = event.position;
        core_->note_weapon(event.source, weapon);
    }
    else if (!jobs.lead_event.empty() && event.kind == jobs.lead_event)
        core_->set_led(event.source, event.number("on") > 0);
    else if (!jobs.ride_event.empty() && event.kind == jobs.ride_event)
        core_->ride_ended(event.source, event.text("how"));
    else if (event.kind == "comm.gesture")
    {
        if (!core_->gesture(event.source, event.text("gesture"), event.number("until")) &&
            told_signals_.insert(core_->why()).second)
            plugin::log("actuation: a hand signal is not shown: %s", core_->why().c_str());
    }
    else if (event.kind == "actuation.captain")
    {
        const std::string left_out(event.text("reason"));
        if (told_captain_.insert(left_out).second)
            plugin::log("actuation: captain's settings, health, shield and weapon: %s. The personal shield is only its "
                        "health, the game's scripts for the shield itself are empty in Season 3",
                        left_out.c_str());
    }
}

void ActuationModule::removed(void* npc)
{
    const Handle who = handle_of(npc);
    hits_watched_.erase(who);
    core_->forget(who);
    tolerances_.erase(who);
    behaviors_.erase(who);
    end_throw(who);
    out_.erase(who);
}

void ActuationModule::tick(Host& host, double now)
{
    watch_hits();
    core_->tick(now);
    // The game holds the grenade weapon by address, so a weapon that is gone or was picked up must not stay in his
    // hand.
    for (auto at = throws_.begin(); at != throws_.end();)
    {
        const auto here = at++;
        const Handle weapon = here->second.weapon;
        if (weapon != kNoHandle && (!host.entity(weapon) || carrier(weapon) != kNoHandle))
            end_throw(here->first);
    }
}

void* ActuationModule::selected(Host& host, void* npc, void* record, int id, const char*)
{
    const Handle who = handle_of(npc);
    const std::string wanted = core_->take_schedule(who);
    void* chosen = record;
    int chosen_id = id;
    if (!wanted.empty())
    {
        const int named = host.build().schedule(wanted);
        if (void* const other = named < 0 ? nullptr : host.schedule_record(npc, named))
        {
            chosen = other;
            chosen_id = named;
        }
        else
            plugin::warn("actuation: schedule %s is not loaded, the game's own choice stays", wanted.c_str());
    }
    const SoldierHands* const row = core_->soldier(who);
    const bool waits = row && row->schedule == core_->settings().grenade_schedule;
    const auto thrown = throws_.find(who);
    if (thrown != throws_.end() && !waits)
    {
        // The point stays in force for the 1 throw it was given for.
        if (thrown->second.started || chosen_id != host.build().schedule(core_->settings().grenade_schedule))
            end_throw(who);
        else
            thrown->second.started = true;
    }
    // Shooting is a step of the corner only for whoever stepped out from 1.
    if (const CornerStep step = corner_step(chosen_id); step != CornerStep::shoots)
    {
        if (is_out(step))
            out_.insert(who);
        else
            out_.erase(who);
    }
    return chosen;
}

// ---- reading

void* ActuationModule::behavior(void* npc) const
{
    const Handle who = handle_of(npc);
    const auto known = behaviors_.find(who);
    if (known != behaviors_.end())
        return known->second;
    void* out = nullptr;
    if (!get_behavior_(npc, &out) || !out)
        return nullptr;
    behaviors_.emplace(who, out);
    return out;
}

bool ActuationModule::manages(Handle who) const
{
    void* const npc = npc_of(who);
    return npc && behavior(npc) && weapon_of(npc);
}

bool ActuationModule::bears_arms(Handle who) const
{
    const void* const npc = npc_of(who);
    if (!npc || at_.default_weapon == 0 || !behavior(const_cast<void*>(npc)))
        return false;
    const auto* const rows =
        read<const unsigned char*>(reinterpret_cast<const void*>(host_->image().base + ai_settings_), 0);
    const int row = read<int>(npc, at_.settings_index);
    // The weapon his type spawns with. The machines and animals have none there.
    return rows && row >= 0 &&
           read<char>(rows, static_cast<std::size_t>(row) * ai_settings_stride_ + at_.default_weapon) != 0;
}

void ActuationModule::report(const std::string& line) const
{
    plugin::log("actuation: %s", line.c_str());
}

bool ActuationModule::type_flag(Handle who, const std::string& name, bool& out) const
{
    const void* const npc = who == kNoHandle ? nullptr : npc_of(who);
    const std::string place = "ai_settings." + name;
    const Field* const field = npc ? host_->build().field(place) : nullptr;
    if (!field || field->size != 1 || ai_settings_stride_ == 0)
        return false;
    const auto* const rows =
        read<const unsigned char*>(reinterpret_cast<const void*>(host_->image().base + ai_settings_), 0);
    const int row = read<int>(npc, at_.settings_index);
    if (!rows || row < 0)
        return false;
    out = read<unsigned char>(rows, static_cast<std::size_t>(row) * ai_settings_stride_ + field->at) != 0;
    return true;
}

bool ActuationModule::mechanical(Handle who) const
{
    const void* const npc = at_.mechanical == 0 || who == kNoHandle ? nullptr : npc_of(who);
    if (!npc)
        return false;
    const auto* const rows =
        read<const unsigned char*>(reinterpret_cast<const void*>(host_->image().base + ai_settings_), 0);
    const int row = read<int>(npc, at_.settings_index);
    return rows && row >= 0 &&
           read<unsigned char>(rows, static_cast<std::size_t>(row) * ai_settings_stride_ + at_.mechanical) != 0;
}

bool ActuationModule::leaves_alone(void* npc)
{
    return core_ && core_->own_behavior(handle_of(npc));
}

bool ActuationModule::body(Handle who, BodyFacts& out) const
{
    if (who == kNoHandle)
        return false;
    void* const entity = host_->entity(who);
    if (!entity)
        return false;
    out = BodyFacts();
    out.origin = read<Vec3>(entity, at_.origin);
    out.velocity = velocity_of(entity);
    out.team = read<int>(entity, at_.team);
    out.health = read<int>(entity, at_.health);
    out.max_health = read<int>(entity, at_.max_health);
    out.alive = out.health > 0;
    const Vec3 flat{out.velocity.x, out.velocity.y, 0};
    out.moving = length(flat) > core_->settings().moving_speed;
    const Vec3 angles = read<Vec3>(entity, at_.angles);
    const double pitch = angles.x * kRadians, yaw = angles.y * kRadians;
    out.aim = {static_cast<float>(std::cos(pitch) * std::cos(yaw)), static_cast<float>(std::cos(pitch) * std::sin(yaw)),
               static_cast<float>(-std::sin(pitch))};
    out.eye = out.origin + read<Vec3>(entity, at_.view_offset);
    if (host_->npc(who) != entity)
        return true;

    out.eye = eye_of(entity);
    if (read<unsigned char>(entity, at_.aim_valid))
        out.aim = normalized(read<Vec3>(entity, at_.aim_direction));
    out.stance = read<unsigned char>(entity, at_.crouching) ? Stance::crouched : Stance::standing;
    out.state = read<int>(entity, at_.state);
    out.enemy = read<Handle>(entity, at_.enemy);
    out.alive = out.alive && out.state != dead_;
    out.cycle = read<float>(entity, at_.cycle);
    const void* const schedule = read<const void*>(entity, at_.schedule);
    out.throwing = schedule && throw_schedule_ >= 0 && read<int>(schedule, at_.schedule_id) == throw_schedule_;
    out.corner = schedule ? corner_step(read<int>(schedule, at_.schedule_id)) : CornerStep::none;
    if (out.corner == CornerStep::shoots && !out_.count(who))
        out.corner = CornerStep::none;
    out.throwing = out.throwing || out.corner == CornerStep::throws;
    out.scripted = read<unsigned char>(entity, at_.scripted_anim) != 0 || out.state == scripted_;
    if (const void* const navigator = read<const void*>(entity, at_.navigator))
        out.traversing = std::find(traverse_.begin(), traverse_.end(), read<int>(navigator, at_.nav_type)) !=
                         traverse_.end();
    return true;
}

bool ActuationModule::weapon(Handle who, WeaponFacts& out) const
{
    void* const npc = npc_of(who);
    const void* const held = npc ? weapon_of(npc) : nullptr;
    if (!held)
        return false;
    out = facts_of(held);
    out.clip = read<int>(held, at_.clip);
    out.engage_min = read<float>(npc, at_.engage_min);
    out.engage_max = read<float>(npc, at_.engage_max);
    return true;
}

WeaponFacts ActuationModule::facts_of(const void* held) const
{
    // Below 0 the weapon file sets no value for NPCs and the plain one counts.
    const auto damage = [held](std::uint32_t own, std::uint32_t plain) {
        const int value = read<int>(held, own);
        return static_cast<double>(value >= 0 ? value : std::max(0, read<int>(held, plain)));
    };
    // As the game does it: without a value for NPCs the plain one for heavy armor counts, then the plain one.
    const auto heavy = [held](std::uint32_t own, std::uint32_t armored, std::uint32_t plain) {
        for (const std::uint32_t at : {own, armored})
            if (const int value = read<int>(held, at); value >= 0)
                return static_cast<double>(value);
        return static_cast<double>(std::max(0, read<int>(held, plain)));
    };
    const auto reach = [held](std::uint32_t own, std::uint32_t plain) {
        const float value = read<float>(held, own);
        return static_cast<double>(value >= 0 ? value : std::max(0.0f, read<float>(held, plain)));
    };
    WeaponFacts out;
    out.clip_size = read<int>(held, at_.clip_size);
    out.burst_min = read<int>(held, at_.w_burst_min);
    out.burst_max = read<int>(held, at_.w_burst_max);
    out.rest_min = read<float>(held, at_.w_rest_min);
    out.rest_max = read<float>(held, at_.w_rest_max);
    out.shots_per_second = read<float>(held, at_.fire_rate);
    out.spread_low = read<float>(held, at_.spread_low);
    out.spread_high = read<float>(held, at_.spread_high);
    out.damage_near = damage(at_.damage_near, at_.plain_damage_near);
    out.damage_far = damage(at_.damage_far, at_.plain_damage_far);
    out.heavy_near = heavy(at_.heavy_damage_near, at_.plain_heavy_near, at_.plain_damage_near);
    out.heavy_far = heavy(at_.heavy_damage_far, at_.plain_heavy_far, at_.plain_damage_far);
    out.near_distance = reach(at_.near_distance, at_.plain_near_distance);
    out.far_distance = reach(at_.far_distance, at_.plain_far_distance);
    out.range = read<float>(held, at_.range_max);
    out.engage_min = read<float>(held, at_.w_engage_min);
    out.engage_max = read<float>(held, at_.w_engage_max);
    out.projectile_speed = read<float>(held, at_.projectile_speed);
    out.suppresses = read<unsigned char>(held, at_.suppresses) != 0;
    return out;
}

bool ActuationModule::named_weapon(std::string_view name, WeaponFacts& out) const
{
    // A weapon holds a copy of its data block. The same field is as far into that copy as into the block of the
    // loaded data, so the distance between the 2 follows from a field known in both. A 2nd field has to agree.
    const std::uint32_t ahead = at_.w_burst_min - at_.low_min;
    if (!find_weapon_ || name.empty() || at_.w_burst_max - at_.low_max != ahead)
        return false;
    const void* const asset = find_weapon_(std::string(name).c_str());
    if (!asset)
        return false;
    const auto place = reinterpret_cast<std::uintptr_t>(asset) + at_.asset_base - ahead;
    out = facts_of(reinterpret_cast<const void*>(place));
    out.clip = out.clip_size;
    return true;
}

bool ActuationModule::heavy_armor(Handle who) const
{
    void* const entity = who == kNoHandle ? nullptr : host_->entity(who);
    return entity && armor_slot_ > 0 && virtual_at<int (*)(const void*)>(entity, armor_slot_)(entity) == heavy_;
}

bool ActuationModule::follows_player(Handle who) const
{
    void* const npc = npc_of(who);
    void* follow = nullptr;
    if (!npc || !follow_behavior_ || !follow_on_ || !follow_target_ || !follow_behavior_(npc, &follow) || !follow ||
        !read<bool>(follow, follow_on_->at))
        return false;
    const Handle whom = read<Handle>(follow, follow_target_->at);
    std::vector<Handle> people;
    if (whom != kNoHandle)
        players(people);
    return std::find(people.begin(), people.end(), whom) != people.end();
}

bool ActuationModule::seen_weapon(Handle who, Handle enemy, std::string& name) const
{
    const SquadService* const squads = service_of<SquadService>(*host_, "squad");
    const Knowledge* const knowledge = service_of<Knowledge>(*host_, "knowledge");
    SeenWeapon seen;
    if (!squads || !knowledge || !knowledge->seen_weapon(squads->squad_of(who), enemy, seen) || seen.name.empty())
        return false;
    name = seen.name;
    return true;
}

bool ActuationModule::visible_part(const Vec3& eye, Handle target, Vec3& out, double& share) const
{
    WorldApi* const world = service_of<WorldApi>(*host_, "world");
    BodyFacts facts;
    if (!world || !world->ready() || !body(target, facts))
        return false;
    // The height of the eye tells for players too whether they are down.
    const spatial::Body& build = world->body();
    const float height = facts.eye.z - facts.origin.z;
    const bool down = height < (build.standing_eye + build.crouched_eye) / 2;
    return world->visible_part(eye, facts.origin, down ? spatial::Stance::crouched : spatial::Stance::standing, out,
                               share);
}

bool ActuationModule::free_length(const Vec3& from, const Vec3& to, double& out) const
{
    WorldApi* const world = service_of<WorldApi>(*host_, "world");
    if (!world || !world->ready())
        return false;
    out = distance(from, to);
    if (world->can_hit(from, to))
        return true;
    const Vec3 along = normalized(to - from);
    double clear = 0;
    while (out - clear > core_->settings().ray_step)
    {
        const double middle = (clear + out) / 2;
        if (world->can_hit(from, from + along * static_cast<float>(middle)))
            clear = middle;
        else
            out = middle;
    }
    out = clear;
    return true;
}

bool ActuationModule::throw_plan(Handle who, const Vec3& at, spatial::Throw& out) const
{
    WorldApi* const world = service_of<WorldApi>(*host_, "world");
    void* const npc = npc_of(who);
    if (!npc || !world || !world->ready())
        return false;
    ThrowWish wish;
    wish.projectile = world->thrown_by(who);
    if (wish.projectile.empty() || !world->projectile(wish.projectile))
        return false;
    wish.thrower = who;
    wish.hand = eye_of(npc);
    wish.target = at;
    wish.toss = true;
    std::vector<LaneBody> mates;
    friends(who, mates);
    LaneBody self_body;
    self_body.who = who;
    self_body.origin = read<Vec3>(npc, at_.origin);
    self_body.velocity = velocity_of(npc);
    mates.push_back(self_body);
    // First with everybody where he is. The time to the burst then says where he will be.
    const auto solve = [&](float seconds) {
        wish.friends.clear();
        for (const LaneBody& mate : mates)
            wish.friends.push_back({mate.who, mate.origin + mate.velocity * seconds});
        out = world->throw_arc(wish);
    };
    solve(0);
    if (out.found)
        solve(out.burst_seconds);
    return true;
}

bool ActuationModule::shots(Handle who, ShotState& out) const
{
    const void* const npc = npc_of(who);
    if (!npc || !regulator_)
        return false;
    out.shots_left = read<int>(npc, at_.shots_left);
    out.next_shot = read<float>(npc, at_.next_shot);
    out.resting = read<unsigned char>(npc, at_.resting) != 0;
    return true;
}

bool ActuationModule::leg_facts(Handle who, LegFacts& out) const
{
    void* const npc = npc_of(who);
    const void* const assault = npc ? behavior(npc) : nullptr;
    if (!assault)
        return false;
    out.has_goal = read<unsigned char>(assault, at_.leg_goal) != 0;
    out.arrived = read<unsigned char>(assault, at_.leg_arrived) != 0;
    out.point = read<Vec3>(assault, at_.leg_point);
    return true;
}

void ActuationModule::friends(Handle who, std::vector<LaneBody>& out) const
{
    const void* const npc = npc_of(who);
    if (!npc)
        return;
    const int side = read<int>(npc, at_.team);
    const auto consider = [&](void* entity) {
        if (!entity || entity == npc || read<int>(entity, at_.team) != side || read<int>(entity, at_.health) <= 0)
            return;
        LaneBody body_of;
        body_of.who = handle_of(entity);
        body_of.origin = read<Vec3>(entity, at_.origin);
        body_of.velocity = velocity_of(entity);
        out.push_back(body_of);
    };
    const void* const list = reinterpret_cast<const void*>(host_->image().base + ai_list_);
    const auto* const items = read<const unsigned char*>(list, at_.list_items);
    const int count = items ? read<int>(list, at_.list_count) : 0;
    for (int i = 0; i < count; ++i)
        consider(read<void*>(items, static_cast<std::size_t>(i) * sizeof(void*)));
    std::vector<Handle> people;
    players(people);
    for (const Handle player : people)
        consider(host_->entity(player));
}

void ActuationModule::players(std::vector<Handle>& out) const
{
    const void* const shared = globals();
    const int most = shared ? read<int>(shared, at_.max_clients) : 0;
    // Players hold the slots after the world, 1 for each client the game allows.
    for (int slot = 1; slot <= most; ++slot)
    {
        const std::uint64_t place = entity_list_ + static_cast<std::uint64_t>(slot) * entity_stride_;
        const auto* const player =
            read<const void*>(reinterpret_cast<const void*>(host_->image().base + place), at_.slot_entity);
        if (player && read<int>(player, at_.connected) != disconnected_ && read<int>(player, at_.health) > 0)
            out.push_back(handle_of(player));
    }
}

bool ActuationModule::relaxed(Handle who) const
{
    const void* const npc = npc_of(who);
    return npc && read<int>(npc, at_.state) == idle_ && read<Handle>(npc, at_.enemy) == kNoHandle;
}

bool ActuationModule::threatened(Handle who) const
{
    const void* const npc = npc_of(who);
    if (!npc)
        return false;
    for (const int bit : {hurt_light_, hurt_heavy_})
        if (bit >= 0 && has_condition(npc, bit))
            return true;
    const Knowledge* const knowledge = service_of<Knowledge>(*host_, "knowledge");
    return knowledge && knowledge->alert_of_member(who).level != AlertLevel::relaxed;
}

bool ActuationModule::signals(Handle who) const
{
    const void* const npc = npc_of(who);
    if (!npc)
        return false;
    const auto* const rows =
        read<const unsigned char*>(reinterpret_cast<const void*>(host_->image().base + ai_settings_), 0);
    const int row = read<int>(npc, at_.settings_index);
    if (!rows || row < 0)
        return false;
    // The class of the NPC allows it, and nobody took it from this one.
    return read<unsigned char>(rows, static_cast<std::size_t>(row) * ai_settings_stride_ + at_.allow_signals) != 0 &&
           (read<std::uint32_t>(npc, at_.flags) & static_cast<std::uint32_t>(signals_flag_)) != 0;
}

std::uint64_t ActuationModule::squad(Handle who) const
{
    const void* const npc = npc_of(who);
    return npc ? read<std::uint64_t>(npc, at_.squad) : 0;
}

bool ActuationModule::corner(Handle who, CornerTurn::Input& out) const
{
    const void* const npc = npc_of(who);
    const void* const navigator = npc ? read<const void*>(npc, at_.navigator) : nullptr;
    const void* const path = navigator ? read<const void*>(navigator, at_.path) : nullptr;
    if (!path || read<int>(path, at_.goal_type) != corner_goal_)
        return false;
    const void* here = nullptr;
    const void* next = nullptr;
    for (const void* at = read<const void*>(path, at_.first_waypoint); at && !next;
         at = read<const void*>(at, at_.way_next))
        if (read<std::uint32_t>(at, at_.way_flags) & static_cast<std::uint32_t>(corner_flag_))
            (here ? next : here) = at;
    if (!here || !next)
        return false;
    out.at = read<Vec3>(npc, at_.origin);
    out.corner = read<Vec3>(here, at_.way_position);
    out.next = read<Vec3>(next, at_.way_position);
    out.corner_id = read<Handle>(here, at_.way_corner);
    out.next_id = read<Handle>(next, at_.way_corner);
    out.heading = read<Vec3>(npc, at_.angles).y;
    return true;
}

// ---- doing

bool ActuationModule::start_leg(Handle who, const LegRequest& leg)
{
    void* const npc = npc_of(who);
    if (!npc || !set_point_)
        return false;
    set_point_(npc, &leg.point);
    if (leg.arrive_radius > 0 && set_goal_radius_)
        set_goal_radius_(npc, leg.arrive_radius);
    // The game raises a goal radius to the least one of his kind, 256 for a Spectre, and takes him for arrived that far
    // away. Titanfall 2's scripts set the tolerance as well, which is taken as it is, and put it back afterwards.
    if (void* const assault = behavior(npc); assault && leg.arrive_radius > 0 && set_tolerance_)
    {
        const auto [at, first] = tolerances_.try_emplace(who);
        if (first)
            at->second.before = read<float>(assault, at_.leg_tolerance);
        set_tolerance_(npc, leg.arrive_radius);
        at->second.ours = read<float>(assault, at_.leg_tolerance);
    }
    if (leg.fight_radius > 0 && set_fight_radius_)
        set_fight_radius_(npc, leg.fight_radius);
    LegFacts facts;
    if (!leg_facts(who, facts) || !facts.has_goal)
        return false;
    if (leg.urgent)
        reselect(who);
    return true;
}

bool ActuationModule::end_leg(Handle who)
{
    void* const npc = npc_of(who);
    void* const assault = npc ? behavior(npc) : nullptr;
    if (!assault || !clear_point_)
        return false;
    clear_point_(assault);
    return true;
}

void ActuationModule::leg_over(Handle who)
{
    const auto held = tolerances_.extract(who);
    void* const npc = held.empty() ? nullptr : npc_of(who);
    const void* const assault = npc ? behavior(npc) : nullptr;
    // Whoever set another one since then keeps it.
    if (assault && read<float>(assault, at_.leg_tolerance) == held.mapped().ours)
        set_tolerance_(npc, held.mapped().before);
}

bool ActuationModule::reselect(Handle who)
{
    void* const npc = npc_of(who);
    if (!npc || !host_->drop_schedule(npc))
        return false;
    think_at(who, host_->time());
    return true;
}

bool ActuationModule::knows_schedule(std::string_view name) const
{
    return host_->build().schedule(name) >= 0;
}

bool ActuationModule::knows_condition(std::string_view name) const
{
    return host_->build().condition(name) >= 0;
}

bool ActuationModule::raise(Handle who, std::string_view condition)
{
    void* const npc = npc_of(who);
    const int bit = host_->build().condition(condition);
    if (!npc || bit < 0)
        return false;
    const std::size_t place = at_.conditions + static_cast<std::size_t>(bit / 8);
    write(npc, place, static_cast<unsigned char>(read<unsigned char>(npc, place) | (1 << (bit % 8))));
    return true;
}

bool ActuationModule::swap_condition(Handle who, std::string_view from, std::string_view to)
{
    void* const npc = npc_of(who);
    const int bit = host_->build().condition(from);
    if (!npc || bit < 0 || !has_condition(npc, bit) || !raise(who, to))
        return false;
    const std::size_t place = at_.conditions + static_cast<std::size_t>(bit / 8);
    write(npc, place, static_cast<unsigned char>(read<unsigned char>(npc, place) & ~(1 << (bit % 8))));
    return true;
}

void ActuationModule::keep_clip(Handle who)
{
    // Scripts set it for 1 clip, the game takes it back with his next activity: nothing has to be put back.
    void* const npc = npc_of(who);
    const std::uint32_t flags = npc ? read<std::uint32_t>(npc, at_.flags) : 0;
    if (flags & static_cast<std::uint32_t>(pain_flag_))
        write(npc, at_.flags, flags & ~static_cast<std::uint32_t>(pain_flag_));
}

bool ActuationModule::think_at(Handle who, double time)
{
    void* const npc = npc_of(who);
    if (!npc || !next_think_)
        return false;
    next_think_(npc, static_cast<float>(time), nullptr);
    // A think before this time only moves him, he decides nothing in it.
    if (read<float>(npc, at_.next_decision) > static_cast<float>(time))
        write(npc, at_.next_decision, static_cast<float>(time));
    return true;
}

bool ActuationModule::allow_shoot(Handle who, bool on)
{
    void* const npc = npc_of(who);
    if (!npc)
        return false;
    write(npc, at_.allow_shoot, static_cast<unsigned char>(on ? 1 : 0));
    return true;
}

bool ActuationModule::set_next_shot(Handle who, double time)
{
    void* const npc = npc_of(who);
    if (!npc)
        return false;
    write(npc, at_.next_shot, static_cast<float>(time));
    return true;
}

bool ActuationModule::continue_burst(Handle who, int shots_left)
{
    void* const npc = npc_of(who);
    if (!npc)
        return false;
    write(npc, at_.shots_left, shots_left);
    write(npc, at_.resting, static_cast<unsigned char>(0));
    return true;
}

bool ActuationModule::end_burst(Handle who)
{
    void* const npc = npc_of(who);
    if (!npc)
        return false;
    write(npc, at_.resting, static_cast<unsigned char>(1));
    return true;
}

std::string ActuationModule::model(Handle who) const
{
    const void* const entity = animated(who);
    const char* const name = entity ? read<const char*>(entity, at_.model_name) : nullptr;
    return name ? name : "";
}

bool ActuationModule::each_sequence(Handle who, const std::function<bool(int, const char*)>& take) const
{
    // Any entity, also 1 that has not made a decision yet, so the game is asked whether it is animated.
    void* const entity = who == kNoHandle ? nullptr : host_->entity(who);
    if (!entity || !sequence_name_ || animating_slot_ <= 0)
        return false;
    using AnimatingFn = void* (*)(void*);
    const auto ask = read<AnimatingFn>(read<const void*>(entity, 0), static_cast<std::uint32_t>(animating_slot_));
    void* const animated = ask(entity);
    if (!animated)
        return false;
    // Past its last sequence the game answers every number with the same words, so 1 answer tells what they are.
    const std::string past_the_end = sequence_name_(animated, -2);
    for (int index = 0;; ++index)
    {
        const char* const name = sequence_name_(animated, index);
        if (!name || past_the_end == name || take(index, name))
            return true;
    }
}

void ActuationModule::sequences(Handle who, const ClipSettings& settings, std::vector<ModelSequence>& out) const
{
    void* const npc = npc_of(who);
    if (!npc || !sequence_name_ || !sequence_seconds_)
        return;
    std::set<std::string_view> wanted;
    for (const Clip& clip : settings.clips)
        wanted.insert(clip.name);
    each_sequence(who, [&](int index, const char* name) {
        if (wanted.find(plain_clip_name(name)) != wanted.end())
            out.push_back({name, index, sequence_seconds_(npc, name)});
        return false;
    });
}

bool ActuationModule::pose(Handle who, const ModelClip* clip, bool moving)
{
    void* const npc = npc_of(who);
    const NamedClipFn set = moving ? set_move_ : set_idle_;
    const OnNpcFn clear = moving ? clear_move_ : clear_idle_;
    if (!npc || !set || !clear)
        return false;
    if (clip)
        set(npc, clip->name.c_str());
    else
        clear(npc);
    return true;
}

const ActuationModule::ModelNames* ActuationModule::names_of(void* entity) const
{
    const char* const model = entity ? read<const char*>(entity, at_.model_name) : nullptr;
    if (!model || !sequence_name_)
        return nullptr;
    const auto known = names_.find(std::string_view(model));
    if (known != names_.end())
        return &known->second;
    ModelNames read_names;
    // Past its last sequence the game answers every number with the same words, so 1 answer tells what they are.
    const std::string past_the_end = sequence_name_(entity, -2);
    for (int index = 0;; ++index)
    {
        const char* const name = sequence_name_(entity, index);
        if (!name || past_the_end == name)
            break;
        read_names.names.emplace_back(name);
        read_names.by_name.emplace(small_letters(plain_clip_name(name)), index);
    }
    // The game may still be loading it.
    if (read_names.names.empty())
        return nullptr;
    return &names_.emplace(model, std::move(read_names)).first->second;
}

int ActuationModule::number_of(void* entity, std::string_view name) const
{
    const ModelNames* const known = names_of(entity);
    if (!known)
        return -1;
    const auto at = known->by_name.find(small_letters(plain_clip_name(name)));
    return at == known->by_name.end() ? -1 : at->second;
}

bool ActuationModule::play_clip(Handle who, const ModelClip& clip, const double* yaw)
{
    void* const npc = npc_of(who);
    if (!npc)
        return false;
    const int number = number_of(npc, clip.name);
    if (yaw && clip_start_ && number >= 0)
    {
        // He begins where he stands, wherever the clip has its reference.
        const Vec3 middle;
        Vec3 ahead, at, angles;
        Placement begins;
        clip_start_(npc, number, &middle, &ahead, &begins);
        reference_for(begins, read<Vec3>(npc, at_.origin), *yaw, at, angles);
        if (!play_at(npc, number, at, angles))
            return false;
        // A scripted clip begins with nothing solid to him. Titanfall 2's scripts turn that back on for every clip
        // that shows a hit or a stun, and so does the game where it plays one by its activity.
        if (plant_ && !clip.passes)
            plant_(npc);
        return true;
    }
    // The game reports a script error when it is asked while he cannot be interrupted, so that is asked first.
    if (number < 0 || !anim_play_ || !interruptible_ || !interruptible_(npc))
        return false;
    anim_play_(npc, names_of(npc)->names[static_cast<std::size_t>(number)].c_str());
    if (plant_ && !clip.passes)
        plant_(npc);
    return true;
}

bool ActuationModule::place_clip(Handle who, const ModelClip& clip, const Vec3& at, double yaw)
{
    void* const npc = npc_of(who);
    return npc && play_at(npc, number_of(npc, clip.name), at, {0, static_cast<float>(yaw), 0},
                          clip.blend_s);
}

bool ActuationModule::clip_begins(Handle who, const std::string& name, Vec3& offset, double& turn) const
{
    void* const npc = animated(who);
    const int number = npc && clip_start_ ? number_of(npc, name) : -1;
    if (number < 0)
        return false;
    const Vec3 middle;
    Vec3 ahead;
    Placement begins;
    clip_start_(npc, number, &middle, &ahead, &begins);
    offset = {begins.row[0][3], begins.row[1][3], begins.row[2][3]};
    turn = std::atan2(begins.row[1][0], begins.row[0][0]) * 57.29577951308232;
    return true;
}

bool ActuationModule::clip_carries(Handle who, const std::string& name, double seconds, Vec3& out) const
{
    void* const entity = animated(who);
    const int number = entity && layout_known_ && clip_movement_ ? number_of(entity, name) : -1;
    const void* const header = number >= 0 ? model_header_(entity) : nullptr;
    const void* const bones = header ? read<const void*>(header, model_bones_) : nullptr;
    const void* const record = bones ? clip_record_(header, number) : nullptr;
    if (!record || !clip_record_is_plain(layout_, record))
        return false;
    const double whole = clip_length_(entity, header, number);
    if (whole <= 0)
        return false;
    const std::vector<float> no_poses(static_cast<std::size_t>(bone_count(layout_, bones)), 0.0f);
    Vec3 turned;
    // False: the clip carries nobody anywhere.
    if (!clip_movement_(header, number, 0, static_cast<float>(std::clamp(seconds / whole, 0.0, 1.0)), no_poses.data(),
                        &out, &turned))
        out = {};
    return true;
}

bool ActuationModule::clip_lowest(Handle who, const std::string& name, const std::string& point, double step,
                                  double& share) const
{
    void* const entity = animated(who);
    const ModelNames* const known = names_of(entity);
    const int number = known && layout_known_ && clip_attachment_ ? number_of(entity, name) : -1;
    const void* const header = number >= 0 && step > 0 ? model_header_(entity) : nullptr;
    if (!header)
        return false;
    if (const auto before = known->lowest.find(number); before != known->lowest.end())
    {
        share = before->second;
        return true;
    }
    const int attachment = virtual_at<LookupAttachmentFn>(entity, attachment_slot_)(entity, point.c_str());
    const double whole = clip_length_(entity, header, number);
    if (attachment <= 0 || whole <= 0)
        return false;
    double begins = 0, least = 0;
    const int looks = static_cast<int>(std::ceil(whole / step));
    for (int i = 0; i <= looks; ++i)
    {
        Placement at;
        Placement* const out = &at;
        if (!clip_attachment_(entity, number, static_cast<float>(i) / static_cast<float>(looks), 0, &attachment, &out))
            return false;
        const double height = at.row[2][3];
        begins = i == 0 ? height : begins;
        least = i == 0 ? height : std::min(least, height);
    }
    if (begins <= 0)
        return false;
    share = least / begins;
    known->lowest.emplace(number, share);
    return true;
}

// Off the ground the soldiers know, nobody can say. The game itself still stops the clip at what is solid.
bool ActuationModule::way_clear(const Vec3& from, const Vec3& to) const
{
    const WorldApi* const world = service_of<WorldApi>(*host_, "world");
    spatial::Place start;
    return !world || !world->ready() || !world->ground(from, start) || world->walk_clear(from, to);
}

bool ActuationModule::play_at(void* npc, int number, const Vec3& at, const Vec3& angles, double blend)
{
    if (number < 0 || !placed_play_ || !interruptible_ || !interruptible_(npc))
        return false;
    placed_play_(npc, names_of(npc)->names[static_cast<std::size_t>(number)].c_str(), &at, &angles,
                 static_cast<float>(blend > 0 ? blend : core_->settings().clip_blend_s));
    return true;
}

// ---- what the models say, and clips on top of others

bool ActuationModule::clip_facts(Handle who, std::vector<ClipFacts>& out) const
{
    void* const entity = animated(who);
    const ModelNames* const known = names_of(entity);
    const void* const header = known && layout_known_ ? model_header_(entity) : nullptr;
    const void* const bones = header ? read<const void*>(header, model_bones_) : nullptr;
    if (!bones)
        return false;
    const std::vector<int> body = bones_named(layout_, bones, core_->settings().body_bones);
    const int bone_total = bone_count(layout_, bones);
    // Null for a model that shares no clips with others.
    const void* const shared = read<const void*>(header, model_shared_);
    // The poses the parameters stand at. Only clips without parameters are asked, so none of them is read.
    const std::vector<float> no_poses(static_cast<std::size_t>(bone_total), 0.0f);
    out.clear();
    out.reserve(known->names.size());
    for (std::size_t i = 0; i < known->names.size(); ++i)
    {
        const int number = static_cast<int>(i);
        ClipFacts facts;
        facts.name = std::string(plain_clip_name(known->names[i]));
        const void* const record = clip_record_(header, number);
        facts.readable =
            record && small_letters(plain_clip_name(clip_record_name(layout_, record))) == small_letters(facts.name);
        if (!facts.readable)
        {
            out.push_back(std::move(facts));
            continue;
        }
        facts.seconds = clip_length_(entity, header, number);
        read_clip_record(layout_, record, body, bone_total, facts);
        if (Vec3 moved, turned; clip_movement_ && clip_record_is_plain(layout_, record) &&
                                clip_movement_(header, number, 0, 1, no_poses.data(), &moved, &turned))
        {
            facts.movement = moved;
            facts.turn = turned.y;
            facts.has_movement = length(moved) > 0 || turned.y != 0;
        }
        const int layers = shared ? clip_record_layers(layout_, record) : 0;
        if (layers > 0)
        {
            const auto* const groups = read<const unsigned char*>(shared, shared_groups_);
            const auto* const numbers = read<const int*>(shared, shared_layers_);
            const int first = groups && numbers ? read<int>(groups, i * group_size_ + group_first_layer_) : -1;
            for (int layer = 0; first >= 0 && layer < layers; ++layer)
            {
                const int other = numbers[first + layer];
                if (other >= 0 && static_cast<std::size_t>(other) < known->names.size())
                    facts.layers.emplace_back(plain_clip_name(known->names[static_cast<std::size_t>(other)]));
            }
        }
        out.push_back(std::move(facts));
    }
    return true;
}

std::string ActuationModule::current_clip(Handle who) const
{
    void* const entity = animated(who);
    const ModelNames* const known = entity && sequence_now_ ? names_of(entity) : nullptr;
    const int number = known ? read<int>(entity, sequence_now_->at) : -1;
    return number < 0 || static_cast<std::size_t>(number) >= known->names.size()
               ? std::string()
               : std::string(plain_clip_name(known->names[static_cast<std::size_t>(number)]));
}

// The engine has room for more, but how many of them this NPC may use stands in his own count.
int ActuationModule::free_layers(Handle who) const
{
    const void* const npc = npc_of(who);
    if (!npc || !add_layer_)
        return 0;
    int out = 0;
    for (int i = 0; i < read<int>(npc, layer_count_->at); ++i)
        out += read<unsigned char>(npc, layer_active_->at + static_cast<std::uint32_t>(i)) == 0 ? 1 : 0;
    return out;
}

int ActuationModule::play_layer(Handle who, const std::string& sequence, double weight, double fade, bool holds)
{
    void* const npc = npc_of(who);
    const int number = npc && add_layer_ ? number_of(npc, sequence) : -1;
    const void* const header = number < 0 ? nullptr : model_header_(npc);
    const double seconds = header ? clip_length_(npc, header, number) : 0;
    if (seconds <= 0)
        return -1;
    const void* const record = layout_known_ ? clip_record_(header, number) : nullptr;
    // One that repeats would be taken away after its first round, one that holds at its end. The core ends those.
    const bool ends_itself = !holds && record && !clip_record_loops(layout_, record);
    const int slot = add_layer_(npc, number, ends_itself, 0);
    if (slot < 0)
        return -1;
    latch_layer_(npc, slot);
    weigh_layer_(npc, slot, static_cast<float>(weight));
    // The engine divides the time played, and the time left of the clip, by these: they are seconds. One that ends
    // itself has to fit both into its length.
    const auto fades = static_cast<float>(ends_itself ? std::clamp(fade, 0.0, seconds / 2) : std::max(0.0, fade));
    const std::uint32_t at = static_cast<std::uint32_t>(slot) * sizeof(float);
    write(npc, layer_fade_in_->at + at, fades);
    write(npc, layer_fade_out_->at + at, ends_itself ? fades : 0.0f);
    return slot;
}

bool ActuationModule::layer_plays(Handle who, int layer, const std::string& sequence) const
{
    void* const npc = npc_of(who);
    const int number = npc && add_layer_ ? number_of(npc, sequence) : -1;
    if (number < 0 || layer < 0 || layer >= read<int>(npc, layer_count_->at))
        return false;
    const auto slot = static_cast<std::uint32_t>(layer);
    return read<unsigned char>(npc, layer_active_->at + slot) != 0 &&
           read<int>(npc, layer_sequence_->at + slot * sizeof(int)) == number;
}

bool ActuationModule::stop_layer(Handle who, int layer, const std::string& sequence, double fade)
{
    if (!layer_plays(who, layer, sequence))
        return false;
    remove_layer_(npc_of(who), layer, static_cast<float>(fade), 0);
    return true;
}

bool ActuationModule::drop_layer(Handle who, int layer, const std::string& sequence)
{
    if (!drop_layer_ || !layer_plays(who, layer, sequence))
        return false;
    drop_layer_(npc_of(who), layer);
    return true;
}

int ActuationModule::on_add_layer(void* npc, int sequence, bool ends_itself, int extra)
{
    if (npc)
    {
        // Players and props come here too; only a soldier the core knows can have a face to put away.
        const auto lock = self->host_->guard();
        self->core_->make_room(self->handle_of(npc));
    }
    return self->game_layer_(npc, sequence, ends_itself, extra);
}

// The game hands the body of who plays a death over to the physics in the middle of the clip, and the physics finish
// the fall. Of a living man it calls that an error and takes his weapons and his body all the same.
bool ActuationModule::takes_body(const void* npc, const void* event) const
{
    const bool is_short = (read<std::uint32_t>(event, event_flags_->at) & static_cast<std::uint32_t>(short_id_)) != 0;
    const std::int64_t id = is_short ? static_cast<std::int64_t>(read<std::uint16_t>(event, event_short_id_->at))
                                     : static_cast<std::int64_t>(read<std::int32_t>(event, event_id_->at));
    return id == ragdoll_ && read<unsigned char>(npc, life_state_->at) == alive_;
}

bool ActuationModule::on_anim_event(void* npc, const void* event, int arg)
{
    if (npc && event && self->takes_body(npc, event))
    {
        const auto lock = self->host_->guard();
        if (self->core_->keeps_body(self->handle_of(npc)))
            return true; // done with, nobody else is asked
    }
    return self->anim_event_(npc, event, arg);
}

bool ActuationModule::is_body(Handle who) const
{
    const Remains* const remains = service_of<Remains>(*host_, "remains");
    return remains && remains->is_body(who);
}

bool ActuationModule::pose_body(Handle body, const std::string& sequence, const Vec3& at, double yaw, double until)
{
    Remains* const remains = service_of<Remains>(*host_, "remains");
    return remains && remains->pose_body(body, sequence, at, yaw, until);
}

bool ActuationModule::set_present_health(Handle who, int health)
{
    void* const npc = npc_of(who);
    if (!npc || !set_health_)
        return false;
    set_health_(npc, health);
    return true;
}

bool ActuationModule::stop_clip(Handle who)
{
    void* const npc = npc_of(who);
    if (!npc || !anim_stop_)
        return false;
    if (clip_runs(who))
        anim_stop_(npc);
    return true;
}

// The game and every player work out how far a clip is from the time it began, so that is what moves.
double ActuationModule::skip_ahead(Handle who, double seconds)
{
    void* const npc = npc_of(who);
    const void* const header = npc && start_time_ && clip_runs(who) ? model_header_(npc) : nullptr;
    const double whole = header ? clip_length_(npc, header, read<int>(npc, sequence_now_->at)) : 0;
    const double began = host_->time() - seconds;
    if (seconds <= 0 || whole <= seconds || began < 0)
        return 0;
    start_time_(npc, static_cast<float>(began));
    return seconds;
}

// The game asks the same at the end of the tick, under the same conditions, and then finds it done.
void ActuationModule::begin_fade(Handle who)
{
    void* const npc = npc_of(who);
    if (!npc || !begin_blend_ || read<unsigned char>(npc, blends_off_->at) != 0 ||
        (read<std::uint32_t>(npc, blend_flags_->at) & static_cast<std::uint32_t>(blend_skips_)) != 0)
        return;
    begin_blend_(static_cast<unsigned char*>(npc) + transition_->at, read<int>(npc, sequence_now_->at),
                 read<int>(npc, restarts_->at));
}

// The game's list of moving bodies feeds the fades. It takes a body off in the 2nd tick in a row in which its clip does
// not run, and marks the 1st one here. The clip before is then as old as that tick, and its fade over before it began.
bool ActuationModule::follow_ended_clip(Handle who)
{
    void* const npc = npc_of(who);
    if (!npc || !idle_tick_ || read<unsigned char>(npc, idle_tick_->at) == 0)
        return false;
    write(npc, idle_tick_->at, static_cast<unsigned char>(0));
    return true;
}

void ActuationModule::hurry_fades(Handle who, double seconds)
{
    void* const npc = npc_of(who);
    if (!npc || fades_most_ <= 0)
        return;
    const std::int64_t count = std::min<std::int64_t>(fades_most_, read<int>(npc, fade_count_->at));
    for (std::int64_t i = 0; i < count; ++i)
    {
        const std::uint32_t at = fades_->at + static_cast<std::uint32_t>(i) * fade_stride_;
        const auto most = static_cast<float>(seconds);
        if (read<unsigned char>(npc, at + fade_active_->at) != 0 && read<float>(npc, at + fade_seconds_->at) > most)
            write(npc, at + fade_seconds_->at, most);
    }
}

bool ActuationModule::clip_runs(Handle who) const
{
    const void* const npc = npc_of(who);
    return npc && read<unsigned char>(npc, at_.scripted_anim) != 0;
}

bool ActuationModule::signal_clip(Handle who, std::string_view activity, ModelSequence& out) const
{
    void* const npc = npc_of(who);
    if (!npc || !activity_id_ || !translate_ || !sequence_ || !modifiers_ || !modifier_count_ || !sequence_name_ ||
        !sequence_seconds_)
        return false;
    const int plain = activity_id_(std::string(activity).c_str());
    if (plain < 0)
        return false;
    // As the game does for its own signals: the form for his stance first, then what fits his weapon.
    const int index = sequence_(npc, translate_(npc, plain, nullptr),
                                static_cast<const unsigned char*>(npc) + modifiers_->at,
                                read<int>(npc, modifier_count_->at));
    const char* const name = index < 0 ? nullptr : sequence_name_(npc, index);
    if (!name)
        return false;
    out.name = name;
    out.index = index;
    out.seconds = sequence_seconds_(npc, name);
    return out.seconds > 0;
}

bool ActuationModule::listed_signal(Handle who, std::string_view use, ModelSequence& out) const
{
    void* const npc = npc_of(who);
    const Repertoire* const all = npc ? service_of<Repertoire>(*host_, "repertoire") : nullptr;
    if (!all)
        return false;
    const std::vector<std::string> uses = all->uses();
    if (std::find(uses.begin(), uses.end(), use) == uses.end())
        return false;
    ClipAsk ask;
    ask.use = std::string(use);
    ask.npc = who;
    ClipPick pick;
    std::string why_not;
    // Only 1 clip of his whole body is a signal here.
    if (!all->pick(ask, pick, why_not) || pick.layer || pick.parts.size() != 1)
        return false;
    out.name = pick.parts.front().sequence;
    out.index = number_of(npc, out.name);
    out.seconds = pick.seconds;
    return out.index >= 0 && out.seconds > 0;
}

bool ActuationModule::endangered(Handle who) const
{
    const void* const npc = npc_of(who);
    if (!npc)
        return false;
    for (const int bit : {hurt_light_, hurt_heavy_, in_danger_, danger_area_})
        if (bit >= 0 && has_condition(npc, bit))
            return true;
    return false;
}

void ActuationModule::end_throw(Handle who)
{
    const auto thrown = throws_.find(who);
    if (thrown == throws_.end())
        return;
    const Throw done = thrown->second;
    throws_.erase(thrown);
    void* const npc = done.weapon == kNoHandle ? nullptr : npc_of(who);
    if (npc)
        write(npc, at_.grenade_weapon, done.own == kNoHandle ? nullptr : host_->entity(done.own));
}

Handle ActuationModule::carrier(Handle weapon) const
{
    const void* const it = host_->entity(weapon);
    const Handle who = it ? read<Handle>(it, at_.weapon_owner) : kNoHandle;
    return who != kNoHandle && host_->entity(who) ? who : kNoHandle;
}

bool ActuationModule::aim_throw(Handle who, const Vec3* at, Handle weapon, std::string& error)
{
    void* const npc = npc_of(who);
    void* const enemy = npc ? host_->entity(read<Handle>(npc, at_.enemy)) : nullptr;
    if (!enemy)
    {
        error = "he has no enemy";
        return false;
    }
    end_throw(who);
    void* const other = weapon == kNoHandle ? nullptr : host_->entity(weapon);
    if (weapon != kNoHandle && (!other || !at))
    {
        error = other ? "a throw with another weapon needs a place" : "the weapon is gone";
        return false;
    }
    if (!other && !read<const void*>(npc, at_.grenade_weapon))
    {
        error = "he has no grenade weapon";
        return false;
    }
    if (!can_throw_ || (at && !grenade_target_))
    {
        error = "this game build has no known way to throw there";
        return false;
    }
    if (at)
    {
        Throw next;
        next.at = *at;
        if (other)
        {
            next.weapon = weapon;
            next.own = handle_of(read<const void*>(npc, at_.grenade_weapon));
            write(npc, at_.grenade_weapon, other);
        }
        throws_[who] = next;
    }
    // Asked with the point in place, so the arc that is tested is the arc of this throw.
    const Vec3 hand = eye_of(npc);
    if (can_throw_(npc, enemy, &hand, 0, 1))
        return true;
    end_throw(who);
    error = "the game finds no arc for the throw";
    return false;
}

bool ActuationModule::at_corner_step(Handle who) const
{
    BodyFacts facts;
    return body(who, facts) && facts.alive && steps_out(facts.corner);
}

CornerStep ActuationModule::corner_step(int schedule) const
{
    const auto step = corner_steps_.find(schedule);
    return step == corner_steps_.end() ? CornerStep::none : step->second;
}

int ActuationModule::corner_instead(Handle who, CornerStep step)
{
    const int number = step == CornerStep::none ? -1 : corner_first_[static_cast<std::size_t>(step) - 1];
    if (number >= 0 && !is_out(step))
        out_.erase(who);
    return number;
}

float ActuationModule::throw_stamp(Handle who) const
{
    const void* const npc = npc_of(who);
    return npc ? read<float>(npc, at_.next_throw) : 0;
}

bool ActuationModule::set_enemy(Handle who, Handle target, std::string& error)
{
    void* const npc = npc_of(who);
    void* const enemy = host_->entity(target);
    if (!npc || !enemy || npc == enemy)
    {
        error = "the target is gone";
        return false;
    }
    if (!set_enemy_)
    {
        error = "this game build has no known way to set an enemy";
        return false;
    }
    set_enemy_(npc, enemy);
    return true;
}

bool ActuationModule::set_health(Handle who, int most, std::string& error)
{
    void* const npc = npc_of(who);
    if (!npc || !set_max_health_ || !set_health_)
    {
        error = npc ? "this game build has no known way to set it" : "he is gone";
        return false;
    }
    set_max_health_(npc, most);
    set_health_(npc, most);
    return true;
}

bool ActuationModule::set_shield(Handle who, int most, std::string& error)
{
    void* const npc = npc_of(who);
    if (!npc || !set_shield_health_ || !max_shield_ || !shield_)
    {
        error = npc ? "this game build has no known way to set it" : "he is gone";
        return false;
    }
    // The game's script function writes the field and marks the entity as changed. The call that sets the shield
    // marks the same entity, but only when the value changes.
    write(npc, max_shield_->at, most);
    if (read<int>(npc, shield_->at) == most)
        set_shield_health_(npc, 0);
    set_shield_health_(npc, most);
    return true;
}

bool ActuationModule::give_weapon(Handle who, const std::string& name, std::string& error)
{
    void* const npc = npc_of(who);
    if (!npc || !find_weapon_ || !give_weapon_ || !hold_weapon_ || !free_slot_ || !carried_weapon_ || !take_weapon_ ||
        !inventory_ || !weapons_ || !slot_kind_)
    {
        error = npc ? "this game build has no known way to give it" : "he is gone";
        return false;
    }
    const void* const info = find_weapon_(name.c_str());
    if (!info)
    {
        error = "this level has not loaded " + name;
        return false;
    }
    void* const inventory = static_cast<unsigned char*>(npc) + inventory_->at;
    const void* const had = carried_weapon_(inventory, name.c_str());
    const void* const holds = weapon_of(npc);
    // One he keeps would be drawn by the game's own scripts as soon as his hands are empty.
    std::vector<Handle> slots(weapons_->size / sizeof(Handle), kNoHandle);
    Handle held = kNoHandle, given = kNoHandle;
    for (std::size_t at = 0; at < slots.size(); ++at)
    {
        const Handle one = read<Handle>(npc, weapons_->at + at * sizeof(Handle));
        const void* const weapon = one == kNoHandle ? nullptr : host_->entity(one);
        if (!weapon)
            continue;
        slots[at] = one;
        if (weapon == holds)
            held = one;
        if (weapon == had)
            given = one;
    }
    const Handle old = superseded_weapon(slots, static_cast<std::size_t>(heavy_slot_), held, given,
                                         read<int>(info, slot_kind_->at) == heavy_slot_kind_);
    const auto take_old = [&] {
        if (void* const weapon = old == kNoHandle ? nullptr : host_->entity(old))
            take_weapon_(npc, weapon);
    };
    bool taken = false;
    if (!had)
    {
        // How many weapons fit is up to the game mode. Without room the game raises a script error, which ends the
        // level. It makes room by itself for players only.
        constexpr unsigned char no_slot = 0xff; // the game's own answer
        if (free_slot_(npc, info) == no_slot)
        {
            take_old();
            taken = true;
        }
        if (free_slot_(npc, info) == no_slot)
        {
            error = "he has no room for " + name;
            return false;
        }
        give_weapon_(npc, name.c_str());
    }
    hold_weapon_(npc, 0, name.c_str()); // slot 0 is the one he fires with
    const void* const carried = carried_weapon_(inventory, name.c_str());
    if (!carried || carried != weapon_of(npc))
    {
        error = "the game did not put " + name + " into his hands";
        return false;
    }
    // Last where there was room, so that he is never without one.
    if (!taken)
        take_old();
    return true;
}

const void* ActuationModule::model_record(void* models, int index) const
{
    const void* const model = virtual_at<ModelByIndexFn>(models, model_by_index_slot_)(models, index);
    return model ? virtual_at<OfModelFn>(models, model_record_slot_)(models, model) : nullptr;
}

std::shared_ptr<const ModelFacts> ActuationModule::model_facts(void* models, int index) const
{
    if (const auto known = model_facts_.find(index); known != model_facts_.end())
        return known->second;
    const void* const record = model_record(models, index);
    if (!record)
        return nullptr;
    // Null for a model that shares no clips with others.
    const void* const shared = virtual_at<OfModelFn>(models, shared_model_slot_)(models, record);
    const auto facts = std::make_shared<ModelFacts>(read_skeleton(layout_, hit_boxes_, record));
    // The game's reader of clips asks its header of an entity for these 2 and nothing else.
    std::vector<unsigned char> header(std::max(model_bones_, model_shared_) + sizeof(void*));
    std::memcpy(header.data() + model_bones_, &record, sizeof(record));
    std::memcpy(header.data() + model_shared_, &shared, sizeof(shared));
    const int clips = shared ? read<int>(shared, shared_clip_count_) : read<int>(record, own_clip_count_);
    const std::vector<std::string>& spare = core_->settings().spare_actions;
    // No clip at all: they are not there yet, which says nothing about the model.
    if (clips > 0)
        read_actions(
            layout_, clips, [&](int number) { return clip_record_(header.data(), number); },
            [&](const std::string& action) {
                // A model can bring names of its own, which nothing in the game asks for.
                const int id = activity_id_(action.c_str());
                return id >= 0 && id < activities_ &&
                       std::none_of(spare.begin(), spare.end(),
                                    [&](const std::string& start) { return action.starts_with(start); });
            },
            *facts);
    if (facts->actions_known)
        model_facts_.emplace(index, facts);
    return facts;
}

bool ActuationModule::fits(Handle who, const std::string& name, std::string& error) const
{
    void* const npc = npc_of(who);
    void* const models =
        npc && fit_known_ ? read<void*>(reinterpret_cast<const void*>(host_->image().base + model_info_), 0) : nullptr;
    const int index = models ? virtual_at<ModelIndexFn>(models, model_index_slot_)(models, name.c_str()) : 0;
    const int has = models ? read<short>(npc, model_index_->at) : 0;
    // set_model says what is wrong with a model that is not loaded.
    if (index <= 0 || has <= 0 || index == has)
        return true;
    // The model he wears tells whether this way to a model leads to the one the game itself uses.
    const void* const header = model_header_(npc);
    if (!header || read<const void*>(header, model_bones_) != model_record(models, has))
    {
        if (!std::exchange(fit_doubt_told_, true))
            plugin::warn("actuation: the game's list of models does not lead to the model of an NPC, so whether another "
                         "one fits is not checked");
        return true;
    }
    const auto worn = model_facts(models, has), other = model_facts(models, index);
    const std::string lacks = worn && other ? misfit(*worn, *other) : std::string();
    if (lacks.empty())
        return true;
    error = "the model " + name + " does not fit who wears " + model(who) + ": " + lacks;
    return false;
}

// The game's script call for this refuses NPCs outside its PvE mode with an error that ends the match. That mode uses
// the call below for them, which starts their animation, attachments and hull again on the new model.
bool ActuationModule::set_model(Handle who, const std::string& name, std::string& error)
{
    void* const npc = npc_of(who);
    void* const models =
        set_model_ ? read<void*>(reinterpret_cast<const void*>(host_->image().base + model_info_), 0) : nullptr;
    if (!npc || !models)
    {
        error = npc ? "this game build has no known way to give it" : "he is gone";
        return false;
    }
    // Asked first, since the game puts its error model on him for one that is not loaded.
    const int index = virtual_at<ModelIndexFn>(models, model_index_slot_)(models, name.c_str());
    if (index <= 0)
    {
        error = "this level has not loaded " + name;
        return false;
    }
    if (read<short>(npc, model_index_->at) == index)
        return true;
    // Somebody may have set his idle or walk animation. The game keeps the number, which is another animation in another
    // model, so they go over by name. What the new model lacks ends.
    const auto name_of = [&](int number) {
        const char* const words = number >= 0 ? sequence_name_(npc, number) : nullptr;
        return std::string(words ? words : "");
    };
    const void* const navigator = read<const void*>(npc, at_.navigator);
    const void* const path = navigator ? read<const void*>(navigator, path_->at) : nullptr;
    const std::string idle = name_of(read<int>(npc, idle_sequence_->at));
    const std::string walk = name_of(path ? read<int>(path, move_sequence_->at) : -1);
    set_model_(npc, name.c_str());
    const auto take_over = [&](const std::string& clip, OnNpcFn clear, NamedClipFn set) {
        if (clip.empty())
            return;
        clear(npc);
        if (const int number = number_of(npc, clip); number >= 0)
            set(npc, names_of(npc)->names[static_cast<std::size_t>(number)].c_str());
    };
    take_over(idle, clear_idle_, set_idle_);
    take_over(walk, clear_move_, set_move_);
    if (read<short>(npc, model_index_->at) == index)
        return true;
    error = "the game did not give him " + name;
    return false;
}

bool ActuationModule::has_ai_settings(const std::string& name) const
{
    return find_ai_settings_ && find_ai_settings_(name.c_str()) >= 0;
}

std::string ActuationModule::ai_settings_model(const std::string& name) const
{
    const int row = find_ai_settings_ && type_model_ ? find_ai_settings_(name.c_str()) : -1;
    const auto* const rows =
        read<const unsigned char*>(reinterpret_cast<const void*>(host_->image().base + ai_settings_), 0);
    if (!rows || row < 0)
        return {};
    // Letters of a fixed number in the record itself.
    const auto* const words = reinterpret_cast<const char*>(
        rows + static_cast<std::size_t>(row) * ai_settings_stride_ + type_model_->at);
    return std::string(words, std::find(words, words + type_model_->size, '\0'));
}

bool ActuationModule::model_loaded(const std::string& model) const
{
    void* const models =
        model_info_ ? read<void*>(reinterpret_cast<const void*>(host_->image().base + model_info_), 0) : nullptr;
    if (!models || model.empty())
        return false;
    const auto has = [&](const std::string& name) {
        return virtual_at<ModelIndexFn>(models, model_index_slot_)(models, name.c_str()) > 0;
    };
    // The game's own settings still use the folder's name in the source files.
    constexpr std::string_view source = "models/";
    return has(model) || (model.starts_with(source) && has("mdl/" + model.substr(source.size())));
}

bool ActuationModule::ai_types(std::vector<AiType>& out) const
{
    const auto global = [&](std::uint32_t at) { return reinterpret_cast<const void*>(host_->image().base + at); };
    const auto* const rows = ai_settings_count_ ? read<const unsigned char*>(global(ai_settings_), 0) : nullptr;
    if (!rows)
        return false;
    const int count = read<int>(global(ai_settings_count_), 0);
    for (int row = 0; row < count; ++row)
    {
        const unsigned char* const record = rows + static_cast<std::size_t>(row) * ai_settings_stride_;
        const auto words = [&](std::size_t which) {
            const auto* const text = reinterpret_cast<const char*>(record + type_words_[which]->at);
            return std::string(text, std::find(text, text + type_words_[which]->size, '\0'));
        };
        AiType type;
        type.name = words(0);
        type.base = words(1);
        type.title = words(2);
        type.model = words(3);
        type.weapon = words(4);
        type.mechanical = record[type_flags_[0]->at] != 0;
        type.non_combat = record[type_flags_[1]->at] != 0;
        type.loaded = model_loaded(type.model);
        if (!type.name.empty() && !type.base.empty())
            out.push_back(std::move(type));
    }
    return true;
}

bool ActuationModule::set_ai_settings(Handle who, const std::string& name, std::string& error)
{
    void* const npc = npc_of(who);
    if (!npc || !set_ai_settings_ || !find_ai_settings_)
    {
        error = npc ? "this game build has no known way to give it" : "he is gone";
        return false;
    }
    if (!has_ai_settings(name))
    {
        error = "the game has no AI settings " + name;
        return false;
    }
    set_ai_settings_(npc, name.c_str());
    return true;
}

bool ActuationModule::look(Handle who, const Vec3& at, double seconds)
{
    void* const npc = npc_of(who);
    // Only NPCs of the kind that owns this very call have a head to turn.
    if (!npc || !add_look_ || look_slot_ == 0 || virtual_at<LookTargetFn>(npc, look_slot_) != add_look_)
        return false;
    const ActuationSettings& how = core_->settings();
    add_look_(npc, &at, static_cast<float>(how.look_importance), static_cast<float>(seconds),
              static_cast<float>(how.look_ramp_s));
    return true;
}

bool ActuationModule::turn_to(Handle who, const Vec3& at)
{
    void* const npc = npc_of(who);
    void* const motor = npc && motor_ ? read<void*>(npc, motor_->at) : nullptr;
    if (!motor || !ideal_yaw_)
        return false;
    ideal_yaw_(motor, &at);
    return true;
}

// ---- the game asks

double ActuationModule::precision(void* npc, void* target) const
{
    const double bias = core_->precision_bias(handle_of(npc));
    return std::clamp(precision_(npc, target) + bias, 0.0, 1.0);
}

const ModelClip* ActuationModule::relaxed_walk(void* npc) const
{
    const Handle who = handle_of(npc);
    CornerTurn::Input route;
    if (!core_->settings().patrol_turns || npc_of(who) != npc || !relaxed(who) || threatened(who) ||
        !corner(who, route))
        return nullptr;
    const ModelClips* const known = core_->clips(who);
    ClipWish wish;
    wish.use = clip_use_name(ClipUse::relaxed_walk);
    return known ? known->choose(wish, core_->clip_settings()) : nullptr;
}

void ActuationModule::on_regulator(void* npc)
{
    self->regulator_(npc);
    const auto lock = self->host_->guard();
    const Offsets& at = self->at_;
    const void* const held = self->weapon_of(npc);
    if (!held)
        return;
    FireRanges own;
    own.burst_min = read<int>(npc, at.burst_min);
    own.burst_max = read<int>(npc, at.burst_max);
    own.rest_min = read<float>(npc, at.rest_min);
    own.rest_max = read<float>(npc, at.rest_max);
    const FireRanges out = self->core_->shape(self->handle_of(npc), own, read<int>(held, at.clip_size));
    write(npc, at.burst_min, out.burst_min);
    write(npc, at.burst_max, out.burst_max);
    write(npc, at.rest_min, static_cast<float>(out.rest_min));
    write(npc, at.rest_max, static_cast<float>(out.rest_max));
}

// Every shot of an NPC comes through here: the event of the attack clip, each round of a burst weapon and a script.
void ActuationModule::on_fire(void* weapon, void* from, void* way, void* info)
{
    if (weapon && self->at_.weapon_owner != 0)
    {
        const auto lock = self->host_->guard();
        const Handle who = read<Handle>(weapon, self->at_.weapon_owner);
        if (self->npc_of(who) && !self->core_->bullet(who, self->host_->time()))
            return;
    }
    self->fire_(weapon, from, way, info);
}

Slot ActuationModule::foreseen(void* weapon, Slot claimed)
{
    if (!weapon || !static_cast<std::uint8_t>(claimed) || self->at_.weapon_owner == 0)
        return claimed;
    const auto lock = self->host_->guard();
    return self->npc_of(read<Handle>(weapon, self->at_.weapon_owner)) ? 0 : claimed;
}

void* ActuationModule::on_bolt(void* weapon, void* from, void* way, float speed, Slot a, Slot b, Slot c,
                               Slot predicted, Slot d, Slot e, Slot f)
{
    return self->bolt_(weapon, from, way, speed, a, b, c, foreseen(weapon, predicted), d, e, f);
}

void* ActuationModule::on_missile(void* weapon, Slot a, void* from, void* way, Slot b, Slot c, Slot d, Slot e,
                                  Slot predicted, Slot f, Slot g, Slot h, Slot i)
{
    return self->missile_(weapon, a, from, way, b, c, d, e, foreseen(weapon, predicted), f, g, h, i);
}

void* ActuationModule::on_grenade(void* weapon, void* from, void* way, float fuse, Slot a, Slot b, Slot c,
                                  Slot predicted, Slot d)
{
    return self->grenade_(weapon, from, way, fuse, a, b, c, foreseen(weapon, predicted), d);
}

float ActuationModule::on_precision(void* npc, void* target)
{
    const auto lock = self->host_->guard();
    return static_cast<float>(self->precision(npc, target));
}

void ActuationModule::on_trajectory(void* npc, void* target, const Vec3* source, void* weapon, Vec3* out)
{
    self->trajectory_(npc, target, source, weapon, out);
    const auto lock = self->host_->guard();
    const Offsets& at = self->at_;
    // A shot the game made miss on purpose stays a miss.
    if (!target || !weapon || read<float>(npc, at.miss_time) == static_cast<float>(self->host_->time()))
        return;
    unsigned flags = static_cast<unsigned>(self->shot_standard_);
    if (read<unsigned char>(weapon, at.compensates_gravity) && read<float>(weapon, at.gravity_scale) > 0)
        flags |= static_cast<unsigned>(self->shot_gravity_);
    const Vec3 no_offset;
    Vec3 perfect;
    self->shot_direction_(npc, target, source, &no_offset, weapon, flags, &perfect);
    // The lift for the fall of the shot is what the 2 directions differ by.
    Vec3 level = perfect;
    const unsigned lift = static_cast<unsigned>(self->shot_gravity_);
    if ((flags & lift) != 0)
        self->shot_direction_(npc, target, source, &no_offset, weapon, flags & ~lift, &level);
    const Vec3 from = source ? *source : self->eye_of(npc);
    const double low = read<float>(weapon, at.spread_low), high = read<float>(weapon, at.spread_high);
    const double spread = low + (high - low) * self->precision(npc, target);
    Vec3 aimed;
    if (length(perfect) > 0 &&
        self->core_->aim(self->handle_of(npc), self->handle_of(target), from, perfect, level, spread, aimed))
        *out = aimed;
}

void ActuationModule::on_parse(void* asset, void* keys, void* out, void* context)
{
    self->parse_(asset, keys, out, context);
    if (!keys || !out)
        return;
    const auto lock = self->host_->guard();
    const auto has = [&](const char* key) { return self->key_find_(keys, key, false) != nullptr; };
    BurstKeys authored;
    authored.plain_min = has("npc_min_burst");
    authored.plain_max = has("npc_max_burst");
    authored.any_precision = has("npc_min_burst_min_precision") || has("npc_max_burst_min_precision") ||
                             has("npc_min_burst_max_precision") || has("npc_max_burst_max_precision");
    const Offsets& at = self->at_;
    BurstFields fields{read<int>(out, at.plain_min), read<int>(out, at.plain_max), read<int>(out, at.low_min),
                       read<int>(out, at.low_max),   read<int>(out, at.high_min),  read<int>(out, at.high_max)};
    if (!repair_burst(authored, fields))
    {
        self->repaired_.erase(asset);
        return;
    }
    self->repaired_.insert(asset);
    write(out, at.low_min, fields.low_min);
    write(out, at.low_max, fields.low_max);
    write(out, at.high_min, fields.high_min);
    write(out, at.high_max, fields.high_max);
}

bool ActuationModule::on_mods(unsigned bits, void* asset, void* out, bool single, bool pve, unsigned extra)
{
    const bool result = self->mods_(bits, asset, out, single, pve, extra);
    const auto lock = self->host_->guard();
    if (!asset || !out || self->repaired_.find(asset) == self->repaired_.end())
        return result;
    const Offsets& at = self->at_;
    const auto fields_of = [&at](const void* block) {
        return BurstFields{read<int>(block, at.plain_min), read<int>(block, at.plain_max),
                           read<int>(block, at.low_min),   read<int>(block, at.low_max),
                           read<int>(block, at.high_min),  read<int>(block, at.high_max)};
    };
    const BurstFields base = fields_of(static_cast<const unsigned char*>(asset) + at.asset_base);
    BurstFields modded = fields_of(out);
    mirror_burst(base, modded);
    write(out, at.low_min, modded.low_min);
    write(out, at.low_max, modded.low_max);
    write(out, at.high_min, modded.high_min);
    write(out, at.high_max, modded.high_max);
    return result;
}

int ActuationModule::on_sequence(void* npc, int activity, const void* modifiers, int count)
{
    if (npc && (activity == self->walk_casual_ || activity == self->walk_))
    {
        const auto lock = self->host_->guard();
        // Other things that have clips ask here too; only an NPC the core knows passes.
        if (const ModelClip* const clip = self->relaxed_walk(npc))
            return clip->sequence;
    }
    return self->sequence_(npc, activity, modifiers, count);
}

// The end of a scripted clip leaves him in the idle state until he thinks again, and in that state the game picks an
// idle for a man at ease, in the middle of a fight.
int ActuationModule::on_stance_activity(void* npc, int activity)
{
    const int own = self->stance_activity_(npc, activity);
    if (!npc || own != static_cast<int>(self->idle_casual_))
        return own;
    const auto lock = self->host_->guard();
    const bool enemy = read<Handle>(npc, self->at_.enemy) != kNoHandle;
    return self->core_->idles_alert(self->handle_of(npc), enemy) ? static_cast<int>(self->idle_combat_) : own;
}

int ActuationModule::on_start_activity(void* npc)
{
    const int own = self->start_activity_(npc);
    if (own != self->start_move_)
        return own;
    const auto lock = self->host_->guard();
    const int walk = static_cast<int>(self->start_walk_);
    return self->relaxed_walk(npc) && self->sequence_(npc, walk, nullptr, 0) >= 0 ? walk : own;
}

void* ActuationModule::on_corner(void* npc, float range)
{
    {
        const auto lock = self->host_->guard();
        const Handle next = self->core_->outgoing(self->handle_of(npc));
        if (void* const entity = next == kNoHandle ? nullptr : self->host_->entity(next))
            return entity;
    }
    return self->corner_(npc, range);
}

// ---- facing the enemy and firing while he moves

void ActuationModule::read_fighting(const FightingLegSettings& rule)
{
    backward_ = fight_run_ = -1;
    sprints_.clear();
    backward_name_ = rule.backward;
    const char* lacks = nullptr;
    if (!move_and_shoot_ || !set_movement_activity_ || !activity_id_)
        lacks = "this game build lacks the calls";
    else if (rule.backward.empty())
        lacks = "actuation.json has no \"fighting_leg\"";
    else
    {
        backward_ = activity_id_(rule.backward.c_str());
        fight_run_ = activity_id_(rule.run.c_str());
        for (const std::string& name : rule.sprints)
        {
            const int id = activity_id_(name.c_str());
            if (id >= 0)
                sprints_.push_back(id);
            else
                plugin::warn("%s: the game has no activity %s", kSettingsFile, name.c_str());
        }
        if (backward_ < 0 || fight_run_ < 0)
            lacks = "the game has no activity of the names in \"fighting_leg\"";
    }
    way_groups_.clear();
    for (const WayClipSettings::Group& named : way_rule_.groups)
    {
        WayGroup group;
        group.blend = activity_id_ ? activity_id_(named.blend.c_str()) : -1;
        for (const std::string& name : named.clips)
            if (const int id = activity_id_ ? activity_id_(name.c_str()) : -1; id >= 0)
                group.clips.push_back(id);
            else
                plugin::warn("%s: the game has no activity %s", kSettingsFile, name.c_str());
        if (group.blend >= 0)
            way_groups_.push_back(std::move(group));
        else
            plugin::warn("%s: the game has no activity %s", kSettingsFile, named.blend.c_str());
    }
    if (lacks && !told_fighting_)
        plugin::warn("actuation: soldiers turn their backs when they move away from an enemy, %s", lacks);
    told_fighting_ = told_fighting_ || lacks != nullptr;
    if (lacks)
        backward_ = -1;
}

bool ActuationModule::can_fight_moving(Handle who) const
{
    // His own model decides: without a clip for backing away with the weapon up the game would slide him.
    ModelSequence clip;
    return backward_ >= 0 && npc_of(who) && signal_clip(who, backward_name_, clip);
}

bool ActuationModule::enemy_distance(Handle who, double& out) const
{
    const void* const npc = npc_of(who);
    if (!npc || !enemy_distance_)
        return false;
    out = read<float>(npc, enemy_distance_->at);
    return true;
}

bool ActuationModule::keep_running(Handle who)
{
    void* const npc = npc_of(who);
    void* const navigator = npc ? read<void*>(npc, at_.navigator) : nullptr;
    const void* const path = navigator ? read<const void*>(navigator, at_.path) : nullptr;
    if (!path || !set_movement_activity_ || fight_run_ < 0)
        return false;
    const int now = read<int>(path, at_.path_activity);
    if (std::find(sprints_.begin(), sprints_.end(), now) != sprints_.end())
        set_movement_activity_(navigator, fight_run_);
    // The game holds his fire for a fixed time from such a start. The clip is what it waits for, so it ends with it.
    const auto began = std::find(plain_starts_.begin(), plain_starts_.end(), who);
    if (began != plain_starts_.end() && try_start_move_ && read<int>(navigator, start_plays_->at) == 0)
    {
        plain_starts_.erase(began);
        void* const overlay = static_cast<unsigned char*>(npc) + overlay_at_;
        if (read<int>(overlay, overlay_state_->at) == kOverlayHolds)
            write(overlay, overlay_until_->at, 0.0f);
    }
    return true;
}

// Whether his enemy stands further to the side than the game starts a fighting move at.
bool ActuationModule::starts_plain(const void* npc) const
{
    const void* const enemy = host_->entity(read<Handle>(npc, at_.enemy));
    const auto* const rows =
        read<const unsigned char*>(reinterpret_cast<const void*>(host_->image().base + ai_settings_), 0);
    const int row = read<int>(npc, at_.settings_index);
    if (!enemy || !rows || row < 0 || !local_angles_)
        return false;
    const float cosine = read<float>(rows, static_cast<std::size_t>(row) * ai_settings_stride_ + faces_to_start_->at);
    return core_->starts_plain(handle_of(npc), read<Vec3>(npc, at_.origin), read<Vec3>(npc, local_angles_->at).y,
                               read<Vec3>(enemy, at_.origin), cosine);
}

// Who may fire on the move but does not face his enemy gets no start clip from the game: his body sets off at full
// speed in a direction his feet do not go. The wider reach of a fighting leg makes that the common case, so for the
// choice of the clip he is a plain runner: he turns into the way with an authored start and fights from there.
bool ActuationModule::on_try_start_move(void* npc, bool turns_only)
{
    ActuationModule& me = *self;
    {
        const auto lock = me.host_->guard();
        me.starting_ = npc;
        me.started_plain_ = false;
    }
    const bool started = me.try_start_move_(npc, turns_only);
    const auto lock = me.host_->guard();
    me.starting_ = nullptr;
    const Handle who = npc ? me.handle_of(npc) : kNoHandle;
    std::erase(me.plain_starts_, who);
    if (started && me.started_plain_)
        me.plain_starts_.push_back(who);
    me.core_->start_tried(who, started, me.started_plain_);
    return started;
}

// The game asks here whether he may face his enemy and fire on the move. Its rule of distance is 1 number for his
// kind of NPC. For a soldier on a fighting leg the question is put with that rule already met, and every other
// test of the game stays: his weapon, his line of sight, what he is allowed.
bool ActuationModule::on_move_and_shoot(void* overlay, bool strict)
{
    ActuationModule& me = *self;
    const auto lock = me.host_->guard();
    void* const npc = overlay ? read<void*>(overlay, me.overlay_outer_->at) : nullptr;
    const double within = npc ? me.core_->fight_within(me.handle_of(npc)) : 0;
    if (within <= 0)
        return me.move_and_shoot_(overlay, strict);
    float* const distance =
        reinterpret_cast<float*>(static_cast<unsigned char*>(npc) + me.enemy_distance_->at);
    const float own = *distance;
    if (own > within)
        return me.move_and_shoot_(overlay, strict);
    *distance = 0;
    const bool can = me.move_and_shoot_(overlay, strict);
    *distance = own;
    if (can && npc == me.starting_ && me.starts_plain(npc))
    {
        me.started_plain_ = true;
        me.overlay_at_ = static_cast<const char*>(overlay) - static_cast<const char*>(npc);
        return false;
    }
    return can;
}

// What he moves with instead of `activity`. The game's clips for a fighter on his way go 1 way off his body each,
// and it puts them on before his body points there: he turns into them at full speed while his feet go another way.
// The clip of the same kind that follows the way shows every way his body can point on it, so a model that has one
// moves with it. Both are asked of his own model, in his stance and with his weapon.
int ActuationModule::way_activity(void* npc, int activity) const
{
    if (!translate_ || !modifiers_ || !modifier_count_)
        return activity;
    for (const WayGroup& group : way_groups_)
    {
        if (std::find(group.clips.begin(), group.clips.end(), activity) == group.clips.end())
            continue;
        const int way = read<int>(npc, way_pose_->at);
        const auto follows = [&](int asked) {
            const int clip = sequence_(npc, translate_(npc, asked, nullptr),
                                       static_cast<const unsigned char*>(npc) + modifiers_->at,
                                       read<int>(npc, modifier_count_->at));
            return std::pair(clip >= 0, clip >= 0 && way >= 0 && has_pose_(npc, clip, way));
        };
        const auto [has, own_follows] = follows(activity);
        return core_->takes_way_clip(handle_of(npc), has && !own_follows, follows(group.blend).second) ? activity
                                                                                                       : group.blend;
    }
    return activity;
}

void ActuationModule::on_movement_activity(void* navigator, int activity)
{
    ActuationModule& me = *self;
    int with = activity;
    if (void* const npc = navigator ? read<void*>(navigator, me.navigator_outer_->at) : nullptr)
    {
        const auto lock = me.host_->guard();
        with = me.way_activity(npc, activity);
    }
    me.movement_activity_(navigator, with);
}

// The game works out here where his body has to point for the clip he moves in, and turns it there afterwards.
namespace
{
// What an entity showed before the game put it back for a shot.
struct Rewound
{
    const void* entity = nullptr;
    int sequence = -1;
    int restarts = 0;
    int after = 0; // the count once it was put back
};
// Put back and restored within 1 command of a player, on the thread that runs it.
thread_local std::vector<Rewound> t_rewound;
} // namespace

void ActuationModule::on_rewind(void* all, void* entity, void* older, void* newer, void* kept, float share)
{
    const ActuationModule& me = *self;
    Rewound now{entity};
    if (entity)
    {
        now.sequence = read<int>(entity, me.sequence_now_->at);
        now.restarts = read<int>(entity, me.restarts_->at);
    }
    me.rewind_(all, entity, older, newer, kept, share);
    if (!entity)
        return;
    now.after = read<int>(entity, me.restarts_->at);
    std::erase_if(t_rewound, [entity](const Rewound& row) { return row.entity == entity; });
    if (now.after != now.restarts)
        t_rewound.push_back(now);
}

// Going back to an older clip and forth again counts as 2 new clips, which nobody saw. The game restores the clip but
// not the count, so the server and every player would blend into the running clip once more, with each shot.
void ActuationModule::on_restore(void* all, void* entity, void* track, void* kept, void* changed)
{
    const ActuationModule& me = *self;
    const auto at = std::find_if(t_rewound.begin(), t_rewound.end(),
                                 [entity](const Rewound& row) { return row.entity == entity; });
    const Rewound before = at == t_rewound.end() ? Rewound{} : *at;
    if (at != t_rewound.end())
        t_rewound.erase(at);
    // A clip that began in between is really new and keeps its count.
    const bool untouched = entity && before.entity == entity && read<int>(entity, me.restarts_->at) == before.after;
    me.restore_(all, entity, track, kept, changed);
    if (untouched && read<int>(entity, me.sequence_now_->at) == before.sequence)
        write(entity, me.restarts_->at, before.restarts);
}

// ---- the game's scripts

double ActuationModule::clip_seconds(Handle who, std::string_view name) const
{
    void* const entity = animated(who);
    const int number = entity && sequence_seconds_ ? number_of(entity, name) : -1;
    if (number < 0)
        return 0;
    return sequence_seconds_(entity, names_of(entity)->names[static_cast<std::size_t>(number)].c_str());
}

double ActuationModule::clip_gives_way(Handle who, std::string_view name) const
{
    void* const entity = animated(who);
    const int number = entity && layout_known_ && clip_fade_out_ ? number_of(entity, name) : -1;
    const void* const header = number < 0 ? nullptr : model_header_(entity);
    const void* const record = header ? clip_record_(header, number) : nullptr;
    return record && !clip_record_loops(layout_, record) ? read<float>(record, clip_fade_out_->at) : 0;
}

bool ActuationModule::script_job(const std::string& job, Handle who, Handle subject, const Vec3* at, double on)
{
    Event facts;
    facts.kind = job;
    facts.time = core_->now();
    facts.source = who;
    facts.subject = subject;
    if (at)
        facts.at(*at);
    facts.set("on", on);
    // A ride follows the line as it hangs.
    if (const WorldApi* const world = service_of<WorldApi>(*host_, "world");
        world && subject != kNoHandle &&
        (job == core_->settings().jobs.ride || job == core_->settings().jobs.rappel))
        if (std::vector<Vec3> points; world->line_points(subject, points))
        {
            std::string text;
            for (const Vec3& point : points)
                text += (text.empty() ? "" : ",") + std::to_string(point.x) + " " + std::to_string(point.y) + " " +
                        std::to_string(point.z);
            facts.set("points", std::string_view(text));
        }
    return script_event(job, facts);
}

bool ActuationModule::script_event(const std::string& job, const Event& facts)
{
    if (job.empty())
        return false;
    if (!script_)
        script_ = service_of<ScriptBridge>(*host_, "script_bridge");
    if (!script_ || !script_->can_run(job))
        return false;
    ScriptValue result;
    std::string used;
    if (script_->run(job, facts, &result, &used) != ScriptStatus::done)
        return false;
    // A job that answers with a flag says by it whether it did the thing.
    return result.type != ScriptType::boolean || result.number != 0;
}

// The scripts forget the rules with each level.
void ActuationModule::tell_hit_rules()
{
    const ActuationSettings& settings = core_->settings();
    if (hit_rules_told_ || settings.jobs.hit_rule.empty())
        return;
    for (std::size_t i = 0; i < settings.hit_rules.size(); ++i)
    {
        Event row;
        row.kind = settings.jobs.hit_rule;
        row.time = core_->now();
        row.set("rule", settings.hit_rules[i]);
        row.set("index", static_cast<double>(i));
        if (!script_event(settings.jobs.hit_rule, row))
            return; // the scripts are not ready, the whole list is told again
    }
    hit_rules_told_ = true;
}

// Every managed soldier gets the script's watch on his hits once.
void ActuationModule::watch_hits()
{
    const std::string& job = core_->settings().jobs.watch_hits;
    if (job.empty() || core_->all().empty())
        return;
    tell_hit_rules();
    for (const Handle who : core_->all())
        if (hits_watched_.find(who) == hits_watched_.end() && script_job(job, who, kNoHandle, nullptr, 1))
            hits_watched_.insert(who);
}

const float* ActuationModule::on_grenade_target(void* npc)
{
    const auto lock = self->host_->guard();
    const auto thrown = self->throws_.find(self->handle_of(npc));
    return thrown == self->throws_.end() ? self->grenade_target_(npc) : &thrown->second.at.x;
}
} // namespace

Module* actuation_module()
{
    static ActuationModule instance;
    return &instance;
}
} // namespace npci
