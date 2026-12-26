// Module `comms`: the voice of every soldier in the game. This file is the only part of comms that touches the game:
// it finds out who hears and sees a soldier, plays the lines through the engine's own sound events, reads the use
// button for taps and turns the events of the other modules into messages. Who says what is decided by bus_core.
// Each place in the game that cannot be trusted switches off only the part that needs it.
#include "../actuation/actuation_api.hpp"
#include "../core/engine_class.hpp"
#include "../core/module.hpp"
#include "../knowledge/knowledge_api.hpp"
#include "../outfit/outfit_api.hpp"
#include "../plugin.hpp"
#include "../script_bridge/script_bridge_api.hpp"
#include "../squad/squad_api.hpp"
#include "../world/world_api.hpp"
#include "bus_core.hpp"
#include "comms_api.hpp"
#include "comms_entries.hpp"
#include "scene_core.hpp"
#include "voice_bank.hpp"
#include "world_facts.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iterator>
#include <limits>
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
constexpr const char* kOwnVoiceTask = "comms.own_voice"; // of script-bridge.json
constexpr char kSettingsFile[] = "comms.json";
constexpr double kRadians = 0.017453292519943295;
// What another module tells of a man who gives up, and of one who fights again.
constexpr char kSurrendered[] = "soldier.surrendered";
constexpr char kRearmed[] = "soldier.rearmed";
// And of one who lies wounded on the ground, and is helped up.
constexpr char kDowned[] = "soldier.downed";
constexpr char kRecovered[] = "soldier.recovered";

using EmitOnEntityFn = float (*)(void*, const char*);
using EmitToPlayerFn = float (*)(void*, void*, const char*);
using StopOnEntityFn = void (*)(void*, const char*);
using SetFootstepTypeFn = void (*)(void*, const char*);
using LookupFn = void (*)(const char*, std::uint64_t*, float*);
using EyeAnglesFn = float* (*)(void*, float*);
using StartTaskFn = void (*)(void*, const void*);

// The engine's task: a number and 1 float.
constexpr std::size_t kTaskId = 0;
constexpr std::size_t kTaskData = 4;

struct Player
{
    Handle who = kNoHandle;
    void* entity = nullptr;
    Vec3 origin;
    int team = 0;
    bool alive = false;
};

// The sounds of a soldier's last line.
struct Playing
{
    std::string aloud; // at himself, empty: not
    std::string radio; // at the players below
    std::vector<Handle> listeners;
};

struct Soldier
{
    SquadId squad = kNoSquad; // the last one he was in
    Handle boss = kNoHandle;  // the player a machine follows
    bool dead = false;
    bool stepped = false; // his footsteps were looked at
};

class CommsModule final : public Module, public CommsApi, public BusWorld
{
  public:
    bool load(Host& host) override;
    void unload() override;
    void configure(Host& host) override;
    void level_start(Host& host) override;
    void removed(void* npc) override;
    void tick(Host& host, double now) override;
    void event(Host& host, const Event& event) override;

    // CommsApi
    CommId say(const CommRequest& request) override
    {
        return bus_->say(*this, request, now());
    }
    LineQuery query(const Event& what) const override
    {
        return bus_->query(*this, what);
    }
    bool cancel(CommId id) override
    {
        return bus_->cancel(id);
    }
    int voice_of(Handle soldier) const override
    {
        return bus_->director.voice_of(soldier);
    }
    void enlist(Handle soldier, SquadId squad, bool leader) override
    {
        if (soldier == kNoHandle)
            return;
        soldiers_[soldier].squad = squad;
        bus_->enlist(*this, soldier, squad, leader);
    }
    void forget(Handle soldier) override
    {
        // Whoever is gone in the middle of a sentence does not finish it in somebody's radio.
        if (bus_->settings().death_cuts && bus_->speaking(soldier, now()))
            stop(soldier);
        playing_.erase(soldier);
        soldiers_.erase(soldier);
        given_.erase(soldier);
        own_voices_.erase(soldier);
        bus_->forget(soldier);
    }
    bool speaking(Handle soldier) const override
    {
        return bus_->speaking(soldier, now());
    }
    bool net_busy(SquadId squad) const override
    {
        return bus_->net_busy(squad, now());
    }
    void set_radio_carrier(Handle soldier, SquadId squad, bool carries) override
    {
        bus_->taps.set_carrier(soldier, squad, carries);
    }
    bool tapped(SquadId squad) const override
    {
        return bus_->taps.tapped(squad);
    }
    bool tapped_by(SquadId squad, Handle player) const override
    {
        return bus_->taps.tapped_by(squad, player);
    }
    std::vector<TapView> taps() const override
    {
        return bus_->taps.views();
    }
    bool start_tap(const TapRequest& request, std::string* why) override;
    bool stop_tap(Handle player, SquadId squad) override
    {
        return bus_->taps.stop(player, squad, "it was stopped", now());
    }
    bool radio_works(SquadId squad) const override
    {
        return bus_->taps.radio_works(squad, now());
    }
    bool jam(const Vec3& place, float radius, double seconds, Handle by) override
    {
        return jam_around(place, radius, seconds, by, world_.jam_resist);
    }

    // BusWorld
    bool alive(Handle who) const override;
    std::vector<Handle> members(SquadId squad) const override;
    SquadId squad_of(Handle who) const override;
    Handle speaker(SpeakerRule rule, const Event& event) const override;
    Audience audience(Handle speaker) const override;
    bool mute(Handle speaker) const override;
    std::string own_voice(Handle soldier) const override;
    double delay_scale(Handle who) const override;
    void add_facts(Event& what) const override;
    bool has_sound(const Take& take) const override
    {
        return has_sound(take.event);
    }
    bool play(Handle speaker, const Take& take, bool aloud, const std::vector<Taps::Receiver>& radio) override;
    void stop(Handle speaker) override;
    bool in_voice_reach(Handle speaker, Handle listener) const override;
    bool believed_place(const Event& what, Vec3& out) const override;

  private:
    // Offsets of the fields that must be there.
    struct Offsets
    {
        std::uint32_t handle = 0, origin = 0, team = 0, life_state = 0, max_clients = 0, connected = 0, slot = 0;
        std::uint32_t globals = 0, entity_list = 0, stride = 0;
        std::int64_t disconnected = 0;
    };

    static void on_start_task(void* npc, const void* task);
    static CommsModule* self;

