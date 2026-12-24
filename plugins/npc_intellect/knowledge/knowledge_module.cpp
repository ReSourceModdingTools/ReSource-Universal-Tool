// Glue of the knowledge module. It carries what soldiers perceived into their minds, says who belongs together, and
// watches opponents only as far as somebody of a squad could perceive what they do. What an opponent really has
// left, or where he really is without being perceived, never gets past this file.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../actuation/actuation_api.hpp"
#include "../core/module.hpp"
#include "../plugin.hpp"
#include "../senses/senses_api.hpp"
#include "../squad/squad_api.hpp"
#include "../world/world_api.hpp"
#include "game_state.hpp"
#include "knowledge_api.hpp"
#include "knowledge_board.hpp"

namespace npci
{
namespace
{
constexpr const char* kFile = "knowledge.json";
constexpr const char* kAlertFile = "alert.json";

// A field that may be missing in this game build.
struct Spot
{
    std::uint32_t at = 0;
    bool known = false;
};

struct Layout
{
    std::uint32_t origin = 0, handle = 0, life_state = 0;
    std::int64_t invalid = 0, alive = 0;
    Spot angles, health, enemy, squad;
    Spot last_fired, weapon, in_reload, sprinting, sliding;
    Spot velocity, view_offset, shield, max_shield, max_health, state, active_weapons, account;
    Spot always_alert, default_schedule;
    Spot gun_data, gun_name, gun_reload, gun_empty_reload, gun_charge, gun_flags, gun_clip, gun_damage;
    Spot class_offset, class_strings;
    Spot team, damage_flags;
    Spot list_items, list_count, max_clients, connected, slot_entity;
    std::uint32_t globals = 0, entity_list = 0, entity_stride = 0, ai_list = 0;
    std::int64_t disconnected = 0;
    bool have_walk = false; // everybody of the level can be gone through
    std::int64_t tactical = 0, ultimate = 0, consumable = 0, grenade = 0; // bits of the weapon's type
    std::int64_t idle = 0, alert = 0;                                     // states of an NPC
    bool have_types = false, have_states = false;
    std::int64_t is_player = -1, is_cloaked = -1, is_phased = -1; // places in the table of virtual functions
};

// What can be told from 1 tick to the next about somebody who is watched.
struct Watched
{
    float fired = 0;
    Handle weapon = kNoHandle;
    std::int32_t health = 0;
    bool reloading = false;
    bool sprinting = false;
    bool sliding = false;
    bool cloaked = false;
    bool phased = false;
    bool fast = false;
    bool alive = true;
    std::int32_t shield = 0, max_shield = 0;
    SeenWeapon gun;
    float damage = 0;        // of 1 shot of it from close by
    bool tactical = false, ultimate = false, grenade = false, healing = false; // what he holds or uses
    double heal_time = 0;
    double ability_at = -1;  // when he used something last that may move him
};

struct Roster
{
    Handle leader = kNoHandle;
    std::vector<Handle> members;
    bool operator==(const Roster& other) const
    {
        return leader == other.leader && members == other.members;
    }
};

// Soldiers who share a picture, or 1 soldier on his own.
struct Group
{
    std::vector<Handle> members;
    std::set<Handle> known; // opponents at least 1 of them knows of
};

struct Attack
{
    Handle attacker = kNoHandle;
    double time = 0;
};

class KnowledgeModule final : public Module
{
  public:
    bool load(Host& host) override
    {
        const Build& build = host.build();
        bool good = true;
        const auto needed = [&](const char* name, std::uint32_t size, std::uint32_t& out) {
            const Field* const known = build.field(name);
            if (known && known->size == size)
                out = known->at;
            else
            {
                plugin::warn("knowledge: bindings lack the field %s", name);
                good = false;
            }
        };
        const auto value = [&](const char* name, std::int64_t& out) {
            if (build.value(name, out))
                return;
            plugin::warn("knowledge: bindings lack the value %s", name);
            good = false;
        };
        needed("entity.origin", sizeof(Vec3), layout_.origin);
        needed("entity.handle", 4, layout_.handle);
        needed("entity.life_state", 1, layout_.life_state);
        value("handle.invalid", layout_.invalid);
        value("life_state.alive", layout_.alive);
        if (!good)
            return false;
        if (!host.entities() || !host.ticks())
        {
            plugin::warn("knowledge: this game build gives no entity handles or no server tick");
            return false;
        }
        std::string missing;
        const auto wanted = [&](const char* name, std::uint32_t size, Spot& out) {
            const Field* const known = build.field(name);
            out.known = known && known->size == size;
            if (out.known)
                out.at = known->at;
            else
                missing += (missing.empty() ? "" : ", ") + std::string(name);
        };
        const auto slot = [&](const char* name, std::int64_t& out) {
            if (build.value(name, out))
                return;
            out = -1;
            missing += (missing.empty() ? "" : ", ") + std::string(name);
        };
        wanted("entity.angles", sizeof(Vec3), layout_.angles);
        wanted("entity.health", 4, layout_.health);
        wanted("npc.enemy", 4, layout_.enemy);
        wanted("npc.squad", 8, layout_.squad);
        wanted("character.last_fired_time", 4, layout_.last_fired);
        wanted("character.active_weapon", 4, layout_.weapon);
        wanted("weapon.in_reload", 1, layout_.in_reload);
        wanted("player.sprinting", 1, layout_.sprinting);
        wanted("player.sliding", 1, layout_.sliding);
        slot("vtable.is_player", layout_.is_player);
        slot("vtable.is_cloaked", layout_.is_cloaked);
        slot("vtable.is_phase_shifted", layout_.is_phased);
        wanted("entity.velocity", sizeof(Vec3), layout_.velocity);
        wanted("entity.view_offset", sizeof(Vec3), layout_.view_offset);
        wanted("entity.shield", 4, layout_.shield);
        wanted("entity.max_shield", 4, layout_.max_shield);
        wanted("npc.max_health", 4, layout_.max_health);
        wanted("npc.state", 4, layout_.state);
        wanted("npc.always_alert", 1, layout_.always_alert);
        wanted("npc.default_schedule", 4, layout_.default_schedule);
        wanted("character.active_weapons", 12, layout_.active_weapons);
        wanted("player.account", 8, layout_.account);
        wanted("weapon.data", 8, layout_.gun_data);
        wanted("weapon.name", 0, layout_.gun_name);
        wanted("weapon.reload_time", 4, layout_.gun_reload);
        wanted("weapon.empty_reload_time", 4, layout_.gun_empty_reload);
        wanted("weapon.charge_time", 4, layout_.gun_charge);
        wanted("weapon.type_flags", 4, layout_.gun_flags);
        wanted("weapon.clip_size", 4, layout_.gun_clip);
        wanted("weapon.plain_damage_near", 4, layout_.gun_damage);
        wanted("weapon_data.class_offset", 2, layout_.class_offset);
        wanted("weapon_data.strings", 0, layout_.class_strings);
        wanted("entity.team", 4, layout_.team);
        wanted("npc.last_damage_flags", 4, layout_.damage_flags);
        wanted("ai_list.items", 8, layout_.list_items);
        wanted("ai_list.count", 4, layout_.list_count);
        wanted("globals.max_clients", 4, layout_.max_clients);
        wanted("player.connected", 4, layout_.connected);
        wanted("entity_entry.entity", 8, layout_.slot_entity);
        layout_.have_walk = build.global("globals_pointer", layout_.globals) &&
                            build.global("entity_list", layout_.entity_list) &&
                            build.global("ai_list", layout_.ai_list) &&
                            build.size("entity_entry", layout_.entity_stride) &&
                            build.value("player.disconnected", layout_.disconnected) && layout_.team.known &&
                            layout_.list_items.known && layout_.list_count.known && layout_.max_clients.known &&
                            layout_.connected.known && layout_.slot_entity.known;
        if (!layout_.have_walk)
            plugin::warn("knowledge: not everybody of the level can be found in this game build, so a scan shows "
                         "nobody");
        layout_.have_types = build.value("weapon_type.tactical", layout_.tactical) &&
                             build.value("weapon_type.ultimate", layout_.ultimate) &&
                             build.value("weapon_type.consumable", layout_.consumable) &&
                             build.value("weapon_type.grenade", layout_.grenade);
        if (!layout_.have_types)
            missing += (missing.empty() ? "" : ", ") + std::string("weapon_type");
        layout_.have_states = build.value("state.idle", layout_.idle) && build.value("state.alert", layout_.alert);
        set_state_ = reinterpret_cast<SetStateFn>(host.callable("set_npc_state"));
        if (!set_state_ || !layout_.have_states || !layout_.state.known)
            plugin::warn("knowledge: the game's own state of a soldier cannot be set, so it does not follow the "
                         "ladder");
        if (!missing.empty())
            plugin::warn("knowledge: not bound in this game build, so soldiers do not notice what hangs on it: %s",
                         missing.c_str());
        aiming_ = build.condition("ENEMY_AIMING_AT_ME");
        if (aiming_ < 0)
            plugin::warn("knowledge: bindings lack the condition ENEMY_AIMING_AT_ME");

        host_ = &host;
        KnowledgeWorld world;
        world.place = [this](Handle soldier, Vec3& out) {
            const void* const npc = host_->npc(soldier);
            if (!npc)
                return false;
            out = read<Vec3>(npc, layout_.origin);
            return true;
        };
        world.deliver = [this](Handle receiver, Handle speaker, Handle who, const Vec3& position) {
            if (Senses* const senses = service_of<Senses>(*host_, "senses"))
                senses->tell_engine(receiver, speaker, who, position);
        };
        world.sound = [this](const Vec3& from, const Vec3& to) {
            WorldApi* const ground = service_of<WorldApi>(*host_, "world");
            SoundPath path;
            return ground && ground->ready() && ground->sound_path(from, to, path) ? static_cast<double>(path.length)
                                                                                 : -1.0;
        };
        world.places = [this](const Vec3& centre, float radius) { return places_around(centre, radius); };
        world.sees = [this](Handle soldier, const Vec3& place, bool ahead) { return would_see(soldier, place, ahead); };
        world.curve = [this](const std::string& weapon, WeaponFacts& out) {
            const Actuation* const hands = service_of<Actuation>(*host_, "actuation");
            return hands && hands->weapon_named(weapon, out);
        };
        world.harm = [this](Handle soldier, Handle who, double away, double& out) {
            const Actuation* const hands = service_of<Actuation>(*host_, "actuation");
            WeaponEffect effect;
            if (!hands || !hands->enemy_effect(soldier, who, away, effect))
                return false;
            out = effect.damage_per_second;
            return true;
        };
        world.open = [this](const Vec3& place, const std::vector<Handle>& soldiers, double& out) {
            WorldApi* const ground = service_of<WorldApi>(*host_, "world");
            if (!ground || !ground->ready())
                return false;
            std::vector<Threat> guns;
            for (const Handle soldier : soldiers)
                if (const void* const npc = host_->npc(soldier))
                {
                    Threat gun;
                    gun.who = soldier;
                    gun.position = read<Vec3>(npc, layout_.origin);
                    guns.push_back(gun);
                }
            if (guns.empty())
                return false;
            out = static_cast<double>(ground->exposure(place, spatial::Stance::standing, guns).hittable);
            return true;
        };
        world.inside = [this](const Vec3& centre, float radius, Handle scanner) {
            return others_inside(centre, radius, scanner);
        };
        world.team = [this](Handle soldier, int& out) {
            const void* const npc = host_->npc(soldier);
            if (!npc || !layout_.team.known)
                return false;
            out = read<std::int32_t>(npc, layout_.team.at);
            return true;
        };
        host.kernel().relevance([this](std::uint32_t about) { return board_.relevance(about); });
        // The game's own memory is only added to: no function that takes 1 enemy out of it is confirmed.
        board_.attach(host.kernel(), std::move(world));
        Problems problems;
        register_knowledge(host.registry(), board_, &problems);
        for (const std::string& problem : problems)
            plugin::warn("knowledge: script cannot use %s", problem.c_str());
        host.provide("knowledge", static_cast<Knowledge*>(&board_));
        return true;
    }

