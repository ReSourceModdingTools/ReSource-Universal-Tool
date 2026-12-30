// Glue of the senses module. The game's sight test decides what a soldier could see and the board decides how long
// it takes to notice it. Every write into a soldier's enemy memory passes here: it tells what was perceived, and
// what the engine would share without a word is held back for the knowledge module to have it said.
// Both detours can run on a sensing job of the engine. They read the game and call the board, nothing else.
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "../core/module.hpp"
#include "../knowledge/knowledge_api.hpp"
#include "../outfit/outfit_api.hpp"
#include "../plugin.hpp"
#include "../squad/squad_api.hpp"
#include "../world/world_api.hpp"
#include "senses_api.hpp"
#include "senses_board.hpp"
#include "sound_ways.hpp"

namespace npci
{
namespace
{
constexpr const char* kFile = "senses.json";

using UpdateEnemyMemoryFn = unsigned char(__fastcall*)(void* npc, void* target, const Vec3* position, int reason,
                                                       void* reporter);
using NoticeFn = bool(__fastcall*)(void* senses, void* target);

struct Layout
{
    std::uint32_t handle = 0, origin = 0, angles = 0, team = 0;
    std::uint32_t state = 0, senses = 0, weapon = 0, owner = 0;
    std::uint32_t heard_head = 0, heard_links = 0;
    std::uint32_t sounds = 0; // global
    std::uint32_t sound_records = 0, sound_size = 0;
    std::uint32_t sound_owner = 0, sound_radius = 0, sound_types = 0, sound_origin = 0, sound_expires = 0;
    std::int64_t sound_capacity = 0;
    std::int64_t invalid = 0;
    std::int64_t alert = 0, combat = 0;
    std::uint32_t sprinting = 0, sliding = 0, duck_state = 0; // of a player
    std::int64_t is_player = -1, is_cloaked = -1; // places in the table of virtual functions
};

Host* g_host = nullptr;
Layout g_layout;
WriteReasons g_reasons;
UpdateEnemyMemoryFn g_update = nullptr;
NoticeFn g_notice = nullptr;
bool g_have_notice = false;
bool g_have_angles = false;
bool g_have_noises = false;
bool g_have_gait = false;
bool g_have_cloak = false;
SensesBoard g_board;
SoundWays g_ways;

Handle handle_of(const void* entity)
{
    const Handle handle = read<Handle>(entity, g_layout.handle);
    return static_cast<std::int64_t>(handle) == g_layout.invalid ? kNoHandle : handle;
}

// The game also passes small numbers where it means "unknown enemy".
bool is_entity(const void* pointer)
{
    constexpr std::uintptr_t first_usable = 0x10000; // no Windows process has memory below this
    return reinterpret_cast<std::uintptr_t>(pointer) >= first_usable;
}

bool cloaked(const void* entity)
{
    using AskFn = bool(__fastcall*)(const void* self);
    using CloakedFn = bool(__fastcall*)(const void* self, bool any);
    const auto table = read<std::uintptr_t>(entity, 0);
    return (*reinterpret_cast<const AskFn*>(table + static_cast<std::uintptr_t>(g_layout.is_player)))(entity) &&
           (*reinterpret_cast<const CloakedFn*>(table + static_cast<std::uintptr_t>(g_layout.is_cloaked)))(entity,
                                                                                                           true);
}

bool carries_weapon(const void* npc)
{
    const Handle weapon = read<Handle>(npc, g_layout.weapon);
    return static_cast<std::int64_t>(weapon) != g_layout.invalid && weapon != kNoHandle;
}

bool is_player(const void* entity)
{
    using AskFn = bool(__fastcall*)(const void* self);
    const auto table = read<std::uintptr_t>(entity, 0);
    return (*reinterpret_cast<const AskFn*>(table + static_cast<std::uintptr_t>(g_layout.is_player)))(entity);
}

Gait gait_of(const void* player)
{
    // The duck state is 1 or 2 while he crouches or goes down.
    if (read<std::uint8_t>(player, g_layout.sprinting) != 0 || read<std::uint8_t>(player, g_layout.sliding) != 0)
        return Gait::Loud;
    const std::int32_t duck = read<std::int32_t>(player, g_layout.duck_state);
    return duck == 1 || duck == 2 ? Gait::Crouched : Gait::Walking;
}

// What the ears need to know of the settings and of the weapons people hold. The engine may ask from a sensing job.
std::mutex g_ear_lock;
std::vector<NoiseRow> g_noises;
std::vector<std::uint32_t> g_noise_bits; // 1 per row of g_noises
HearingSettings g_hearing;
std::vector<QuietWeapon> g_quiet_weapons;
std::map<Handle, std::string> g_held;

double share_of_shot(Handle who)
{
    const std::lock_guard<std::mutex> guard(g_ear_lock);
    const auto held = g_held.find(who);
    return held != g_held.end() ? shot_share(g_quiet_weapons, held->second) : 1;
}

// 1 record of the game's list of sounds, with the range it really has.
struct Sound
{
    Handle owner = kNoHandle;
    Vec3 at;
    double range = 0;     // below 0: nobody hears it
    double until = 0;
    bool friendly = false; // a friend who walks or shoots is nothing to worry about
    std::optional<NoiseRow> row;
};

// The caller holds g_ear_lock. `team`: whose steps are nothing to worry about.
Sound read_sound(Host& host, const void* sounds, std::int64_t index, std::optional<std::int32_t> team)
{
    const Layout& l = g_layout;
    const std::size_t at = l.sound_records + static_cast<std::size_t>(index) * l.sound_size;
    const std::uint32_t types = read<std::uint32_t>(sounds, at + l.sound_types);
    const Handle maker = read<Handle>(sounds, at + l.sound_owner);
    Sound sound;
    sound.owner = static_cast<std::int64_t>(maker) == l.invalid ? kNoHandle : maker;
    sound.at = read<Vec3>(sounds, at + l.sound_origin);
    sound.range = static_cast<double>(read<float>(sounds, at + l.sound_radius));
    sound.until = static_cast<double>(read<float>(sounds, at + l.sound_expires));
    const void* const entity = sound.owner != kNoHandle ? host.entity(sound.owner) : nullptr;
    for (std::size_t row = 0; row < g_noise_bits.size() && !sound.row; ++row)
        if ((types & g_noise_bits[row]) != 0 && !(g_noises[row].ownerless && sound.owner != kNoHandle))
            sound.row = g_noises[row];
    if (!sound.row)
        return sound;
    sound.friendly = team && sound.row->places && entity && read<std::int32_t>(entity, l.team) == *team;
    if (sound.row->footstep && g_have_gait && entity && is_player(entity))
    {
        const Gait gait = gait_of(entity);
        sound.range = step_range(gait, sound.range, g_hearing.walk_range);
        sound.row->own_range = sound.row->own_range || gait != Gait::Loud;
    }
    if (sound.row->shot)
        if (const auto held = g_held.find(sound.owner); held != g_held.end())
            if (const double share = shot_share(g_quiet_weapons, held->second); share != 1)
            {
                sound.range *= share;
                sound.row->own_range = true;
            }
    return sound;
}

const void* sound_list(Host& host)
{
    return *reinterpret_cast<const void* const*>(static_cast<std::uintptr_t>(host.image().base + g_layout.sounds));
}

std::vector<Sound> sounds_at(Host& host, const void* npc)
{
    std::vector<Sound> out;
    const Layout& l = g_layout;
    const void* const senses = read<const void*>(npc, l.senses);
    const void* const sounds = sound_list(host);
    if (!senses || !sounds)
        return out;
    const std::lock_guard<std::mutex> guard(g_ear_lock);
    std::int32_t index = read<std::int32_t>(senses, l.heard_head);
    // The list links every record at most once, so it is no longer than the engine's table of records.
    for (std::int64_t step = 0; step < l.sound_capacity && index >= 0 && index < l.sound_capacity; ++step)
    {
        out.push_back(read_sound(host, sounds, index, read<std::int32_t>(npc, l.team)));
        index = read<std::int32_t>(senses, l.heard_links + static_cast<std::size_t>(index) * sizeof(index));
    }
    return out;
}

// Every record of the game's table that has not run out. A free one ran out before the game took it back.
std::vector<Sound> sounds_now(Host& host)
{
    std::vector<Sound> out;
    const void* const sounds = sound_list(host);
    if (!sounds)
        return out;
    const double now = host.time();
    const std::lock_guard<std::mutex> guard(g_ear_lock);
    for (std::int64_t index = 0; index < g_layout.sound_capacity; ++index)
        if (const Sound sound = read_sound(host, sounds, index, std::nullopt); sound.until > now)
            out.push_back(sound);
    return out;
}

// Whether a sound reaches the ear through the walls and is not lost in louder ones: what makes noise all the time, a
// friend's gun, or another kind of noise. `look`: on the frame thread, where walls can be looked at.
bool audible(const std::vector<Sound>& all, const Sound& sound, Handle listener, const Vec3& ear, double now, bool look)
{
    const HearingSettings hearing = g_board.settings().hearing;
    // A player has 1 record of his own that the game never clears, it only runs out. A list made while it was fresh
    // still names it.
    if (sound.until <= now)
        return false;
    const auto straight = [&](const Sound& one) {
        return loudness(hearing, one.range, static_cast<double>(distance(ear, one.at)));
    };
    // What nobody looked at yet does not count, in either direction. It does in the next tick.
    const auto level = [&](Handle owner, const Vec3& at, double range) {
        const std::optional<double> away = g_ways.length(listener, owner, at, ear, now, look);
        return away ? loudness(hearing, range, *away) : 0.0;
    };
    if (!(straight(sound) > 0))
        return false;
    const double own = level(sound.owner, sound.at, sound.range);
    if (!(own > 0))
        return false;
    const double background = g_board.ambience(ear, now, [&](const SensesBoard::Emitter& emitter) {
        return g_ways.length(listener, emitter.on, emitter.at, ear, now, look)
            .value_or(std::numeric_limits<double>::infinity());
    });
    if (drowned(hearing, own, background))
        return false;
    for (const Sound& other : all)
    {
        const bool same = other.owner == sound.owner && sound.owner != kNoHandle;
        const bool alike = !other.friendly && other.row && sound.row && other.row->stimulus == sound.row->stimulus;
        if (&other != &sound && !same && !alike && other.until > now && drowned(hearing, own, straight(other)) &&
            drowned(hearing, own, level(other.owner, other.at, other.range)))
            return false;
    }
    return true;
}

// The game is about to tell him where somebody is whom he heard. False: his ears could not have picked him out.
bool heard_him(const void* npc, Handle target)
{
    if (!g_have_noises || !g_board.ready())
        return true;
    const std::vector<Sound> sounds = sounds_at(*g_host, npc);
    const Vec3 here = read<Vec3>(npc, g_layout.origin);
    bool listed = false;
    for (const Sound& sound : sounds)
        if (sound.owner == target)
        {
            listed = true;
            if (audible(sounds, sound, handle_of(npc), here, g_host->time(), false))
                return true;
        }
    return !listed;
}

unsigned char __fastcall hook_update(void* npc, void* target, const Vec3* position, int reason, void* reporter)
{
    if (!npc || !position || !is_entity(target) || g_host->leaves_alone(npc))
        return g_update(npc, target, position, reason, reporter);
    if (reason == g_reasons.heard && !heard_him(npc, handle_of(target)))
        return 0;
    MemoryWrite written;
    written.reason = reason;
    written.has_reporter = is_entity(reporter);
    written.talks = carries_weapon(npc);
    Percept percept;
    percept.observer = handle_of(npc);
    percept.target = handle_of(target);
    percept.position = *position;
    percept.time = g_host->time();
    percept.speaker = written.has_reporter ? handle_of(reporter) : kNoHandle;
    const SensesBoard::Answer answer =
        g_board.written(g_reasons, written, percept, read<Vec3>(npc, g_layout.origin));
    // Held: the soldier learns it when a squadmate has said it, see tell_engine.
    return answer.answer == WriteAnswer::hold ? static_cast<unsigned char>(0)
                                              : g_update(npc, target, &answer.place, reason, reporter);
}

double angle_to(const void* npc, const Vec3& from, const Vec3& to)
{
    if (!g_have_angles)
        return -1;
    constexpr double degrees = 57.295779513082320877;
    const Vec3 angles = read<Vec3>(npc, g_layout.angles); // pitch, yaw, roll
    const double yaw = std::atan2(static_cast<double>(to.y - from.y), static_cast<double>(to.x - from.x)) * degrees;
    return std::fabs(std::remainder(yaw - static_cast<double>(angles.y), 360.0));
}

bool __fastcall hook_notice(void* senses, void* target)
{
    // The game's own answer comes first: it keeps its list of glimpses and lets the NPC turn its head.
    const bool engine = g_notice(senses, target);
    void* const npc = senses ? read<void*>(senses, g_layout.owner) : nullptr;
    if (!npc || !is_entity(target) || g_host->leaves_alone(npc) ||
        read<std::int32_t>(npc, g_layout.team) == read<std::int32_t>(target, g_layout.team))
        return engine;

    const Vec3 from = read<Vec3>(npc, g_layout.origin);
    const Vec3 to = read<Vec3>(target, g_layout.origin);
    Look look;
    look.angle = angle_to(npc, from, to);
    const std::int64_t state = read<std::int32_t>(npc, g_layout.state);
    look.vigilance = state == g_layout.combat  ? Vigilance::combat
                     : state == g_layout.alert ? Vigilance::alert
                                               : Vigilance::idle;
    return g_board.look(handle_of(npc), handle_of(target), look, from, to, engine, g_host->time());
}

class SensesModule final : public Module, public Senses
{
  public:
    bool load(Host& host) override
    {
        const Build& build = host.build();
        bool good = true;
        const auto field = [&](const char* name, std::uint32_t size, std::uint32_t& out) {
            const Field* const known = build.field(name);
            if (known && known->size == size)
            {
                out = known->at;
                return true;
            }
            return false;
        };
        const auto needed = [&](const char* name, std::uint32_t size, std::uint32_t& out) {
            if (field(name, size, out))
                return;
            plugin::warn("senses: bindings lack the field %s", name);
            good = false;
        };
        const auto value = [&](const char* name, std::int64_t& out) {
            if (build.value(name, out))
                return;
            plugin::warn("senses: bindings lack the value %s", name);
            good = false;
        };
        Layout& l = g_layout;
        needed("entity.handle", 4, l.handle);
        needed("entity.origin", sizeof(Vec3), l.origin);
        needed("entity.team", 4, l.team);
        needed("npc.state", 4, l.state);
        needed("character.active_weapon", 4, l.weapon);
        value("handle.invalid", l.invalid);
        value("state.alert", l.alert);
        value("state.combat", l.combat);
        std::int64_t seen = 0, heard = 0, told = 0, given = 0;
        value("memory_reason.seen", seen);
        value("memory_reason.heard", heard);
        value("memory_reason.told", told);
        value("memory_reason.given", given);
        const std::vector<std::int64_t>* const hurt = build.list("memory_reason.hurt");
        if (!hurt)
        {
            plugin::warn("senses: bindings lack the value memory_reason.hurt");
            good = false;
        }
        if (!good)
            return false;
        g_reasons.seen = static_cast<int>(seen);
        g_reasons.heard = static_cast<int>(heard);
        g_reasons.told = static_cast<int>(told);
        g_reasons.given = static_cast<int>(given);
        g_reasons.hurt = *hurt;
        if (!host.entities() || !host.ticks())
        {
            plugin::warn("senses: this game build gives no entity handles or no server tick");
            return false;
        }
        g_have_angles = field("entity.angles", sizeof(Vec3), l.angles);
        if (!g_have_angles)
            plugin::warn("senses: bindings lack the field entity.angles, so the view direction does not count");
        g_have_noises = find_noise_layout(build);
        if (!g_have_noises)
            plugin::warn("senses: bindings lack a part of the sound list, so noises raise no suspicion");
        g_have_gait = find_gait_layout(build);
        if (!g_have_gait)
            plugin::warn("senses: bindings lack how a player moves, so a walking or crouched player is heard like a "
                         "running one");

        g_host = &host;
        g_have_cloak = build.value("vtable.is_player", g_layout.is_player) &&
                       build.value("vtable.is_cloaked", g_layout.is_cloaked);
        if (!g_have_cloak)
            plugin::warn("senses: bindings lack the question for the cloak, so a cloaked player is noticed like "
                         "others");
        if (!host.subscribe("update_enemy_memory", reinterpret_cast<void*>(&hook_update),
                            reinterpret_cast<void**>(&g_update)))
            return false;
        g_have_notice = field("senses.owner", 8, l.owner) &&
                        host.subscribe("update_notice_delay", reinterpret_cast<void*>(&hook_notice),
                                       reinterpret_cast<void**>(&g_notice));
        if (!g_have_notice)
            plugin::warn("senses: the notice time stays the game's own");
        Problems problems;
        register_senses(host.registry(), g_board, host.kernel(), &problems);
        for (const std::string& problem : problems)
            plugin::warn("senses: script cannot use %s", problem.c_str());
        g_board.set_sound(sound_way);
        g_ways.set_look(sound_way);
        host.provide("senses", static_cast<Senses*>(this));
        return true;
    }