    bool read_offsets(const Build& build, std::string& missing);
    double now() const
    {
        return host_->time();
    }
    bool has_sound(const std::string& name) const
    {
        float seconds = 0;
        if (lookup_)
            lookup_(name.c_str(), nullptr, &seconds);
        return seconds > 0;
    }
    void* living(Handle who) const
    {
        void* const entity = who == kNoHandle ? nullptr : host_->entity(who);
        return entity && read<unsigned char>(entity, at_.life_state) == 0 ? entity : nullptr;
    }
    bool place_of(Handle who, Vec3& out) const
    {
        const void* const entity = who == kNoHandle ? nullptr : host_->entity(who);
        if (!entity)
            return false;
        out = read<Vec3>(entity, at_.origin);
        return true;
    }
    bool is_player(Handle who) const
    {
        return std::any_of(players_.begin(), players_.end(), [who](const Player& row) { return row.who == who; });
    }
    // Where the player looks. False when this game build does not tell.
    bool looks(void* player, Vec3& out) const;
    std::vector<Player> find_players() const;
    SquadId squad_of_carrier(Handle carrier) const;
    TapSight sight_of(const TapView& tap) const;
    bool start_wanted_tap(const TapRequest& request, std::string& why, bool may_fail = false);
    void refresh(SquadId squad);
    void use_buttons(double now);
    void watch_soldiers(double now);
    void give_steps(Handle who, void* entity);
    void watch_scene(double now);
    bool calm(SquadId squad) const; // nobody of it suspects anything
    void watch_banter(double now);
    std::vector<SceneMan> squad_men() const;
    void arms_event(const Event& event);
    void jam_by(const Event& event);
    // How well somebody withstands it, 0 not at all to 1 completely. Without outfits nobody does.
    double resistance(Handle who, const std::string& trait) const;
    bool jam_around(const Vec3& place, float radius, double seconds, Handle by, const std::string& resist);
    void hold_buttons(double now);
    static Handle talked_of(const Event& what);
    void subject_facts(Event& what, Handle about) const;
    void cut_radios(double now);
    void squad_event(const Event& event);
    void watch_kinds(bool on);
    void read_settings(const std::string& text_in);
    bool load_catalog(std::string& error);
    void task_started(void* npc, const void* task);

    Host* host_ = nullptr;
    std::unique_ptr<Bus> bus_;
    CommsWorldSettings world_;
    std::string catalog_file_; // the one in use, empty without 1
    std::string catalog_text_;
    std::string catalog_problem_; // the one logged last
    bool voice_bank_told_ = false;
    std::vector<std::string> catalog_events_; // of the catalog in use
    bool sounds_counted_ = false;             // for this catalog in this level
    bool first_line_told_ = false;            // in this level
    Offsets at_;
    const Field* buttons_ = nullptr;
    const Field* boss_ = nullptr;
    std::int64_t use_button_ = 0;
    std::int64_t dialogue_task_ = 0;
    EmitOnEntityFn emit_on_ = nullptr;
    EmitToPlayerFn emit_to_ = nullptr;
    StopOnEntityFn stop_on_ = nullptr;
    SetFootstepTypeFn set_steps_ = nullptr;
    const Field* steps_ = nullptr;
    std::vector<StepSounds> step_sounds_; // of the catalog in use
    LookupFn lookup_ = nullptr;
    EyeAnglesFn eye_angles_ = nullptr;
    StartTaskFn start_task_ = nullptr;

    std::vector<Player> players_; // of this tick
    EngineClasses classes_;
    const Field* shield_ = nullptr;
    SceneCore scene_;
    std::vector<SceneThing> things_;  // found so far in this round
    std::uint32_t slots_ = 0;         // of the game's entity list
    std::uint32_t scene_slot_ = 0;    // the next one to look at
    double scene_at_ = -1;
    BanterCore banter_;
    double banter_at_ = -1; // the next look
    std::map<Handle, std::int64_t> held_buttons_;
    // A tap somebody withstands: it starts when the player held the button long enough.
    struct Holding
    {
        TapRequest request;
        double until = 0;
    };
    std::map<Handle, Holding> holding_;
    std::map<Handle, Soldier> soldiers_;
    std::map<Handle, Playing> playing_;
    mutable std::map<Handle, std::string> own_voices_; // what the script read in their AI settings
    std::set<Handle> given_; // radios this module gave to leaders. A script may take 1 away again
    std::map<SquadId, int> losses_;
    std::vector<std::string> watched_;
    bool configured_ = false;
    bool loaded_ = false;
};

CommsModule* CommsModule::self = nullptr;

bool CommsModule::read_offsets(const Build& build, std::string& missing)
{
    const auto lack = [&missing](const char* name) {
        missing += missing.empty() ? "" : ", ";
        missing += name;
    };
    struct Row
    {
        const char* name;
        std::uint32_t size;
        std::uint32_t* out;
    };
    for (const Row& row : {Row{"entity.handle", 4, &at_.handle}, Row{"entity.origin", 12, &at_.origin},
                           Row{"entity.team", 4, &at_.team}, Row{"entity.life_state", 1, &at_.life_state},
                           Row{"globals.max_clients", 4, &at_.max_clients},
                           Row{"player.connected", 4, &at_.connected}, Row{"entity_entry.entity", 8, &at_.slot}})
    {
        const Field* const field = build.field(row.name);
        if (field && field->size == row.size)
            *row.out = field->at;
        else
            lack(row.name);
    }
    if (!build.global("globals_pointer", at_.globals))
        lack("globals_pointer");
    if (!build.global("entity_list", at_.entity_list))
        lack("entity_list");
    if (!build.size("entity_entry", at_.stride))
        lack("entity_entry");
    if (!build.value("player.disconnected", at_.disconnected))
        lack("player.disconnected");
    return missing.empty();
}

bool CommsModule::load(Host& host)
{
    if (!host.entities() || !host.ticks())
    {
        plugin::warn("comms: needs entities and ticks, 1 of them is off");
        return false;
    }
    std::string problem;
    if (!read_offsets(host.build(), problem))
    {
        plugin::warn("comms: the bindings lack %s", problem.c_str());
        return false;
    }
    host_ = &host;
    self = this;
    bus_ = std::make_unique<Bus>(host.kernel());

    emit_on_ = reinterpret_cast<EmitOnEntityFn>(host.callable("sound_emit_on_entity"));
    emit_to_ = reinterpret_cast<EmitToPlayerFn>(host.callable("sound_emit_to_player"));
    stop_on_ = reinterpret_cast<StopOnEntityFn>(host.callable("sound_stop_on_entity"));
    set_steps_ = reinterpret_cast<SetFootstepTypeFn>(host.callable("set_footstep_type"));
    lookup_ = reinterpret_cast<LookupFn>(host.callable("sound_lookup"));
    eye_angles_ = reinterpret_cast<EyeAnglesFn>(host.callable("player_eye_angles"));
    if (!emit_on_ || !lookup_)
        plugin::warn("comms: this game build cannot play lines, soldiers use hand signals");
    if (!emit_to_)
        plugin::warn("comms: this game build cannot play a sound to 1 player, taps are silent");
    if (!stop_on_)
        plugin::warn("comms: this game build cannot stop a sound, whoever dies ends his line first");
    if (!eye_angles_)
        plugin::warn("comms: this game build does not tell where players look, so any direction counts");

    const Build& build = host.build();
    if (!classes_.load(build))
        plugin::warn("comms: the AI class cannot be read, nobody says what kind of machine he sees");
    shield_ = build.field("npc.shield");
    steps_ = build.field("entity.footstep_type");
    if (!set_steps_ || !steps_)
        plugin::warn("comms: this game build cannot change footsteps, soldiers keep those of the game");
    if (!shield_ || shield_->size != 4)
    {
        shield_ = nullptr;
        plugin::warn("comms: the shield of a soldier cannot be read, nobody calls out his own");
    }
    if (std::int64_t bits = 0; build.value("handle.index_bits", bits) && bits > 0 && bits < 32)
        slots_ = std::uint32_t{1} << bits;
    else
        plugin::warn("comms: the entities cannot be counted, nobody notices machines that arrive or decoys");
    buttons_ = build.field("player.buttons");
    if (!buttons_ || buttons_->size != 4 || !build.value("button.use", use_button_))
    {
        buttons_ = nullptr;
        plugin::warn("comms: the use button cannot be read, taps start by script only");
    }
    boss_ = build.field("entity.boss_player");
    if (!boss_ || boss_->size != 4)
    {
        boss_ = nullptr;
        plugin::warn("comms: whom a machine follows cannot be read, taking 1 over starts no tap");
    }
    if (!build.value("task.scripted_dialogue", dialogue_task_) ||
        !host.subscribe("npc_start_task", reinterpret_cast<void*>(&on_start_task),
                        reinterpret_cast<void**>(&start_task_)))
        plugin::warn("comms: the game's own dialogue tasks cannot be followed");

    CommsEntries parts;
    parts.bus = bus_.get();
    parts.world = this;
    parts.api = this;
    parts.kernel = &host.kernel();
    parts.catalog_file = [this] { return catalog_file_; };
    parts.reload = [this](std::string& error) { return load_catalog(error); };
    if (!register_comms(host.registry(), parts, problem))
        plugin::warn("registry: %s", problem.c_str());
    host.provide("comms", static_cast<CommsApi*>(this));
    // Now, while the plugin loads: the game loads its sound project and its bank list after the plugins.
    voice_bank_start(host, kSettingsFile);
    loaded_ = true;
    return true;
}