    void unload() override
    {
        forget_all();
        if (host_)
            host_->kernel().relevance({});
    }

    void configure(Host& host) override
    {
        std::string text_in;
        bool changed = false;
        if (host.data(kFile, text_in, changed) && changed)
        {
            KnowledgeSettings next;
            Problems problems;
            const bool good = read_knowledge_settings(text_in, next, problems);
            report(kFile, problems, good);
            if (good)
            {
                const Build& build = host.build();
                for (const std::string& line : drop_unfed(next.vulnerabilities, unfed()))
                    plugin::warn("knowledge: %s", line.c_str());
                const auto bit = [&](const std::string& group, const std::string& name, std::int64_t& out) {
                    return build.value(group + "." + name, out);
                };
                for (const std::string& line : bind_damage_kinds(next.damage_kinds, bit))
                    plugin::warn("knowledge: %s", line.c_str());
                settings_ = next;
                board_.configure(next);
                if (next.persistence.enabled && !learned_read_)
                    read_players();
            }
        }
        changed = false;
        if (host.data(kAlertFile, text_in, changed) && changed)
        {
            AlertSettings next;
            Problems problems;
            const bool good = read_alert_settings(text_in, next, problems);
            report(kAlertFile, problems, good);
            if (good)
            {
                raise_state_ = next.raise_game_state;
                board_.configure(next);
                bind_conditions(host.build(), next);
            }
        }
    }