    void configure(Host& host) override
    {
        std::string text_in;
        bool changed = false;
        if (!host.data(kFile, text_in, changed) || !changed)
            return;
        SensesSettings next;
        Problems problems;
        const bool good = read_senses_settings(text_in, next, problems);
        for (const std::string& problem : problems)
            plugin::warn("%s: %s", kFile, problem.c_str());
        if (!good)
        {
            plugin::warn("%s cannot be used%s", kFile, g_board.ready() ? ". The previous settings stay" : "");
            return;
        }
        std::vector<std::uint32_t> all_bits;
        for (const NoiseRow& row : next.noises)
        {
            std::uint32_t bits = 0;
            for (const std::string& name : row.bits)
            {
                std::int64_t bit = 0;
                if (host.build().value(name, bit))
                    bits |= static_cast<std::uint32_t>(bit);
                else
                    plugin::warn("%s: bindings lack the value %s", kFile, name.c_str());
            }
            all_bits.push_back(bits);
        }
        {
            const std::lock_guard<std::mutex> guard(g_ear_lock);
            g_noises = next.noises;
            g_noise_bits = std::move(all_bits);
            g_hearing = next.hearing;
            g_quiet_weapons = next.quiet_weapons;
        }
        g_board.configure(next);
        g_ways.configure(next.hearing.walls);
    }