void CommsModule::unload()
{
    voice_bank_stop();
    watch_kinds(false);
    bus_->clear();
    loaded_ = false;
}

void CommsModule::configure(Host& host)
{
    std::string text_in;
    bool changed = false;
    if (host.data(kSettingsFile, text_in, changed) && changed)
        read_settings(text_in);
    if (!configured_)
        return;
    // Each time: script may have changed the catalog, or the user made 1 since the last level.
    std::string error;
    if (load_catalog(error))
        catalog_problem_.clear();
    else if (error != catalog_problem_)
    {
        plugin::warn("comms: %s. Soldiers keep the lines they have, without any they use hand signals", error.c_str());
        catalog_problem_ = error;
    }
}

void CommsModule::read_settings(const std::string& text_in)
{
    rapidjson::Document document;
    std::string error;
    if (!parse_json(text_in, document, error))
    {
        plugin::warn("%s: %s", kSettingsFile, error.c_str());
        return;
    }
    Problems problems;
    BusSettings bus;
    CommsWorldSettings world;
    // Both or none, so the parts of the file never contradict each other.
    const bool good_bus = read_bus(document, bus, problems);
    const bool good_world = read_comms_world(document, world, problems);
    for (const std::string& problem : problems)
        plugin::warn("%s: %s", kSettingsFile, problem.c_str());
    if (!good_bus || !good_world)
        return;
    watch_kinds(false);
    bus_->configure(std::move(bus));
    world_ = std::move(world);
    configured_ = true;
    watch_kinds(true);
}

bool CommsModule::load_catalog(std::string& error)
{
    if (world_.catalog.empty())
    {
        bus_->set_catalog({});
        step_sounds_.clear();
        catalog_file_.clear();
        catalog_text_.clear();
        return true;
    }
    std::string text_in;
    bool changed = false;
    if (!host_->data(world_.catalog, text_in, changed))
    {
        error = world_.catalog + " is not there. RUT's voice-lines step makes it from your own game files";
        return false;
    }
    // The same text would only empty what the squads remember.
    if (text_in == catalog_text_)
    {
        catalog_file_ = world_.catalog;
        return true;
    }
    Catalog catalog;
    Problems problems;
    if (!read_catalog(text_in, catalog, problems))
    {
        error = world_.catalog + ": " + (problems.empty() ? std::string("cannot be read") : problems.front());
        return false;
    }
    catalog_events_.clear();
    for (const Take& take : catalog.takes)
        catalog_events_.push_back(take.event);
    sounds_counted_ = false;
    step_sounds_ = catalog.steps;
    for (auto& [who, soldier] : soldiers_)
        soldier.stepped = false;
    bus_->set_catalog(std::move(catalog));
    catalog_file_ = world_.catalog;
    catalog_text_ = std::move(text_in);
    return true;
}

// Some modules build an event only while somebody wants its kind.
void CommsModule::watch_kinds(bool on)
{
    Kernel& kernel = host_->kernel();
    for (const std::string& kind : watched_)
        kernel.unwatch(kind);
    watched_.clear();
    if (!on)
        return;
    for (const ListenRow& row : bus_->settings().listens)
        watched_.push_back(row.event);
    for (const TapKind& kind : bus_->taps.settings().kinds)
        watched_.insert(watched_.end(), kind.by_events.begin(), kind.by_events.end());
    for (const JamRow& row : world_.jams)
        watched_.push_back(row.event);
    watched_.insert(watched_.end(), {kSurrendered, kRearmed, kDowned, kRecovered, "backup.call_started",
                                     "backup.call_cut", "backup.granted", "backup.refused"});
    for (const std::string& kind : watched_)
        kernel.watch(kind);
}

void CommsModule::level_start(Host&)
{
    // The bank is listed from the start of the plugin on. A game that loaded its sounds before that has neither
    // the project nor the bank until its sound is started again.
    if (const VoiceBankState bank = voice_bank_state(); bank.in_use && !bank.given && !voice_bank_told_)
    {
        voice_bank_told_ = true;
        plugin::warn("comms: the game loaded its sound project before the plugin, the voice bank is not in it");
    }
    sounds_counted_ = false;
    first_line_told_ = false;
    bus_->clear();
    players_.clear();
    scene_.clear();
    things_.clear();
    scene_slot_ = 0;
    scene_at_ = -1;
    banter_.clear();
    banter_at_ = -1;
    held_buttons_.clear();
    holding_.clear();
    soldiers_.clear();
    own_voices_.clear();
    playing_.clear();
    given_.clear();
    losses_.clear();
}

void CommsModule::removed(void* npc)
{
    if (!npc)
        return;
    const Handle who = read<Handle>(npc, at_.handle);
    if (read<unsigned char>(npc, at_.life_state) != 0)
        bus_->taps.died(who, read<Vec3>(npc, at_.origin), now());
    forget(who);
}

bool CommsModule::looks(void* player, Vec3& out) const
{
    if (!eye_angles_)
        return false;
    float angles[3] = {};
    eye_angles_(player, angles);
    const double pitch = static_cast<double>(angles[0]) * kRadians, yaw = static_cast<double>(angles[1]) * kRadians;
    out = {static_cast<float>(std::cos(pitch) * std::cos(yaw)), static_cast<float>(std::cos(pitch) * std::sin(yaw)),
           static_cast<float>(-std::sin(pitch))};
    return true;
}

std::vector<Player> CommsModule::find_players() const
{
    std::vector<Player> out;
    const auto* const base = reinterpret_cast<const unsigned char*>(host_->image().base);
    const void* const globals = read<const void*>(base, at_.globals);
    const int most = globals ? read<int>(globals, at_.max_clients) : 0;
    // Players hold the slots after the world, 1 for each client the game allows.
    for (int slot = 1; slot <= most; ++slot)
    {
        const std::size_t entry = at_.entity_list + static_cast<std::size_t>(slot) * at_.stride;
        void* const entity = read<void*>(base + entry, at_.slot);
        if (!entity || read<int>(entity, at_.connected) == static_cast<int>(at_.disconnected))
            continue;
        Player player;
        player.who = read<Handle>(entity, at_.handle);
        player.entity = entity;
        player.origin = read<Vec3>(entity, at_.origin);
        player.team = read<int>(entity, at_.team);
        player.alive = read<unsigned char>(entity, at_.life_state) == 0;
        out.push_back(player);
    }
    return out;
}