    void level_start(Host&) override
    {
        forget_all();
    }

    void removed(void* npc) override
    {
        if (!npc)
            return;
        const Handle handle = clean(read<Handle>(npc, layout_.handle));
        lose(handle);
        watched_.erase(handle);
    }

    void decision(Host&, void* npc, const Snapshot& snapshot) override
    {
        const Handle soldier = snapshot.handle;
        if (!npc || !board_.ready() || clean(soldier) == kNoHandle || !alive(npc))
            return;
        board_.meet(soldier);
        const Handle enemy = layout_.enemy.known ? clean(read<Handle>(npc, layout_.enemy.at)) : kNoHandle;
        if (aiming_ >= 0 && enemy != kNoHandle)
            board_.aimed_at(enemy, soldier, has(snapshot, aiming_));

        Sign& sign = signs_[soldier];
        for (std::size_t row = 0; row < conditions_.size(); ++row)
        {
            const bool now_on = has(snapshot, conditions_[row].first);
            const bool was_on = row < sign.on.size() && sign.on[row];
            if (sign.on.size() < conditions_.size())
                sign.on.resize(conditions_.size(), false);
            sign.on[row] = now_on;
            // The hits themselves say more than the game's condition for them.
            if (!now_on || was_on || (hits_read_ && conditions_[row].second == settings_.damage_kinds.replaces))
                continue;
            // The reason is where he believes his enemy to be, else where he stands.
            Contact known;
            const Vec3 where = enemy != kNoHandle && board_.contact_of_member(soldier, enemy, known)
                                   ? known.position
                                   : read<Vec3>(npc, layout_.origin);
            board_.note_stimulus(soldier, conditions_[row].second, where, 1);
        }
        if (snapshot.last_attack > sign.last_attack)
        {
            // The first value may be old news from before the plugin looked.
            if (sign.met)
                for (const Contact& contact : board_.contacts_of_member(soldier))
                    board_.gave_away(contact.who, soldier);
            sign.last_attack = snapshot.last_attack;
        }
        sign.met = true;
        follow_ladder(npc, soldier, enemy);
    }

    void event(Host&, const Event& said) override
    {
        if (said.kind == "perception.noise")
        {
            const Vec3 from{static_cast<float>(said.number("from_x")), static_cast<float>(said.number("from_y")),
                            static_cast<float>(said.number("from_z"))};
            board_.noise(said.source, said.text("stimulus"), said.position, said.number("distance"),
                         has_number(said, "from_x") ? &from : nullptr, said.number("range"));
        }
        else if (said.kind == "squad.plan")
            board_.plan_began(said.squad, std::string(said.text("plan")));
        else if (said.kind == "squad.plan_end")
            board_.plan_ended(said.squad, said.text("reason") == "done");
        else if (said.kind == "world.danger_added")
        {
            danger(said);
            board_.shaken(ShakeCause::danger, said.text("danger"), said.position,
                          static_cast<float>(said.number("radius")), said.number("starts") - board_.now());
        }
        else if (said.kind == "ordnance.thrown")
        {
            const std::string_view purpose = said.text("purpose"), kind = said.text("kind");
            board_.shaken(ShakeCause::ordnance, purpose, said.position, 0, 0);
            if (kind != purpose)
                board_.shaken(ShakeCause::ordnance, kind, said.position, 0, 0);
        }
        else if (said.kind == "ordnance.scan")
            board_.scan(said.squad != kNoSquad ? said.squad : board_.squad_of(said.source), said.source,
                        said.position, static_cast<float>(said.number("radius")),
                        {static_cast<float>(said.number("dir_x")), static_cast<float>(said.number("dir_y")),
                         static_cast<float>(said.number("dir_z"))},
                        said.number("cone"));
        else if (said.kind == "soldier.surrendered")
            board_.surrendered(said.source, true);
        else if (said.kind == "soldier.rearmed")
            board_.surrendered(said.source, false);
        else if (said.kind == "area.marked")
        {
            MarkedArea area;
            area.centre = said.position;
            area.radius = said.number("radius");
            area.half = {static_cast<float>(said.number("half_x")), static_cast<float>(said.number("half_y")),
                         static_cast<float>(said.number("half_z"))};
            area.yaw = said.number("yaw");
            area.weight = {std::max(0.0, said.number("suspicion", 1)), std::max(0.0, said.number("search", 1))};
            board_.mark_area(std::string(said.text("id")), area);
        }
        else if (said.kind == "area.unmarked")
            board_.unmark_area(std::string(said.text("id")));
        else if (said.kind == "perception.glimpse")
            board_.noise(said.source, "glimpse", said.position, said.number("distance"));
    }

    void tick(Host& host, double now) override
    {
        if (!board_.ready())
            return;
        const Senses* const senses = service_of<Senses>(host, "senses");
        if (!senses && !warned_)
        {
            warned_ = true;
            plugin::warn("knowledge: the senses module is off, so soldiers learn nothing except by script");
        }
        // The hit that killed somebody has to count before he is buried.
        if (senses)
            for (const Percept& percept : senses->percepts())
                if (percept.sense == Sense::pain)
                    attacks_[percept.observer] = {percept.target, percept.time};
        read_hits(host);
        bury(host, now, senses);
        follow_squads(host);
        if (senses)
            for (const Percept& percept : senses->percepts())
                board_.perceive(percept);
        watch_opponents(host, senses);
        board_.tick(now);
        if (now - discovered_ >= settings_.discovery.interval)
        {
            discovered_ = now;
            if (Remains* const remains = service_of<Remains>(host, "remains"))
                board_.discover(*remains);
        }
    }

  private:
    struct Sign
    {
        std::vector<bool> on; // 1 per row of conditions_
        double last_attack = 0;
        bool met = false;
        GameStateKeeper state;
    };
    using SetStateFn = void(__fastcall*)(void* npc, int state);

    // What the rows of vulnerabilities read but this game build does not give.
    std::set<std::string> unfed() const
    {
        const Layout& l = layout_;
        std::set<std::string> all;
        const auto lacks = [&](bool given, std::initializer_list<const char*> facts) {
            if (!given)
                all.insert(facts.begin(), facts.end());
        };
        const bool uses = l.active_weapons.known && l.gun_flags.known && l.have_types;
        lacks(l.weapon.known && l.in_reload.known,
              {"resources.reloading", "resources.reload_left", "since.reload"});
        lacks(l.last_fired.known, {"resources.magazine", "since.shot"});
        lacks(l.health.known, {"resources.hurt", "since.hurt"});
        lacks(uses, {"resources.healing", "resources.heal_left", "resources.ability_ready",
                     "resources.ability_left", "since.heal", "since.grenade", "since.ability_tactical",
                     "since.ultimate", "since.ability_displacement"});
        lacks(l.shield.known && l.max_shield.known,
              {"resources.shield", "resources.shield_broken", "resources.shield_left", "since.shield",
               "since.shield_break"});
        lacks(l.angles.known, {"awareness.level"});
        lacks(aiming_ >= 0 && l.enemy.known, {"awareness.busy"});
        lacks(l.weapon.known, {"since.weapon_switch"});
        return all;
    }