    void level_start(Host&) override
    {
        g_ways.clear();
        g_board.clear();
        const std::lock_guard<std::mutex> guard(g_ear_lock);
        g_held.clear();
    }

    void event(Host& host, const Event& said) override
    {
        if (said.kind == "weapon.held")
        {
            const std::lock_guard<std::mutex> guard(g_ear_lock);
            g_held[said.source] = std::string(said.text("held"));
        }
        else if (said.kind == "ambient.started")
        {
            SensesBoard::Emitter emitter;
            emitter.at = said.position;
            emitter.on = said.source;
            emitter.range = said.number("range");
            const double seconds = said.number("seconds");
            emitter.until = seconds > 0 ? host.time() + seconds : -1;
            g_board.set_emitter(std::string(said.text("id")), emitter);
        }
        else if (said.kind == "ambient.stopped")
            g_board.remove_emitter(std::string(said.text("id")));
    }

    void removed(void* npc) override
    {
        if (npc)
            g_board.forget(handle_of(npc));
    }

    static bool sound_way(const Vec3& source, const Vec3& ear, SensesBoard::SoundWay& out)
    {
        WorldApi* const world = g_host ? service_of<WorldApi>(*g_host, "world") : nullptr;
        SoundPath path;
        if (!world || !world->ready())
            return false;
        if (const WallSettings walls = g_board.settings().hearing.walls; walls.enabled)
        {
            double share = 1;
            for (const Wall& wall : world->sound_walls(source, ear))
                share *= wall_share(walls, wall.surface, static_cast<double>(wall.thickness));
            // Muffled to a half it sounds as if it came from twice as far.
            out = {static_cast<double>(distance(source, ear)) / std::max(share, walls.least), source, true};
            if (share >= 1 || !world->sound_path(source, ear, path) || path.direct ||
                static_cast<double>(path.length) >= out.length)
                return true;
        }
        else if (!world->sound_path(source, ear, path))
            return false;
        out.length = static_cast<double>(path.length);
        out.from = path.heard_from;
        out.direct = path.direct;
        return true;
    }