bool CommsModule::alive(Handle who) const
{
    return living(who) != nullptr;
}

std::vector<Handle> CommsModule::members(SquadId squad) const
{
    std::vector<Handle> out;
    if (const SquadService* const squads = service_of<SquadService>(*host_, "squad"); squads && squad != kNoSquad)
        out = squads->members(squad);
    // Whoever laid down his arms is no longer one of them.
    out.erase(std::remove_if(out.begin(), out.end(),
                             [this](Handle who) { return !alive(who) || bus_->taps.off_net(who); }),
              out.end());
    return out;
}

SquadId CommsModule::squad_of(Handle who) const
{
    const SquadService* const squads = service_of<SquadService>(*host_, "squad");
    return squads && who != kNoHandle ? squads->squad_of(who) : kNoSquad;
}

Handle CommsModule::speaker(SpeakerRule rule, const Event& event) const
{
    const SquadService* const squads = service_of<SquadService>(*host_, "squad");
    SquadId squad = event.squad != kNoSquad ? event.squad : squad_of(event.source);
    if (rule == SpeakerRule::subject)
        return event.subject;
    if (rule == SpeakerRule::source_only)
        return event.source;
    if (rule == SpeakerRule::source && event.source != kNoHandle)
        return event.source;
    // An event of a whole squad has no source: its leader speaks for it.
    if (rule != SpeakerRule::witness)
        return squads && squad != kNoSquad ? squads->leader(squad) : kNoHandle;
    const Handle about = event.subject != kNoHandle ? event.subject : event.source;
    // Who was one of them a moment ago may have left the squad with what he did.
    if (const auto his = soldiers_.find(about); event.squad == kNoSquad && his != soldiers_.end())
        squad = his->second.squad;
    Vec3 where = event.position;
    if (!event.has_position && !place_of(about, where))
        return kNoHandle;
    Handle nearest = kNoHandle;
    float best = std::numeric_limits<float>::max();
    for (const Handle who : members(squad))
        if (Vec3 here; who != about && place_of(who, here) && distance(here, where) < best)
        {
            best = distance(here, where);
            nearest = who;
        }
    return nearest;
}

Audience CommsModule::audience(Handle speaker) const
{
    Audience out;
    Vec3 here;
    if (!place_of(speaker, here))
        return out;
    const Knowledge* const knowledge = service_of<Knowledge>(*host_, "knowledge");
    const SquadService* const squads = service_of<SquadService>(*host_, "squad");
    MemberView view;
    const bool in_squad = squads && squads->member(speaker, view);
    bool known = false, asked = false;
    for (const Player& player : players_)
    {
        if (!player.alive)
            continue;
        const double away = static_cast<double>(distance(player.origin, here));
        const bool hears = away <= world_.voice_range;
        bool sees = false;
        if (away <= world_.sight)
        {
            Vec3 aim;
            sees = !looks(player.entity, aim) ||
                   static_cast<double>(dot(aim, normalized(here - player.origin))) >= world_.sight_dot;
        }
        out.heard = out.heard || hears;
        out.seen = out.seen || sees;
        // A friend has nothing to be surprised by, so only opponents count.
        if ((!hears && !sees) || !knowledge || !in_squad || squads->team_of(view.squad) == player.team)
            continue;
        const Awareness state = knowledge->awareness(player.who, speaker);
        asked = true;
        known = known || !state.unaware;
        out.awareness = std::max(out.awareness, state.level);
    }
    out.unaware = asked && !known;
    return out;
}

bool CommsModule::mute(Handle speaker) const
{
    if (bus_->settings().mechanical_speaks)
        return false;
    const SquadService* const squads = service_of<SquadService>(*host_, "squad");
    MemberView view;
    if (squads && squads->member(speaker, view))
        return view.traits.mechanical;
    // Nobody knows whether he has a mouth. Only somebody a script gave a voice speaks.
    return bus_->director.voice_of(speaker) < 0;
}

std::string CommsModule::own_voice(Handle soldier) const
{
    if (const auto known = own_voices_.find(soldier); known != own_voices_.end())
        return known->second;
    ScriptBridge* const scripts = service_of<ScriptBridge>(*host_, "script_bridge");
    if (!scripts || !scripts->can_run(kOwnVoiceTask))
        return {};
    Event facts;
    facts.time = now();
    facts.source = soldier;
    ScriptValue result;
    if (scripts->run(kOwnVoiceTask, facts, &result, nullptr) != ScriptStatus::done)
        return {};
    return own_voices_.emplace(soldier, result.text).first->second;
}

double CommsModule::delay_scale(Handle who) const
{
    const SquadService* const squads = service_of<SquadService>(*host_, "squad");
    MemberView view;
    return squads && squads->member(who, view) && view.traits.ack_speed > 0 ? view.traits.ack_speed : 1.0;
}

// Whom the words are about: the target of an order, else the subject.
Handle CommsModule::talked_of(const Event& what)
{
    for (const auto& [name, value] : what.numbers)
        if (name == "target")
            return value > 0 && value < static_cast<double>(kNoHandle) ? static_cast<Handle>(value) : kNoHandle;
    return what.subject;
}

void CommsModule::subject_facts(Event& what, Handle about) const
{
    const void* const speaker = what.source == kNoHandle ? nullptr : host_->entity(what.source);
    const void* const other = about == kNoHandle ? nullptr : host_->entity(about);
    if (other && speaker && read<int>(other, at_.team) != read<int>(speaker, at_.team))
        world_.opponent_facts.fill(what);
    // What he is can be seen. What they only believe of him comes after it, a player has no AI class.
    if (const std::string kind = classes_.of(*host_, about); !kind.empty())
        GivenFacts::fill_text(what, "subject_class", kind);
    else if (const std::string believed(what.text("threat_class")); !believed.empty())
        GivenFacts::fill_text(what, "subject_class", believed);
    else if (is_player(about))
        GivenFacts::fill_text(what, "subject_class", "player");
    if (is_player(about) || world_.people.contains(std::string(what.text("subject_class"))))
        GivenFacts::fill_number(what, "subject_human", 1.0);
}