    // Everybody alive who is on another side than the scanner.
    std::vector<std::pair<Handle, Vec3>> others_inside(const Vec3& centre, float radius, Handle scanner) const
    {
        const Layout& l = layout_;
        std::vector<std::pair<Handle, Vec3>> result;
        const void* const own = host_->npc(scanner);
        if (!own || !l.have_walk)
            return result;
        const std::int32_t side = read<std::int32_t>(own, l.team.at);
        const auto consider = [&](const void* entity) {
            if (!entity || !alive(entity) || read<std::int32_t>(entity, l.team.at) == side)
                return;
            const Vec3 where = read<Vec3>(entity, l.origin);
            if (const Handle who = clean(read<Handle>(entity, l.handle));
                who != kNoHandle && distance(where, centre) <= radius)
                result.emplace_back(who, where);
        };
        const auto* const base = reinterpret_cast<const unsigned char*>(host_->image().base);
        const auto* const list = base + l.ai_list;
        const auto* const items = read<const unsigned char*>(list, l.list_items.at);
        const int count = items ? read<std::int32_t>(list, l.list_count.at) : 0;
        for (int i = 0; i < count; ++i)
            consider(read<const void*>(items, static_cast<std::size_t>(i) * sizeof(void*)));
        const void* const globals = read<const void*>(base, l.globals);
        const int most = globals ? read<std::int32_t>(globals, l.max_clients.at) : 0;
        // Players hold the slots after the world, 1 for each client the game allows.
        for (int slot = 1; slot <= most; ++slot)
        {
            const std::size_t place = l.entity_list + static_cast<std::size_t>(slot) * l.entity_stride;
            const void* const player = read<const void*>(base + place, l.slot_entity.at);
            if (player && read<std::int32_t>(player, l.connected.at) != static_cast<std::int32_t>(l.disconnected))
                consider(player);
        }
        return result;
    }

    // Each new hit a soldier took, with what kind it was and where it landed.
    void read_hits(Host& host)
    {
        const Actuation* const hands = service_of<Actuation>(host, "actuation");
        if (!hands)
            return;
        for (const Handle soldier : board_.soldiers())
        {
            HitFacts hit;
            const void* const npc = host.npc(soldier);
            if (!npc || !hands->last_hit(soldier, hit))
                continue;
            hits_read_ = true;
            double& last = hit_at_.try_emplace(soldier, -1.0).first->second;
            if (hit.at <= last)
                continue;
            last = hit.at;
            const Handle attacker = clean(hit.attacker);
            // The game leaves the flags of the hit before when nobody did it.
            const std::int64_t flags = attacker != kNoHandle && layout_.damage_flags.known
                                           ? read<std::int32_t>(npc, layout_.damage_flags.at)
                                           : 0;
            const double full = layout_.max_health.known
                                    ? static_cast<double>(read<std::int32_t>(npc, layout_.max_health.at))
                                    : 0.0;
            Contact known;
            const Vec3 where = attacker != kNoHandle && board_.contact_of_member(soldier, attacker, known)
                                   ? known.position
                                   : read<Vec3>(npc, layout_.origin);
            board_.hurt_by(soldier, attacker, damage_kind(settings_.damage_kinds, hit.kind, flags),
                           body_part(settings_.body_parts, hit.group), full > 0 ? hit.damage / full : 0.0, where);
        }
    }

    static bool has_number(const Event& said, std::string_view name)
    {
        // 2 different answers for a missing number mean that it is missing.
        return said.number(name, 0) == said.number(name, 1);
    }

    // The game's own idle and alert follow the ladder, see game_state.hpp.
    void follow_ladder(void* npc, Handle soldier, Handle enemy)
    {
        if (!raise_state_ || !set_state_ || !layout_.have_states || !layout_.state.known)
            return;
        const std::int64_t state = read<std::int32_t>(npc, layout_.state.at);
        const bool marks = layout_.always_alert.known && layout_.default_schedule.known;
        GameState now;
        now.kind = state == layout_.idle    ? GameState::Kind::idle
                   : state == layout_.alert ? GameState::Kind::alert
                                            : GameState::Kind::other;
        now.always_alert = marks && read<unsigned char>(npc, layout_.always_alert.at) != 0;
        now.schedule = marks ? read<std::int32_t>(npc, layout_.default_schedule.at) : 0;
        now.enemy = enemy != kNoHandle;
        const GameStateKeeper::Change change =
            signs_[soldier].state.look(now, board_.alert_of_member(soldier).level == AlertLevel::relaxed);
        if (change.drop_always_alert)
            write<unsigned char>(npc, layout_.always_alert.at, 0);
        if (change.set_schedule)
            write<std::int32_t>(npc, layout_.default_schedule.at, change.schedule);
        if (change.to_alert)
            set_state_(npc, static_cast<int>(layout_.alert));
        else if (change.to_idle)
            set_state_(npc, static_cast<int>(layout_.idle));
    }

    std::vector<SearchPlace> places_around(const Vec3& centre, float radius) const
    {
        std::vector<SearchPlace> result;
        WorldApi* const world = service_of<WorldApi>(*host_, "world");
        if (!world || !world->ready())
            return result;
        const spatial::TerrainGraph& ground = world->terrain(centre, radius);
        for (std::size_t i = 0; i < ground.regions.size(); ++i)
        {
            SearchPlace place;
            place.id = static_cast<std::uint32_t>(i + 1);
            place.position = ground.regions[i].centre;
            result.push_back(std::move(place));
        }
        for (const spatial::Passage& way : ground.passages)
            if (way.a < result.size() && way.b < result.size() && way.a != way.b)
            {
                result[way.a].neighbours.push_back(result[way.b].id);
                result[way.b].neighbours.push_back(result[way.a].id);
            }
        return result;
    }

    bool would_see(Handle soldier, const Vec3& place, bool ahead) const
    {
        WorldApi* const world = service_of<WorldApi>(*host_, "world");
        const void* const npc = host_->npc(soldier);
        if (!world || !world->ready() || !npc)
            return false;
        const Vec3 here = read<Vec3>(npc, layout_.origin);
        if (ahead && layout_.angles.known &&
            !faces(here, read<Vec3>(npc, layout_.angles.at).y, place, settings_.search.look_angle))
            return false;
        const Vec3 eye{0, 0, world->body().standing_eye};
        return world->sees(here + eye, place + eye);
    }