    // The list of what the NPC hears is fresh here.
    void decision(Host& host, void* npc, const Snapshot& snapshot) override
    {
        if (g_have_noises && npc && snapshot.handle != kNoHandle && g_board.ready())
            hear(host, npc, snapshot.handle, snapshot.time);
    }

    void tick(Host& host, double now) override
    {
        g_ways.tick(now);
        const bool delivery = host.service("knowledge") != nullptr;
        if (delivery != delivery_)
        {
            delivery_ = delivery;
            g_board.set_delivery(delivery);
            plugin::log(delivery ? "senses: what teammates know has to be said now"
                                 : "senses: no knowledge module, the game shares what teammates know");
        }
        if (const SquadService* const squads = service_of<SquadService>(host, "squad"))
            for (const Handle observer : g_board.observers())
            {
                MemberView view;
                if (squads->member(observer, view))
                    g_board.set_pressure(observer, view.suppression);
            }
        if (const Outfits* const outfits = service_of<Outfits>(host, "outfit"))
            for (const Handle observer : g_board.observers())
                g_board.set_reaction(observer, outfits->trait(observer, "reaction", 1));
        if (const Knowledge* const knowledge = service_of<Knowledge>(host, "knowledge"))
            for (const Handle observer : g_board.observers())
            {
                double until = 0, strength = 0;
                g_board.set_disoriented(observer, knowledge->disoriented(observer, until, strength) ? strength : 0);
            }
        if (g_have_cloak)
        {
            std::set<Handle> hidden;
            for (const Handle target : g_board.looked_for())
                if (const void* const entity = host.entity(target); entity && cloaked(entity))
                    hidden.insert(target);
            g_board.set_cloaked(std::move(hidden));
        }
        g_board.move_emitters(
            [&](Handle who, Vec3& at) {
                const void* const entity = host.entity(who);
                if (entity)
                    at = read<Vec3>(entity, g_layout.origin);
                return entity != nullptr;
            },
            now);
        {
            const std::lock_guard<std::mutex> guard(g_ear_lock);
            std::erase_if(g_held, [&](const auto& entry) { return !host.entity(entry.first); });
        }
        g_board.tick(host.kernel(), now);
    }