void CommsModule::add_facts(Event& what) const
{
    SpeakerView view;
    const Handle about = talked_of(what);
    const bool known_place = place_of(what.source, view.here);
    // The place of an order is where they go, not where its target is.
    const bool his_place = what.has_position && about == what.subject && what.number("target", -1) < 0;
    if (his_place)
    {
        view.there = what.position;
        view.has_place = known_place;
    }
    if (const Actuation* const bodies = service_of<Actuation>(*host_, "actuation"))
        if (BodyFacts body; bodies->body(what.source, body))
        {
            view.aim = body.aim;
            view.own_velocity = body.velocity;
        }

    Contact contact;
    const Knowledge* const knowledge = service_of<Knowledge>(*host_, "knowledge");
    if (knowledge && about != kNoHandle && (knowledge->contact_of_member(what.source, about, contact) ||
                                            knowledge->contact_of_squad(what.squad, about, contact)))
    {
        // What he believes, never where the opponent really is.
        if (!his_place)
        {
            view.there = contact.position;
            view.has_place = known_place;
        }
        view.velocity = contact.velocity;
        view.has_velocity = true;
        GivenFacts::fill_number(what, "visible", contact.visible ? 1.0 : 0.0);
        if (!contact.threat_class.empty())
            GivenFacts::fill_text(what, "threat_class", contact.threat_class);
        const ResourceEstimate has = knowledge->resources(what.squad, about);
        GivenFacts::fill_number(what, "target_hurt", has.hurt);
        GivenFacts::fill_number(what, "target_reloading", has.reloading);
    }
    subject_facts(what, about);
    GivenFacts::fill_number(what, "calm", calm(what.squad) && !is_player(what.subject) ? 1.0 : 0.0);
    WorldApi* const ground = service_of<WorldApi>(*host_, "world");
    if (ground && what.has_position && !his_place && world_.roof > 0)
    {
        // From just above the floor up to where the ceiling of a room is.
        const Vec3 floor = what.position + Vec3{0, 0, ground->body().step};
        if (!ground->sees(floor, what.position + Vec3{0, 0, static_cast<float>(world_.roof)}))
            GivenFacts::fill_text(what, "surroundings", "building"); // "place" of an order is a row of the plans
    }
    if (ground && what.number("own_throw", 0) > 0)
        if (const std::string kind = ground->grenade_of(what.source); !kind.empty())
            GivenFacts::fill_text(what, "grenade_kind", kind);
    if (const std::string by(what.text("by")); !by.empty())
        GivenFacts::fill_text(what, "sense", by);
    place_facts(view, world_, what);

    if (what.squad != kNoSquad)
    {
        if (const std::vector<Handle> living_members = members(what.squad); !living_members.empty())
            GivenFacts::fill_number(what, "squad_alive", static_cast<double>(living_members.size()));
        const auto lost = losses_.find(what.squad);
        GivenFacts::fill_number(what, "losses", lost == losses_.end() ? 0.0 : static_cast<double>(lost->second));
        const SquadService* const squads = service_of<SquadService>(*host_, "squad");
        if (SquadService::Condition condition; squads && squads->condition(what.squad, condition))
            GivenFacts::fill_number(what, "in_combat", condition.in_combat ? 1.0 : 0.0);
    }
    world_.facts.fill(what);
}

bool CommsModule::play(Handle speaker, const Take& take, bool aloud, const std::vector<Taps::Receiver>& radio)
{
    void* const entity = host_->entity(speaker);
    if (!entity)
        return false;
    const Vec3 here = read<Vec3>(entity, at_.origin);
    bool played = false;
    Playing& playing = playing_[speaker];
    playing = {};
    // As Titanfall 2 does it: at the soldier, for each player in range and for nobody else.
    std::size_t near_him = 0;
    if (aloud)
        for (const Player& player : players_)
        {
            if (static_cast<double>(distance(player.origin, here)) > world_.voice_range)
                continue;
            ++near_him;
            if (emit_to_)
                emit_to_(entity, player.entity, take.event.c_str());
        }
    if (near_him > 0 && !emit_to_ && emit_on_)
        emit_on_(entity, take.event.c_str());
    if (near_him > 0 && (emit_to_ || emit_on_))
    {
        playing.aloud = take.event;
        played = true;
        // The first of a level, as the sign that lines are spoken at all. The debug log has every one.
        if (!first_line_told_)
        {
            first_line_told_ = true;
            plugin::log("comms: the first line of this level is spoken: %s", take.event.c_str());
        }
    }
    if (!emit_to_ || radio.empty())
        return played;
    const std::string wanted = take.event + world_.radio_suffix;
    const std::string& name = !world_.radio_suffix.empty() && has_sound(wanted) ? wanted : take.event;
    // A player who holds a tap and whose team shares another hears a line once.
    std::map<Handle, bool> listeners; // to whether he also gets it while he hears the speaker himself
    for (const Taps::Receiver& row : radio)
    {
        const auto holder = std::find_if(players_.begin(), players_.end(),
                                         [&row](const Player& player) { return player.who == row.player; });
        if (holder == players_.end())
            continue;
        for (const Player& player : players_)
            if (player.who == row.player || (row.share_team && player.team == holder->team))
                listeners[player.who] = listeners[player.who] || row.copy_in_earshot;
    }
    for (const Player& player : players_)
    {
        const auto listener = listeners.find(player.who);
        if (listener == listeners.end())
            continue;
        const bool hears_him = aloud && static_cast<double>(distance(player.origin, here)) <= world_.voice_range;
        if (hears_him && !listener->second)
            continue;
        emit_to_(player.entity, player.entity, name.c_str());
        playing.radio = name;
        playing.listeners.push_back(player.who);
        played = true;
    }
    return played;
}

void CommsModule::stop(Handle speaker)
{
    const auto known = playing_.find(speaker);
    if (known == playing_.end())
        return;
    const Playing playing = std::move(known->second);
    playing_.erase(known);
    if (!stop_on_)
        return;
    if (void* const entity = playing.aloud.empty() ? nullptr : host_->entity(speaker))
        stop_on_(entity, playing.aloud.c_str());
    for (const Handle listener : playing.listeners)
        if (void* const entity = host_->entity(listener))
            stop_on_(entity, playing.radio.c_str());
}

bool CommsModule::in_voice_reach(Handle speaker, Handle listener) const
{
    Vec3 from, to;
    return place_of(speaker, from) && place_of(listener, to) &&
           static_cast<double>(distance(from, to)) <= world_.earshot;
}

SquadId CommsModule::squad_of_carrier(Handle carrier) const
{
    if (const SquadId squad = squad_of(carrier); squad != kNoSquad)
        return squad;
    if (const auto known = soldiers_.find(carrier); known != soldiers_.end() && known->second.squad != kNoSquad)
        return known->second.squad;
    const SquadService* const squads = service_of<SquadService>(*host_, "squad");
    if (!squads)
        return kNoSquad;
    std::string word;
    ScriptBridge* const scripts = service_of<ScriptBridge>(*host_, "script_bridge");
    if (scripts && !world_.object_key.empty() && scripts->key(carrier, world_.object_key, word))
    {
        char* end = nullptr;
        const unsigned long id = std::strtoul(word.c_str(), &end, 10);
        if (end != word.c_str() && *end == '\0')
            return static_cast<SquadId>(id);
    }
    // An object without an owner listens to whoever is nearest.
    Vec3 where;
    if (!place_of(carrier, where))
        return kNoSquad;
    SquadId nearest = kNoSquad;
    float best = std::numeric_limits<float>::max();
    for (const SquadId squad : squads->squads())
        if (Vec3 here; place_of(squads->leader(squad), here) && distance(here, where) < best)
        {
            best = distance(here, where);
            nearest = squad;
        }
    return nearest;
}

