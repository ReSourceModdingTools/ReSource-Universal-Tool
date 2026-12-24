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
    std::uint32_t sound_owner = 0, sound_radius = 0, sound_types = 0, sound_origin = 0;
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

unsigned char __fastcall hook_update(void* npc, void* target, const Vec3* position, int reason, void* reporter)
{
    if (!npc || !position || !is_entity(target))
        return g_update(npc, target, position, reason, reporter);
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
    if (!npc || !is_entity(target) ||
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
        noise_bits_.clear();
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
            noise_bits_.push_back(bits);
        }
        noises_ = next.noises;
        walk_range_ = next.hearing.walk_range;
        g_board.configure(next);
    }

    void level_start(Host&) override
    {
        g_board.clear();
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
        if (!world || !world->ready() || !world->sound_path(source, ear, path))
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

    static bool is_player(const void* entity)
    {
        using AskFn = bool(__fastcall*)(const void* self);
        const auto table = read<std::uintptr_t>(entity, 0);
        return (*reinterpret_cast<const AskFn*>(table + static_cast<std::uintptr_t>(g_layout.is_player)))(entity);
    }

    static Gait gait_of(const void* player)
    {
        // The duck state is 1 or 2 while he crouches or goes down.
        if (read<std::uint8_t>(player, g_layout.sprinting) != 0 || read<std::uint8_t>(player, g_layout.sliding) != 0)
            return Gait::Loud;
        const std::int32_t duck = read<std::int32_t>(player, g_layout.duck_state);
        return duck == 1 || duck == 2 ? Gait::Crouched : Gait::Walking;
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
               field("sound.types", 4, l.sound_types) &&
               field("sound.origin", sizeof(Vec3), l.sound_origin) &&
               build.value("sound.capacity", l.sound_capacity);
    }

    void hear(Host& host, const void* npc, Handle listener, double now)
    {
        const Layout& l = g_layout;
        const void* const senses = read<const void*>(npc, l.senses);
        const void* const sounds =
            *reinterpret_cast<const void* const*>(static_cast<std::uintptr_t>(host.image().base + l.sounds));
        if (!senses || !sounds)
            return;
        const Vec3 here = read<Vec3>(npc, l.origin);
        std::int32_t index = read<std::int32_t>(senses, l.heard_head);
        // The list links every record at most once, so it is no longer than the engine's table of records.
        for (std::int64_t step = 0; step < l.sound_capacity && index >= 0 && index < l.sound_capacity; ++step)
        {
            const std::size_t at = l.sound_records + static_cast<std::size_t>(index) * l.sound_size;
            const std::uint32_t types = read<std::uint32_t>(sounds, at + l.sound_types);
            const Handle maker = read<Handle>(sounds, at + l.sound_owner);
            const Vec3 source = read<Vec3>(sounds, at + l.sound_origin);
            const double range = static_cast<double>(read<float>(sounds, at + l.sound_radius));
            index = read<std::int32_t>(senses, l.heard_links + static_cast<std::size_t>(index) * sizeof(index));
            for (std::size_t row = 0; row < noise_bits_.size(); ++row)
            {
                if ((types & noise_bits_[row]) == 0)
                    continue;
                const Handle owner = static_cast<std::int64_t>(maker) == l.invalid ? kNoHandle : maker;
                const void* const entity = owner != kNoHandle ? host.entity(owner) : nullptr;
                // A friend who walks or shoots is nothing to worry about.
                if (noises_[row].places && entity &&
                    read<std::int32_t>(entity, l.team) == read<std::int32_t>(npc, l.team))
                    break;
                NoiseRow heard = noises_[row];
                double carries = range;
                if (heard.footstep && g_have_gait && entity && is_player(entity))
                {
                    const Gait gait = gait_of(entity);
                    carries = step_range(gait, range, walk_range_);
                    if (gait != Gait::Loud)
                    {
                        if (carries < 0 || static_cast<double>(distance(here, source)) > carries)
                            break;
                        heard.own_range = true;
                    }
                }
                g_board.noise(listener, here, owner, source, heard, now, carries);
                break;
            }
        }
    }

    std::vector<NoiseRow> noises_;
    double walk_range_ = 0;
    std::vector<std::uint32_t> noise_bits_; // 1 per row of noises_
    bool delivery_ = false;
};
} // namespace

Module* senses_module()
{
    static SensesModule module;
    return &module;
}
} // namespace npci