    std::vector<Handle> seen_now(Handle observer) const override
    {
        return g_board.seen_now(observer, g_host->time());
    }

    bool sees(Handle observer, Handle target) const override
    {
        return g_board.sees(observer, target, g_host->time());
    }

    double notice_progress(Handle observer, Handle target) const override
    {
        return g_board.notice_progress(observer, target, g_host->time());
    }

    const std::vector<Percept>& percepts() const override
    {
        return g_board.percepts();
    }

    void set_look(Handle observer, Handle target, const LookConditions& look) override
    {
        g_board.set_look(observer, target, look);
    }

    void set_pressure(Handle observer, double pressure) override
    {
        g_board.set_pressure(observer, pressure);
    }

    ZoneAnswer answer_zone(Handle, const ZoneTraits& zone, const Vec3* last_perceived) const override
    {
        return npci::answer_zone(g_board.settings().zones, zone, last_perceived);
    }

    bool shares_gated() const override
    {
        return g_board.gated();
    }

    bool tell_engine(Handle receiver, Handle speaker, Handle target, const Vec3& position) override
    {
        void* const npc = g_host->entity(receiver);
        void* const enemy = g_host->entity(target);
        if (!npc || !enemy || !g_update)
            return false;
        // Past the detour on purpose: this is the report the detour held back.
        g_update(npc, enemy, &position, g_reasons.told, speaker != kNoHandle ? g_host->entity(speaker) : nullptr);
        return true;
    }