TapSight CommsModule::sight_of(const TapView& tap) const
{
    TapSight out;
    void* const player = living(tap.player);
    if (!player)
        return out;
    out.player_alive = true;
    const SquadService* const squads = service_of<SquadService>(*host_, "squad");
    const int team = read<int>(player, at_.team);
    void* const carrier = tap.carrier == kNoHandle ? nullptr : host_->entity(tap.carrier);
    if (squads && tap.squad != kNoSquad)
        out.enemies = squads->team_of(tap.squad) != team;
    else if (carrier)
        out.enemies = read<int>(carrier, at_.team) != team;
    const TapKind* const kind = bus_->taps.kind(tap.kind);
    if (kind)
    {
        out.resistance = resistance(tap.carrier, kind->resist);
        // Who takes the radio from a whole squad has to beat the best of its carriers.
        if (kind->cuts == RadioCut::running && kind->cuts_squad && !kind->resist.empty())
            for (const auto& [who, squad] : bus_->taps.carriers())
                if (squad == tap.squad)
                    out.resistance = std::max(out.resistance, resistance(who, kind->resist));
    }
    Vec3 where;
    if (kind && kind->carrier == TapCarrier::dead)
    {
        for (const FallenRadio& radio : bus_->taps.fallen())
            if (radio.body == tap.carrier)
            {
                out.carrier_there = true;
                where = radio.position;
            }
    }
    else if (carrier && (!kind || kind->carrier != TapCarrier::alive || living(tap.carrier)))
    {
        out.carrier_there = true;
        where = read<Vec3>(carrier, at_.origin);
    }
    if (!out.carrier_there)
        return out;
    const Vec3 way = where - read<Vec3>(player, at_.origin);
    out.distance = static_cast<double>(length(way));
    // Flat: the thing may lie at his feet or stand on a table. Right on top of it any direction is right.
    const Vec3 flat = normalized({way.x, way.y, 0});
    if (Vec3 aim; length(flat) > 0 && looks(player, aim))
        out.facing = static_cast<double>(dot(normalized({aim.x, aim.y, 0}), flat));
    return out;
}

bool CommsModule::start_wanted_tap(const TapRequest& request, std::string& why, bool may_fail)
{
    TapView view;
    view.kind = request.kind;
    view.player = request.player;
    view.squad = request.squad;
    view.carrier = request.carrier;
    const TapSight sight = sight_of(view);
    const TapKind* const kind = bus_->taps.kind(request.kind);
    // Nobody can hold on longer at an event, so it fails as often as its carrier withstands it.
    if (may_fail && kind && !Taps::shortened(*kind) && sight.resistance > 0 &&
        host_->kernel().stream("comms.resist", request.player).chance(sight.resistance))
    {
        why = "he withstood it";
        return false;
    }
    why = bus_->taps.start(request, sight, now(), host_->kernel().stream("comms.tap", request.player));
    return why.empty();
}

bool CommsModule::start_tap(const TapRequest& request, std::string* why)
{
    std::string reason;
    const bool started = start_wanted_tap(request, reason);
    if (!started && why)
        *why = reason;
    return started;
}

void CommsModule::refresh(SquadId squad)
{
    const SquadService* const squads = service_of<SquadService>(*host_, "squad");
    if (!squads || squad == kNoSquad)
        return;
    const Handle leader = squads->leader(squad);
    for (const Handle who : squads->members(squad))
    {
        if (bus_->taps.off_net(who))
            continue;
        enlist(who, squad, who == leader);
        if (who != leader && given_.erase(who) > 0)
            set_radio_carrier(who, squad, false);
        else if (who == leader && world_.leaders_carry && alive(who) && given_.insert(who).second)
            set_radio_carrier(who, squad, true);
        else if (bus_->taps.carrier(who))
            set_radio_carrier(who, squad, true); // he took his radio to another squad
    }
}

void CommsModule::squad_event(const Event& event)
{
    const SquadId from = static_cast<SquadId>(event.number("from"));
    if (event.kind == "squad.merged" && from != kNoSquad)
    {
        bus_->merged(from, event.squad);
        losses_[event.squad] += losses_[from];
        losses_.erase(from);
    }
    if (event.kind == "squad.ended")
    {
        bus_->squad_ended(event.squad);
        losses_.erase(event.squad);
        return;
    }
    refresh(event.squad);
    if (event.kind != "squad.merged")
        refresh(from);
}

// Who surrenders or goes down is off the net before anybody speaks of it: he takes no orders, answers nobody and says
// only what a type with `off_net` allows. His radio counts as lost, like that of a fallen man.
void CommsModule::arms_event(const Event& event)
{
    if (event.kind == kSurrendered || event.kind == kDowned)
    {
        Vec3 where = event.position;
        if (!event.has_position)
            place_of(event.source, where);
        given_.erase(event.source);
        // The hit takes the word out of his mouth.
        if (event.kind == kDowned)
            bus_->break_off(*this, event.source, {}, now());
        bus_->leave_net(event.source, where, now());
        return;
    }
    bus_->join_net(event.source);
    // The radio he picked up is the one a leader is given, so nobody hands him another.
    if (bus_->taps.carrier(event.source))
        given_.insert(event.source);
    refresh(event.squad != kNoSquad ? event.squad : squad_of(event.source));
}

double CommsModule::resistance(Handle who, const std::string& trait) const
{
    const Outfits* const outfits = trait.empty() ? nullptr : service_of<Outfits>(*host_, "outfit");
    return outfits && who != kNoHandle ? std::clamp(outfits->trait(who, trait, 0), 0.0, 1.0) : 0;
}

bool CommsModule::jam_around(const Vec3& place, float radius, double seconds, Handle by, const std::string& resist)
{
    std::vector<Jammed> inside;
    for (const auto& [who, squad] : bus_->taps.carriers())
        if (Vec3 here; place_of(who, here))
            if (const double left = 1 - resistance(who, resist); left > 0 && distance(here, place) <= radius * left)
                inside.push_back({who, seconds * left});
    return bus_->taps.jam(inside, by, now());
}

void CommsModule::jam_by(const Event& event)
{
    const auto who = [&event](JamRow::Who word) {
        return word == JamRow::Who::source ? event.source : word == JamRow::Who::subject ? event.subject : kNoHandle;
    };
    for (const JamRow& row : world_.jams)
    {
        if (!kind_matches(event.kind, row.event) || !holds(row.when, event))
            continue;
        const double seconds = row.seconds_from.empty() ? row.seconds : event.number(row.seconds_from, row.seconds);
        const double radius = row.radius_from.empty() ? row.radius : event.number(row.radius_from, row.radius);
        const std::string& resist = row.resist ? *row.resist : world_.jam_resist;
        const Handle at = who(row.at), by = who(row.by);
        Vec3 place = event.position;
        if (row.at_position ? !event.has_position : !place_of(at, place))
            continue;
        if (!row.at_position && radius <= 0)
            bus_->taps.jam(std::vector<Jammed>{{at, seconds * (1 - resistance(at, resist))}}, by, now());
        else
            jam_around(place, static_cast<float>(radius), seconds, by, resist);
    }
}