    // What somebody made of the ground: smoke, fire, a grenade. Who perceives it learns that he did it.
    void danger(const Event& said)
    {
        const auto row = settings_.dangers.observed.find(said.text("danger"));
        if (row == settings_.dangers.observed.end() || said.source == kNoHandle || !board_.ready())
            return;
        ZoneTraits traits;
        traits.position = said.position;
        traits.radius = static_cast<float>(said.number("radius"));
        traits.harms = said.number("damage") > 0;
        if (const WorldApi* const world = service_of<WorldApi>(*host_, "world"))
            for (const spatial::Zone& zone : world->dangers())
                if (zone.id == said.text("id"))
                    traits.blocks_sight = traits.conceals_user = zone.blocks_sight;
        const Senses* const senses = service_of<Senses>(*host_, "senses");
        for (const Group& group : groups())
            if (witness(senses, group, said.source, row->second, said.position, 1, kNoHandle) != kNoHandle)
                answer(senses, group, said.source, traits, said.number("ends"));
    }

    // What each of the group makes of a zone, from where he perceived its maker last.
    void answer(const Senses* senses, const Group& group, Handle maker, const ZoneTraits& traits, double ends)
    {
        if (!senses)
            return;
        for (const Handle member : group.members)
        {
            Contact known;
            const bool perceived = board_.contact_of_member(member, maker, known);
            board_.zone_seen(member, maker, senses->answer_zone(member, traits, perceived ? &known.position : nullptr),
                             traits.position, traits.radius, ends);
        }
    }

    // What is known of the players from earlier levels.
    std::filesystem::path players_file() const
    {
        return host_->game_folder() / settings_.persistence.file;
    }

    void read_players()
    {
        learned_read_ = true;
        std::ifstream file(players_file(), std::ios::binary);
        if (!file)
            return; // nothing was learned yet
        std::ostringstream all;
        all << file.rdbuf();
        std::string error;
        if (!read_learned(all.str(), learned_, error))
            plugin::warn("knowledge: %s cannot be read, so nothing is known from before: %s",
                         settings_.persistence.file.c_str(), error.c_str());
    }

    void keep(Handle player)
    {
        const auto key = keys_.find(player);
        if (key == keys_.end())
            return;
        Learned what;
        board_.store_player(player, what);
        if (!what.empty())
            learned_[key->second] = std::move(what);
    }

    void write_players()
    {
        if (!host_ || !settings_.persistence.enabled || keys_.empty())
            return;
        for (const auto& [player, key] : keys_)
            keep(player);
        // Written next to it first, so a crash leaves the old one whole.
        const std::filesystem::path target = players_file();
        std::filesystem::path fresh = target;
        fresh += ".new";
        std::ofstream file(fresh, std::ios::binary | std::ios::trunc);
        file << write_learned(learned_);
        file.close();
        std::error_code failed;
        if (file)
            std::filesystem::rename(fresh, target, failed);
        if (!file || failed)
            plugin::warn("knowledge: %s cannot be written, so what was learned is lost after this session",
                         settings_.persistence.file.c_str());
    }

    void recognise(Handle who, const void* player)
    {
        if (!settings_.persistence.enabled || !layout_.account.known || keys_.contains(who))
            return;
        const std::int64_t account = read<std::int64_t>(player, layout_.account.at);
        if (account == 0)
            return; // a bot
        const std::string key = player_key(account);
        keys_[who] = key;
        if (const auto known = learned_.find(key); known != learned_.end())
            board_.restore_player(who, known->second);
    }

    static void report(const char* file, const Problems& problems, bool good)
    {
        for (const std::string& problem : problems)
            plugin::warn("%s: %s", file, problem.c_str());
        if (!good)
            plugin::warn("%s cannot be used. What was in force before stays", file);
    }

    static bool has(const Snapshot& snapshot, int condition)
    {
        const std::size_t bit = static_cast<std::size_t>(condition);
        const std::size_t word = bit / 32;
        return word < std::size(snapshot.conditions) && ((snapshot.conditions[word] >> (bit % 32)) & 1u) != 0;
    }

    void bind_conditions(const Build& build, const AlertSettings& settings)
    {
        conditions_.clear();
        signs_.clear();
        for (const auto& [name, stimulus] : settings.conditions)
        {
            const int bit = build.condition(name);
            if (bit >= 0)
                conditions_.emplace_back(bit, stimulus);
            else
                plugin::warn("%s: bindings lack the condition %s", kAlertFile, name.c_str());
        }
    }

    Handle clean(Handle handle) const
    {
        return static_cast<std::int64_t>(handle) == layout_.invalid ? kNoHandle : handle;
    }

    bool alive(const void* entity) const
    {
        return read<std::uint8_t>(entity, layout_.life_state) == static_cast<std::uint8_t>(layout_.alive);
    }

    bool living(const Host& host, Handle soldier) const
    {
        const void* const npc = host.npc(soldier);
        return npc && alive(npc);
    }

    void lose(Handle soldier)
    {
        board_.removed(soldier);
        signs_.erase(soldier);
        attacks_.erase(soldier);
        hit_at_.erase(soldier);
    }

    void forget_all()
    {
        write_players();
        keys_.clear();
        harm_.clear();
        sized_.clear();
        board_.clear();
        signs_.clear();
        attacks_.clear();
        hit_at_.clear();
        hits_read_ = false;
        discovered_ = 0;
        watched_.clear();
        rosters_.clear();
        engine_squads_.clear();
    }

    // The dead know nothing. Whoever of the squad saw it happen knows who did it.
    void bury(Host& host, double now, const Senses* senses)
    {
        for (const Handle soldier : board_.soldiers())
        {
            if (living(host, soldier))
                continue;
            const void* const body = host.npc(soldier);
            const SquadId id = board_.squad_of(soldier);
            const auto hit = attacks_.find(soldier);
            const Attack last = hit != attacks_.end() ? hit->second : Attack{};
            const auto roster = rosters_.find(id);
            if (id != kNoSquad)
                board_.soldier_lost(id);
            lose(soldier);
            if (!body || roster == rosters_.end() || last.attacker == kNoHandle ||
                now - last.time > settings_.observations.kill_within)
                continue;
            Group group;
            group.members = roster->second.members;
            const Vec3 where = read<Vec3>(body, layout_.origin);
            const Handle mate = witness(senses, group, last.attacker, "kill", where, 1, soldier);
            if (mate == kNoHandle)
                continue;
            Fact fact;
            fact.kind = "casualty";
            fact.subject = soldier;
            fact.position = where;
            fact.value = 1;
            fact.confidence = 1;
            fact.time = now;
            fact.told_by = mate;
            fact.by = in_sight(senses, mate, last.attacker) ? KnownBy::seen : KnownBy::heard;
            board_.note_fact(id, fact);
        }
    }