    double shot_share(Handle who) const override
    {
        return share_of_shot(who);
    }

    bool drowned(const Vec3& ear, const Vec3& source, double range) const override
    {
        const HearingSettings hearing = g_board.settings().hearing;
        const double now = g_host->time();
        const auto away = [&](Handle owner, const Vec3& at) {
            return g_ways.length(kNoHandle, owner, at, ear, now, true).value_or(0);
        };
        return npci::drowned(
            hearing, loudness(hearing, range, away(kNoHandle, source)),
            g_board.ambience(ear, now, [&](const SensesBoard::Emitter& one) { return away(one.on, one.at); }));
    }

    std::vector<LiveNoise> noises_at(const Vec3& ear, double keenness) const override
    {
        std::vector<LiveNoise> out;
        if (!g_have_noises || !g_board.ready())
            return out;
        std::vector<Sound> all = sounds_now(*g_host);
        for (Sound& sound : all)
            sound.range *= keenness;
        for (const Sound& sound : all)
            if (sound.row && audible(all, sound, kNoHandle, ear, g_host->time(), true))
                out.push_back({sound.owner, sound.at, sound.range, sound.until});
        return out;
    }

  private:
    static bool find_gait_layout(const Build& build)
    {
        Layout& l = g_layout;
        const auto field = [&](const char* name, std::uint32_t size, std::uint32_t& out) {
            const Field* const known = build.field(name);
            if (!known || known->size != size)
                return false;
            out = known->at;
            return true;
        };
        return field("player.sprinting", 1, l.sprinting) && field("player.sliding", 1, l.sliding) &&
               field("player.duck_state", 4, l.duck_state) && build.value("vtable.is_player", l.is_player);
    }