void CommsModule::event(Host& host, const Event& event)
{
    if (!configured_)
        return;
    if (event.kind == kSurrendered || event.kind == kRearmed || event.kind == kDowned || event.kind == kRecovered)
        arms_event(event);
    jam_by(event);
    if (kind_matches(event.kind, "squad."))
        squad_event(event);
    Event heard = event;
    if (kind_matches(event.kind, "casualty.") && event.squad != kNoSquad)
    {
        int& lost = losses_[event.squad];
        // The last survivor is a consequence of a loss, not another loss.
        if (event.subject != kNoHandle)
            ++lost;
        GivenFacts::fill_number(heard, "losses", static_cast<double>(lost));
    }
    if (kind_matches(event.kind, "backup.") && event.squad != kNoSquad)
    {
        // Whether the net still carries it is what a cut call is spoken of by, whatever cut it.
        GivenFacts::fill_number(heard, "radio_works", radio_works(event.squad) ? 1.0 : 0.0);
        if (event.kind == "backup.call_cut")
            bus_->break_off(*this, event.source, "backup.call", now());
        bus_->taps.follow_call(event, now());
    }
    bus_->hear(*this, heard, now());

    for (const TapKind& kind : bus_->taps.settings().kinds)
    {
        if (!matches_any(event.kind, kind.by_events))
            continue;
        TapRequest request;
        request.kind = kind.id;
        request.player = event.source;
        request.carrier = event.subject;
        request.squad = event.squad != kNoSquad ? event.squad : squad_of_carrier(event.subject);
        std::string why;
        if (start_wanted_tap(request, why, true))
            continue;
        Event refused;
        refused.kind = "tap.refused";
        refused.source = event.source;
        refused.subject = event.subject;
        refused.squad = request.squad;
        refused.set("kind", std::string_view(kind.id)).set("reason", std::string_view(why));
        host.kernel().publish(std::move(refused));
    }
}

void CommsModule::use_buttons(double now_time)
{
    if (!buttons_ || !bus_->taps.settings().enabled)
        return;
    hold_buttons(now_time);
    for (const Player& player : players_)
    {
        const std::int64_t held = read<int>(player.entity, buttons_->at);
        std::int64_t& before = held_buttons_[player.who];
        const bool pressed = (held & use_button_) != 0 && (before & use_button_) == 0;
        before = held;
        if (!pressed || !player.alive)
            continue;
        // Who listens in on a call for backup may answer it instead of the one it is meant for.
        if (bus_->taps.deny(player.who, now_time))
            continue;
        // Of everything he could mean he means the nearest.
        TapRequest best;
        TapSight best_sight;
        double nearest = std::numeric_limits<double>::max();
        const auto consider = [&](const TapKind& kind, Handle carrier, SquadId squad) {
            if (tapped_by(squad, player.who))
                return;
            TapRequest request;
            request.kind = kind.id;
            request.player = player.who;
            request.squad = squad;
            request.carrier = carrier;
            TapView view;
            view.kind = kind.id;
            view.player = player.who;
            view.squad = squad;
            view.carrier = carrier;
            const TapSight sight = sight_of(view);
            if (sight.distance >= nearest || !bus_->taps.refusal(request, sight).empty())
                return;
            nearest = sight.distance;
            best = std::move(request);
            best_sight = sight;
        };
        for (const TapKind& kind : bus_->taps.settings().kinds)
        {
            if (!kind.by_use)
                continue;
            if (kind.carrier == TapCarrier::alive)
                for (const auto& [who, squad] : bus_->taps.carriers())
                    consider(kind, who, squad);
            else if (kind.carrier == TapCarrier::dead)
                for (const FallenRadio& radio : bus_->taps.fallen())
                    consider(kind, radio.body, radio.squad);
        }
        if (best.kind.empty())
            continue;
        if (const double longer = Taps::hold_seconds(*bus_->taps.kind(best.kind), best_sight.resistance); longer > 0)
            holding_[player.who] = {best, now_time + longer};
        else
            bus_->taps.start(best, best_sight, now_time, host_->kernel().stream("comms.tap", player.who));
    }
}

void CommsModule::hold_buttons(double now_time)
{
    for (auto at = holding_.begin(); at != holding_.end();)
    {
        const auto& [who, holding] = *at;
        const auto player = std::find_if(players_.begin(), players_.end(),
                                         [who = who](const Player& row) { return row.who == who; });
        TapView view;
        view.kind = holding.request.kind;
        view.player = who;
        view.squad = holding.request.squad;
        view.carrier = holding.request.carrier;
        // He let go, went away or looks elsewhere.
        bool over = player == players_.end() || !player->alive ||
                    (read<int>(player->entity, buttons_->at) & use_button_) == 0 ||
                    !bus_->taps.refusal(holding.request, sight_of(view)).empty();
        if (std::string why; !over && now_time >= holding.until)
        {
            start_wanted_tap(holding.request, why);
            over = true;
        }
        at = over ? holding_.erase(at) : std::next(at);
    }
}

// The engine makes the name of a step out of his type. The game's own steps of that name can be another sound than
// those the type had in the game he comes from. Without the bank, or with a type a script chose, his stay.
void CommsModule::give_steps(Handle who, void* entity)
{
    if (!set_steps_ || !steps_)
        return;
    const char* const text_at = static_cast<const char*>(entity) + steps_->at;
    const std::string type(text_at, strnlen(text_at, steps_->size));
    const auto row = std::find_if(step_sounds_.begin(), step_sounds_.end(),
                                  [&type](const StepSounds& steps) { return steps.type == type; });
    if (row == step_sounds_.end() || row->name.size() >= steps_->size || !has_sound(row->event))
        return;
    set_steps_(entity, row->name.c_str());
    Event told;
    told.kind = "comms.steps_given";
    told.source = who;
    told.at(read<Vec3>(entity, at_.origin));
    told.set("type", type);
    told.set("name", row->name);
    host_->kernel().publish(std::move(told));
}

void CommsModule::watch_soldiers(double now_time)
{
    for (auto& [who, soldier] : soldiers_)
    {
        void* const entity = host_->entity(who);
        if (!entity || soldier.dead)
            continue;
        if (read<unsigned char>(entity, at_.life_state) != 0)
        {
            soldier.dead = true;
            bus_->taps.died(who, read<Vec3>(entity, at_.origin), now_time);
            continue;
        }
        // By the time somebody plays the game knows its sounds.
        if (!soldier.stepped && !players_.empty())
        {
            soldier.stepped = true;
            give_steps(who, entity);
        }
        if (!boss_)
            continue;
        const Handle boss = read<Handle>(entity, boss_->at);
        const Handle before = std::exchange(soldier.boss, boss);
        if (boss == before || !is_player(boss))
            continue;
        Event taken;
        taken.kind = "comms.machine_taken";
        taken.source = boss;
        taken.subject = who;
        taken.squad = soldier.squad;
        taken.at(read<Vec3>(entity, at_.origin));
        host_->kernel().publish(std::move(taken));
    }
}

bool CommsModule::believed_place(const Event& what, Vec3& out) const
{
    const Knowledge* const knowledge = service_of<Knowledge>(*host_, "knowledge");
    Contact contact;
    if (!knowledge || what.subject == kNoHandle ||
        (!knowledge->contact_of_member(what.source, what.subject, contact) &&
         !knowledge->contact_of_squad(what.squad, what.subject, contact)))
        return false;
    out = contact.position;
    return true;
}

// A soldier whose radio is cut keeps what he knows to himself and hears only who is near him.
void CommsModule::cut_radios(double now_time)
{
    Knowledge* const knowledge = service_of<Knowledge>(*host_, "knowledge");
    for (const auto& [who, works] :
         bus_->taps.update_radios(now_time, [this](SquadId squad) { return members(squad); }))
        if (knowledge)
            knowledge->set_comms(who, works);
}