    // Who belongs together. The squad module decides it; without it the game's own squads count.
    void follow_squads(Host& host)
    {
        std::map<SquadId, Roster> next;
        const auto join = [&](SquadId id, const std::vector<Handle>& members, Handle leader) {
            Roster roster;
            for (const Handle member : members)
                if (living(host, member))
                    roster.members.push_back(member);
            if (roster.members.empty())
                return;
            if (std::find(roster.members.begin(), roster.members.end(), leader) != roster.members.end())
                roster.leader = leader;
            next[id] = std::move(roster);
        };
        if (const SquadService* const squads = service_of<SquadService>(host, "squad"))
        {
            engine_squads_.clear();
            for (const SquadId id : squads->squads())
                join(id, squads->members(id), squads->leader(id));
        }
        else if (layout_.squad.known)
        {
            std::map<std::uintptr_t, std::vector<Handle>> together;
            for (const Handle soldier : board_.soldiers())
                if (const void* const npc = host.npc(soldier))
                    if (const std::uintptr_t squad = read<std::uintptr_t>(npc, layout_.squad.at))
                        together[squad].push_back(soldier);
            std::erase_if(engine_squads_, [&](const auto& entry) { return !together.contains(entry.first); });
            for (const auto& [squad, members] : together)
            {
                const auto [entry, fresh] = engine_squads_.try_emplace(squad, kNoSquad);
                if (fresh)
                    entry->second = kEngineSquads | ++squad_count_;
                // Nobody here knows who leads, so what the squad knows is what was said aloud.
                join(entry->second, members, kNoHandle);
            }
        }
        for (const auto& [id, roster] : next)
        {
            const auto held = rosters_.find(id);
            if (held == rosters_.end() || !(held->second == roster))
                board_.set_squad(id, roster.leader, roster.members);
        }
        // Squads end after the others took their members over.
        for (const auto& [id, roster] : rosters_)
            if (!next.contains(id))
                board_.set_squad(id, kNoHandle, {});
        rosters_ = std::move(next);
    }

    std::vector<Group> groups() const
    {
        std::map<SquadId, Group> squads;
        std::vector<Group> result;
        for (const Handle soldier : board_.soldiers())
        {
            const SquadId id = board_.squad_of(soldier);
            Group alone;
            Group& group = id != kNoSquad ? squads[id] : alone;
            group.members.push_back(soldier);
            for (const Contact& contact : board_.contacts_of_member(soldier))
                group.known.insert(contact.who);
            if (id == kNoSquad)
                result.push_back(std::move(alone));
        }
        for (auto& [id, group] : squads)
            result.push_back(std::move(group));
        return result;
    }

    bool in_sight(const Senses* senses, Handle soldier, Handle who) const
    {
        if (senses)
            return senses->sees(soldier, who);
        Contact known;
        return board_.contact_of_member(soldier, who, known) && known.visible;
    }

    // Written down once per group, by the nearest who saw it if there is 1, else by the nearest who heard it. Returns
    // who, kNoHandle when nobody could perceive it.
    Handle witness(const Senses* senses, const Group& group, Handle who, std::string_view what, const Vec3& where,
                   double amount, Handle victim)
    {
        std::vector<std::pair<float, Handle>> members;
        for (const Handle member : group.members)
        {
            const void* const npc = host_->npc(member);
            members.emplace_back(npc ? distance(read<Vec3>(npc, layout_.origin), where)
                                     : std::numeric_limits<float>::max(),
                                 member);
        }
        std::sort(members.begin(), members.end());
        for (const bool seen : {true, false})
            for (const auto& [away, member] : members)
            {
                Contact known;
                if (!board_.contact_of_member(member, who, known) || in_sight(senses, member, who) != seen)
                    continue;
                // A suppressed shot carries less far, and any noise can be lost in louder ones.
                const double loud = !seen && senses && what == "shot" ? senses->shot_share(who) : 1;
                if (!seen && senses)
                {
                    const void* const npc = host_->npc(member);
                    const double carries = board_.heard_within(what) * loud;
                    if (npc && (static_cast<double>(away) > carries ||
                                senses->drowned(read<Vec3>(npc, layout_.origin), where, carries)))
                        continue;
                }
                if (board_.witness(member, who, what, where, seen, amount, victim))
                    return member;
            }
        return kNoHandle;
    }

    static bool ask(const void* entity, std::int64_t slot)
    {
        using AskFn = bool(__fastcall*)(const void* self);
        const auto table = read<std::uintptr_t>(entity, 0);
        return (*reinterpret_cast<const AskFn*>(table + static_cast<std::uintptr_t>(slot)))(entity);
    }

    // The weapon somebody holds, as the game's data has it.
    void read_gun(const void* weapon, Watched& out) const
    {
        const Layout& l = layout_;
        if (l.gun_name.known)
            out.gun.name = static_cast<const char*>(weapon) + l.gun_name.at;
        if (l.gun_clip.known)
            out.gun.magazine = read<std::int32_t>(weapon, l.gun_clip.at);
        if (l.gun_reload.known)
            out.gun.reload_time = static_cast<double>(read<float>(weapon, l.gun_reload.at));
        if (l.gun_empty_reload.known)
            // Nobody sees whether a round was left, so the longer one counts.
            out.gun.reload_time =
                std::max(out.gun.reload_time, static_cast<double>(read<float>(weapon, l.gun_empty_reload.at)));
        if (l.gun_damage.known)
            out.damage = static_cast<float>(read<std::int32_t>(weapon, l.gun_damage.at));
        const char* const data = l.gun_data.known ? read<const char*>(weapon, l.gun_data.at) : nullptr;
        if (data && l.class_offset.known && l.class_strings.known)
            out.gun.weapon_class = data + l.class_strings.at + read<std::uint16_t>(data, l.class_offset.at);
    }

    // Abilities, grenades and things to heal with are weapons too; the game's data says what each is.
    void read_uses(const Host& host, const void* entity, Watched& out) const
    {
        const Layout& l = layout_;
        if (!l.active_weapons.known || !l.gun_flags.known || !l.have_types)
            return;
        for (std::uint32_t at = 0; at < 12; at += sizeof(Handle))
        {
            const Handle handle = clean(read<Handle>(entity, l.active_weapons.at + at));
            const void* const weapon = handle != kNoHandle ? host.entity(handle) : nullptr;
            if (!weapon)
                continue;
            const std::int64_t type = read<std::int32_t>(weapon, l.gun_flags.at);
            out.tactical = out.tactical || (type & l.tactical) != 0;
            out.ultimate = out.ultimate || (type & l.ultimate) != 0;
            out.grenade = out.grenade || (type & l.grenade) != 0;
            if ((type & l.consumable) == 0)
                continue;
            out.healing = true;
            if (l.gun_charge.known)
                out.heal_time = static_cast<double>(read<float>(weapon, l.gun_charge.at));
        }
    }