    static bool find_noise_layout(const Build& build)
    {
        Layout& l = g_layout;
        const auto field = [&](const char* name, std::uint32_t size, std::uint32_t& out) {
            const Field* const known = build.field(name);
            if (!known || known->size != size)
                return false;
            out = known->at;
            return true;
        };
        return field("npc.senses", 8, l.senses) && field("senses.heard_head", 4, l.heard_head) &&
               field("senses.heard_links", 0, l.heard_links) && build.global("sounds_pointer", l.sounds) &&
               field("sounds.records", 0, l.sound_records) && build.size("sound", l.sound_size) &&
               field("sound.owner", 4, l.sound_owner) && field("sound.radius", 4, l.sound_radius) &&
               field("sound.types", 4, l.sound_types) && field("sound.expires", 4, l.sound_expires) &&
               field("sound.origin", sizeof(Vec3), l.sound_origin) &&
               build.value("sound.capacity", l.sound_capacity);
    }

    void hear(Host& host, const void* npc, Handle listener, double now)
    {
        const Vec3 here = read<Vec3>(npc, g_layout.origin);
        const std::vector<Sound> sounds = sounds_at(host, npc);
        for (const Sound& sound : sounds)
            if (sound.row && !sound.friendly && audible(sounds, sound, listener, here, now, true))
                g_board.noise(listener, here, sound.owner, sound.at, *sound.row, now, sound.range);
    }

    bool delivery_ = false;
};
} // namespace

Module* senses_module()
{
    static SensesModule module;
    return &module;
}
} // namespace npci