// The entities of the game are looked through piece by piece, so the whole list costs no frame anything. At its end the
// squads look at what was found.
void CommsModule::watch_scene(double now_time)
{
    if (!(world_.scene.look > 0) || slots_ == 0)
        return;
    const double passed = scene_at_ < 0 || now_time < scene_at_ ? 0 : now_time - scene_at_;
    scene_at_ = now_time;
    const auto piece = static_cast<std::uint32_t>(std::min(1.0, passed / world_.scene.look) * slots_) + 1;
    const std::uint32_t end = std::min(slots_, scene_slot_ + piece);
    const auto* const base = reinterpret_cast<const unsigned char*>(host_->image().base);
    for (; scene_slot_ < end; ++scene_slot_)
    {
        const std::size_t entry = at_.entity_list + static_cast<std::size_t>(scene_slot_) * at_.stride;
        const void* const entity = read<void*>(base + entry, at_.slot);
        if (!entity)
            continue;
        SceneThing thing;
        thing.who = read<Handle>(entity, at_.handle);
        if (is_player(thing.who))
            continue;
        if (host_->npc(thing.who))
        {
            thing.kind = classes_.of(*host_, thing.who);
            if (world_.people.contains(thing.kind) || !living(thing.who))
                continue;
        }
        else if (world_.decoys.contains(classes_.native(host_->image(), entity)))
            thing.decoy = true;
        else
            continue;
        thing.team = read<int>(entity, at_.team);
        thing.position = read<Vec3>(entity, at_.origin);
        things_.push_back(std::move(thing));
    }
    if (scene_slot_ < slots_)
        return;
    scene_slot_ = 0;
    const std::vector<SceneMan> men = squad_men();
    scene_.settings = world_.scene;
    WorldApi* const ground = service_of<WorldApi>(*host_, "world");
    const Actuation* const bodies = service_of<Actuation>(*host_, "actuation");
    std::vector<Event> news = scene_.look(things_, men, now_time, [&](Handle who, const Vec3& place) {
        BodyFacts body;
        if (!ground || !bodies || !bodies->body(who, body))
            return false;
        return ground->sees(body.eye, place + Vec3{0, 0, body.eye.z - body.origin.z});
    });
    things_.clear();
    for (Event& event : news)
        host_->kernel().publish(std::move(event));
}

std::vector<SceneMan> CommsModule::squad_men() const
{
    std::vector<SceneMan> men;
    for (const auto& [who, soldier] : soldiers_)
    {
        const void* const entity = living(who);
        if (!entity || bus_->taps.off_net(who))
            continue;
        SceneMan man;
        man.who = who;
        man.squad = squad_of(who);
        man.team = read<int>(entity, at_.team);
        man.position = read<Vec3>(entity, at_.origin);
        man.shield = shield_ ? read<int>(entity, shield_->at) : 0;
        men.push_back(man);
    }
    return men;
}

bool CommsModule::calm(SquadId squad) const
{
    const Knowledge* const knowledge = service_of<Knowledge>(*host_, "knowledge");
    const SquadService* const squads = service_of<SquadService>(*host_, "squad");
    SquadService::Condition state;
    return knowledge && squads && squad != kNoSquad &&
           knowledge->alert_of_squad(squad).level == AlertLevel::relaxed && squads->condition(squad, state) &&
           !state.in_combat;
}

// Soldiers who suspect nothing talk to each other. The first suspicion ends it.
void CommsModule::watch_banter(double now_time)
{
    const Knowledge* const knowledge = service_of<Knowledge>(*host_, "knowledge");
    const SquadService* const squads = service_of<SquadService>(*host_, "squad");
    if (!(world_.banter.look > 0) || !knowledge || !squads || (banter_at_ >= 0 && now_time < banter_at_))
        return;
    banter_at_ = now_time + world_.banter.look;
    std::vector<SceneMan> men = squad_men();
    std::map<SquadId, bool> at_ease;
    for (SceneMan& man : men)
    {
        const auto [row, fresh] = at_ease.emplace(man.squad, false);
        if (fresh)
            row->second = calm(man.squad);
        man.relaxed = row->second && knowledge->alert_of_member(man.who).level == AlertLevel::relaxed;
        man.radio = bus_->taps.carrier(man.who) && !bus_->taps.silent(man.who);
        // Somebody without a voice neither begins nor answers.
        if (mute(man.who))
            man.squad = kNoSquad;
        else if (MemberView view; squads->member(man.who, view))
        {
            Event about;
            about.set("leader", view.leader ? 1.0 : 0.0).set("role", std::string_view(view.role));
            about.set("has_radio", man.radio ? 1.0 : 0.0);
            man.starts = holds(world_.banter.starts, about);
        }
    }
    banter_.settings = world_.banter;
    std::vector<Event> lines = banter_.look(men, now_time, [this](SquadId squad) -> Random& {
        return host_->kernel().stream("comms.banter", squad);
    });
    for (const SquadId squad : banter_.take_ended())
        for (const CommView& row : bus_->messages())
            if (!row.said && row.squad == squad && kind_matches(row.kind, "banter."))
                bus_->cancel(row.id);
    for (Event& line : lines)
        host_->kernel().publish(std::move(line));
}

void CommsModule::tick(Host& host, double now_time)
{
    if (!configured_)
        return;
    players_ = find_players();
    watch_soldiers(now_time);
    watch_scene(now_time);
    watch_banter(now_time);
    // Once per catalog and level, when somebody plays: by then the game knows its sounds. A line without a sound
    // in this game is never chosen, so this number says how much of the catalog can be heard.
    if (!sounds_counted_ && !players_.empty() && !catalog_events_.empty())
    {
        sounds_counted_ = true;
        std::size_t with_sound = 0;
        for (const std::string& name : catalog_events_)
            with_sound += has_sound(name) ? 1 : 0;
        plugin::log("comms: %zu of the %zu lines of %s have a sound in this game", with_sound,
                    catalog_events_.size(), catalog_file_.c_str());
    }
    use_buttons(now_time);
    bus_->taps.update(now_time, [this](const TapView& tap) { return sight_of(tap); });
    cut_radios(now_time);
    bus_->update(*this, now_time);
    for (Event& told : bus_->taps.take_events())
        host.kernel().publish(std::move(told));
}

void CommsModule::task_started(void* npc, const void* task)
{
    if (!loaded_ || !configured_ || !npc || !task || read<int>(task, kTaskId) != static_cast<int>(dialogue_task_))
        return;
    const auto row = world_.engine_dialogue.find(static_cast<std::int64_t>(read<float>(task, kTaskData)));
    if (row == world_.engine_dialogue.end())
        return;
    CommRequest request;
    request.what.kind = row->second;
    request.what.source = read<Handle>(npc, at_.handle);
    if (const Actuation* const bodies = service_of<Actuation>(*host_, "actuation"))
        if (BodyFacts body; bodies->body(request.what.source, body))
            request.what.subject = body.enemy;
    say(request);
}

void CommsModule::on_start_task(void* npc, const void* task)
{
    if (self && plugin::active())
    {
        const auto lock = self->host_->guard();
        self->task_started(npc, task);
    }
    self->start_task_(npc, task);
}
} // namespace

Module* comms_module()
{
    static CommsModule module;
    return &module;
}
} // namespace npci