    Watched look_at(const Host& host, Handle who, const void* entity, bool is_player) const
    {
        const Layout& l = layout_;
        Watched result;
        result.alive = alive(entity);
        if (l.health.known)
            result.health = read<std::int32_t>(entity, l.health.at);
        if (l.shield.known && l.max_shield.known)
        {
            result.shield = read<std::int32_t>(entity, l.shield.at);
            result.max_shield = read<std::int32_t>(entity, l.max_shield.at);
        }
        if (!is_player && !host.npc(who))
            return result; // only people carry weapons
        if (l.last_fired.known)
            result.fired = read<float>(entity, l.last_fired.at);
        if (l.weapon.known)
        {
            result.weapon = clean(read<Handle>(entity, l.weapon.at));
            const void* const weapon = result.weapon != kNoHandle ? host.entity(result.weapon) : nullptr;
            result.reloading = weapon && l.in_reload.known && read<std::uint8_t>(weapon, l.in_reload.at) != 0;
            if (weapon)
                read_gun(weapon, result);
        }
        read_uses(host, entity, result);
        if (!is_player)
            return result;
        result.sprinting = l.sprinting.known && read<std::uint8_t>(entity, l.sprinting.at) != 0;
        result.sliding = l.sliding.known && read<std::uint8_t>(entity, l.sliding.at) != 0;
        if (l.is_cloaked >= 0)
        {
            using CloakedFn = bool(__fastcall*)(const void* self, bool any);
            const auto table = read<std::uintptr_t>(entity, 0);
            result.cloaked =
                (*reinterpret_cast<const CloakedFn*>(table + static_cast<std::uintptr_t>(l.is_cloaked)))(entity, true);
        }
        result.phased = l.is_phased >= 0 && ask(entity, l.is_phased);
        return result;
    }

    bool runs_fast(const Group& group, const Senses* senses, Handle who) const
    {
        const double fast = settings_.threat.fast_factor * settings_.memory.sprint_speed;
        for (const Handle member : group.members)
        {
            Contact known;
            if (in_sight(senses, member, who) && board_.contact_of_member(member, who, known) &&
                static_cast<double>(length(known.velocity)) > fast)
                return true;
        }
        return false;
    }

    // Whether somebody at `from` who turned to `yaw` has `to` in front of him.
    static bool faces(const Vec3& from, float yaw, const Vec3& to, double within)
    {
        constexpr double degrees = 57.295779513082320877;
        const double wanted =
            std::atan2(static_cast<double>(to.y - from.y), static_cast<double>(to.x - from.x)) * degrees;
        return std::fabs(std::remainder(wanted - static_cast<double>(yaw), 360.0)) <= within;
    }

    void watch_opponents(Host& host, const Senses* senses)
    {
        const std::vector<Group> all = groups();
        std::set<Handle> opponents;
        for (const Group& group : all)
            opponents.insert(group.known.begin(), group.known.end());
        // Somebody nobody knows of any more is new when he turns up again.
        std::erase_if(watched_, [&](const auto& entry) { return !opponents.contains(entry.first); });
        std::erase_if(harm_, [&](const auto& entry) { return !opponents.contains(entry.first.first); });
        std::erase_if(sized_, [&](const auto& entry) { return !opponents.contains(entry.first); });

        for (const Handle who : opponents)
        {
            const void* const entity = host.entity(who);
            if (!entity)
            {
                watched_.erase(who);
                continue;
            }
            const bool is_player = layout_.is_player >= 0 && ask(entity, layout_.is_player);
            Watched now_like = look_at(host, who, entity, is_player);
            const Vec3 where = read<Vec3>(entity, layout_.origin);
            for (const Group& group : all)
                now_like.fast = now_like.fast || (group.known.contains(who) && runs_fast(group, senses, who));
            const auto [entry, fresh] = watched_.try_emplace(who, now_like);
            now_like.ability_at = entry->second.ability_at;
            const Watched before = std::exchange(entry->second, now_like);
            if (began_ability(before, now_like))
                now_like.ability_at = entry->second.ability_at = board_.now();
            if (is_player)
                recognise(who, entity);
            for (const Group& group : all)
            {
                if (!group.known.contains(who))
                    continue;
                if (!now_like.alive)
                {
                    saw_him_dead(group, senses, who, where, before.alive && !fresh);
                    continue;
                }
                if (layout_.angles.known)
                    for (const Handle member : group.members)
                        if (const void* const npc = host.npc(member); npc && in_sight(senses, member, who) &&
                            faces(where, read<Vec3>(entity, layout_.angles.at).y, read<Vec3>(npc, layout_.origin),
                                  settings_.awareness.view_angle))
                            board_.looked_at(who, member, strength(npc, where));
                note_weapon(group, senses, who, now_like, where, !fresh && now_like.fired > before.fired);
                note_size(host, group, senses, who, entity, where);
                if (!fresh)
                    compare(group, senses, who, before, now_like, where);
            }
        }
    }

    static bool began_ability(const Watched& before, const Watched& after)
    {
        return (after.tactical && !before.tactical) || (after.ultimate && !before.ultimate);
    }

    // How much a look of somebody at `from` tells him about the soldier.
    double strength(const void* npc, const Vec3& from) const
    {
        const double speed =
            layout_.velocity.known ? static_cast<double>(length(read<Vec3>(npc, layout_.velocity.at))) : 0.0;
        return look_strength(settings_.awareness,
                             static_cast<double>(distance(from, read<Vec3>(npc, layout_.origin))), speed);
    }

    void note_weapon(const Group& group, const Senses* senses, Handle who, const Watched& like, const Vec3& where,
                     bool fired)
    {
        for (const bool seen : {true, false})
            for (const Handle member : group.members)
            {
                Contact known;
                if (board_.contact_of_member(member, who, known) && in_sight(senses, member, who) == seen &&
                    board_.saw_weapon(member, who, like.gun, where, seen, fired))
                    return;
            }
    }

    double health_of(const Group& group) const
    {
        const void* const npc = host_->npc(group.members.front());
        return npc && layout_.max_health.known ? static_cast<double>(read<std::int32_t>(npc, layout_.max_health.at))
                                               : 0.0;
    }

    // Told once to every group that saw him.
    void note_size(const Host& host, const Group& group, const Senses* senses, Handle who, const void* entity,
                   const Vec3& where)
    {
        const void* const npc = host.npc(group.members.front());
        const std::pair<Handle, Handle> pair{who, group.members.front()};
        if (!npc || !layout_.view_offset.known || sized_.contains(pair))
            return;
        const float own = read<Vec3>(npc, layout_.view_offset.at).z;
        const float his = read<Vec3>(entity, layout_.view_offset.at).z;
        if (own > 0 && static_cast<double>(his) >= settings_.resources.titan_eye_factor * static_cast<double>(own) &&
            witness(senses, group, who, "titan_size", where, 1, kNoHandle) != kNoHandle)
            sized_.insert(pair);
    }

    // Sums up what he took in sight of the group, and tells when somebody of their kind would be down.
    void note_harm(const Group& group, const Senses* senses, Handle who, double lost, const Vec3& where)
    {
        std::deque<std::pair<double, double>>& taken = harm_[{who, group.members.front()}];
        const double now = board_.now();
        taken.emplace_back(now, lost);
        while (now - taken.front().first > settings_.resources.absorb_window)
            taken.pop_front();
        double sum = 0;
        for (const auto& [time, amount] : taken)
            sum += amount;
        const double health = health_of(group);
        if (health > 0 && sum >= settings_.resources.absorb_share * health &&
            witness(senses, group, who, "absorbed_damage", where, sum, kNoHandle) != kNoHandle)
            taken.clear();
    }

    // `just_now`: he died in this tick, before the senses lost him.
    void saw_him_dead(const Group& group, const Senses* senses, Handle who, const Vec3& where, bool just_now)
    {
        if (!just_now)
            return;
        Handle witness = kNoHandle;
        float nearest = std::numeric_limits<float>::max();
        for (const Handle member : group.members)
        {
            Contact known;
            const void* const npc = host_->npc(member);
            const float away = npc ? distance(read<Vec3>(npc, layout_.origin), where) : nearest;
            if (away < nearest && (in_sight(senses, member, who) ||
                                   (board_.contact_of_member(member, who, known) && known.visible)))
            {
                nearest = away;
                witness = member;
            }
        }
        if (witness == kNoHandle)
            return; // they go on believing in him until they looked
        const SquadId id = board_.squad_of(group.members.front());
        Event down;
        down.kind = "status.target_down";
        down.time = board_.now();
        down.source = witness;
        down.subject = who;
        down.squad = id;
        down.at(where);
        // Told before he is forgotten: what they knew of him is part of what they say.
        host_->kernel().publish(std::move(down));
        if (id != kNoSquad)
            board_.forget_squad(id, who);
        else
            board_.forget_member(group.members.front(), who);
    }

    void compare(const Group& group, const Senses* senses, Handle who, const Watched& before, const Watched& now_like,
                 const Vec3& where)
    {
        const auto began = [&](const char* what, bool was, bool is) {
            if (is && !was)
                witness(senses, group, who, what, where, 1, kNoHandle);
        };
        began("shot", false, now_like.fired > before.fired);
        began("reload", before.reloading, now_like.reloading);
        const std::int32_t hurt = std::max(0, before.health - now_like.health);
        const std::int32_t shield_lost =
            now_like.max_shield == before.max_shield ? std::max(0, before.shield - now_like.shield) : 0;
        if (hurt + shield_lost > 0 && witness(senses, group, who, "hurt", where, 1, kNoHandle) != kNoHandle)
            note_harm(group, senses, who, static_cast<double>(hurt + shield_lost), where);
        if (shield_lost > 0)
        {
            const double left = static_cast<double>(now_like.shield) / static_cast<double>(now_like.max_shield);
            witness(senses, group, who, "shield", where, left, kNoHandle);
            began("shield_break", false, now_like.shield <= 0);
        }
        if (now_like.healing && !before.healing)
            witness(senses, group, who, "heal", where, now_like.heal_time, kNoHandle);
        began("heal_stop", false, before.healing && !now_like.healing);
        began("grenade", before.grenade, now_like.grenade);
        began("ability_tactical", before.tactical, now_like.tactical);
        began("ultimate", before.ultimate, now_like.ultimate);
        const double health = health_of(group);
        began("heavy_weapon", false,
              health > 0 && static_cast<double>(now_like.damage) >= settings_.resources.heavy_share * health &&
                  (now_like.fired > before.fired || now_like.weapon != before.weapon));
        began("weapon_switch", false,
              now_like.weapon != before.weapon && now_like.weapon != kNoHandle && before.weapon != kNoHandle);
        began("fast_movement", before.fast, now_like.fast);
        began("sprint", before.sprinting, now_like.sprinting);
        began("slide", before.sliding, now_like.sliding);
        began("cloak", before.cloaked, now_like.cloaked);
        began("phase", before.phased, now_like.phased);
        const bool displaced = now_like.fast && !before.fast && now_like.ability_at >= 0 &&
                               board_.now() - now_like.ability_at <= settings_.resources.displaced_within;
        began("ability_displacement", false, displaced);
        // Where he vanishes or jumps away is where the search begins.
        ZoneTraits trick;
        trick.position = where;
        trick.radius = static_cast<float>(settings_.search.seed_radius);
        trick.conceals_user = now_like.cloaked && !before.cloaked;
        trick.displaces = displaced || (now_like.phased && !before.phased);
        if (trick.conceals_user || trick.displaces)
            answer(senses, group, who, trick, 0);
    }

    // The squad module counts its own ids up from 1. Ids for the game's squads start where that never gets.
    static constexpr SquadId kEngineSquads = 0x80000000u;

    Host* host_ = nullptr;
    Layout layout_;
    KnowledgeBoard board_;
    KnowledgeSettings settings_;
    int aiming_ = -1;
    bool warned_ = false;
    bool raise_state_ = false;
    bool learned_read_ = false;
    bool hits_read_ = false;
    double discovered_ = 0;
    SetStateFn set_state_ = nullptr;
    std::map<std::string, Learned> learned_; // by player_key
    std::map<Handle, std::string> keys_;
    std::map<std::pair<Handle, Handle>, std::deque<std::pair<double, double>>> harm_; // time and amount
    std::set<std::pair<Handle, Handle>> sized_;
    std::vector<std::pair<int, std::string>> conditions_; // bit and the row of alert.json it stands for
    std::map<Handle, Sign> signs_;
    std::map<Handle, Attack> attacks_; // soldier to who hurt him last
    std::map<Handle, double> hit_at_;  // when the last hit that was read landed
    std::map<Handle, Watched> watched_;
    std::map<SquadId, Roster> rosters_;
    std::map<std::uintptr_t, SquadId> engine_squads_;
    SquadId squad_count_ = 0;
};
} // namespace

Module* knowledge_module()
{
    static KnowledgeModule module;
    return &module;
}
} // namespace npci
