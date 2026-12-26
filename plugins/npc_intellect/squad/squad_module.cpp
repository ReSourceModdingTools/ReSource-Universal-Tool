// Glue of the squad module. It watches the soldiers for the coordinator, hands it what the squad honestly knows, keeps
// the engine's squads in line with its groups and lets the body do what an order means besides moving and shooting.
// Every decision is in the engine-free files of this folder.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iterator>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

#include "../actuation/actuation_api.hpp"
#include "../core/module.hpp"
#include "../debug/debug_api.hpp"
#include "../knowledge/knowledge_api.hpp"
#include "../outfit/outfit_api.hpp"
#include "../patrol/duty_api.hpp"
#include "../plugin.hpp"
#include "../script_bridge/script_bridge_api.hpp"
#include "../script_bridge/script_entries.hpp"
#include "../senses/senses_api.hpp"
#include "../world/world_api.hpp"
#include "deploy_core.hpp"
#include "place_finder.hpp"
#include "player_list.hpp"
#include "squad_registry.hpp"
#include "squad_service.hpp"
#include "squad_sync.hpp"

// Two services other modules may bring. Without them a squad throws what its men carry and plays no scenes.
#if __has_include("../ordnance/ordnance_api.hpp")
#include "../ordnance/ordnance_api.hpp"
#define NPCI_SQUAD_ORDNANCE 1
#else
#define NPCI_SQUAD_ORDNANCE 0
#endif
#if __has_include("../repertoire/repertoire_api.hpp")
#include "../repertoire/repertoire_api.hpp"
#define NPCI_SQUAD_REPERTOIRE 1
#else
#define NPCI_SQUAD_REPERTOIRE 0
#endif

namespace npci
{
namespace
{
constexpr const char* kFile = "npc-tactics.json";
constexpr const char* kFlankSuccess = "flank_success"; // measure of debug.json, 1 or 0 for each man sent
constexpr const char* kBody = "body";                       // the same, for somebody of the own side found dead
constexpr std::string_view kBodyFound = "body_found";       // what a plan can answer
constexpr std::string_view kAbility = "can.";               // facts about a man: what his outfit lets him do
constexpr const char* kMissingMate = "missing_squadmate"; // the stimulus of the service "knowledge"

struct Layout
{
    std::uint32_t handle = 0, origin = 0, angles = 0, team = 0, health = 0, life_state = 0;
    std::uint32_t state = 0, enemy = 0, max_health = 0, shield = 0, max_shield = 0, settings_index = 0;
    std::uint32_t weapon = 0, last_fired = 0, in_reload = 0, grenade = 0;
    std::uint32_t row_table = 0, row_size = 0, row_mechanical = 0, row_non_combat = 0;
    std::uint32_t row_weapon = 0; // the weapon his type spawns with, 0: this build does not tell
    std::int64_t invalid = 0, alive = 0, script_state = 0;
    bool has_life = false, has_health = false, has_shield = false, has_settings = false, has_fired = false;
    bool has_reload = false, has_grenade = false, has_angles = false, has_enemy = false, has_weapon = false;
    bool has_script_state = false;
};

Host* g_host = nullptr;
Layout g_layout;

Handle handle_at(const void* object, std::uint32_t at)
{
    const Handle handle = read<Handle>(object, at);
    return static_cast<std::int64_t>(handle) == g_layout.invalid ? kNoHandle : handle;
}

Vec3 forward_of(const void* entity)
{
    if (!g_layout.has_angles)
        return Vec3{};
    constexpr float radians = 0.01745329251994329577f;
    const float yaw = read<Vec3>(entity, g_layout.angles).y * radians; // pitch, yaw, roll
    return Vec3{std::cos(yaw), std::sin(yaw), 0};
}

bool alive_now(const void* entity)
{
    if (g_layout.has_life && read<std::uint8_t>(entity, g_layout.life_state) != g_layout.alive)
        return false;
    return read<std::int32_t>(entity, g_layout.health) > 0;
}

// Health and shield together, as numbers of the game.
struct Vitality
{
    double health = 0, shield = 0, most = 0;
};

Vitality vitality_of(const void* entity)
{
    const Layout& l = g_layout;
    Vitality out;
    out.health = std::max(0, read<std::int32_t>(entity, l.health));
    if (l.has_health)
        out.most = std::max(0, read<std::int32_t>(entity, l.max_health));
    out.most = std::max(out.most, out.health);
    if (l.has_shield)
    {
        out.shield = std::max(0, read<std::int32_t>(entity, l.shield));
        out.most += std::max(0, read<std::int32_t>(entity, l.max_shield));
    }
    return out;
}

class SquadModule final : public Module
{
  public:
    bool load(Host& host) override
    {
        const Build& build = host.build();
        Layout& l = g_layout;
        const auto field = [&](const char* name, std::uint32_t size, std::uint32_t& out) {
            const Field* const known = build.field(name);
            if (!known || known->size != size)
                return false;
            out = known->at;
            return true;
        };
        bool good = true;
        const auto needed = [&](const char* name, std::uint32_t size, std::uint32_t& out) {
            if (field(name, size, out))
                return;
            plugin::warn("squad: bindings lack the field %s", name);
            good = false;
        };
        needed("entity.handle", 4, l.handle);
        needed("entity.origin", sizeof(Vec3), l.origin);
        needed("entity.team", 4, l.team);
        needed("entity.health", 4, l.health);
        if (!build.value("handle.invalid", l.invalid))
        {
            plugin::warn("squad: bindings lack the value handle.invalid");
            good = false;
        }
        if (!good)
            return false;
        if (!host.entities() || !host.ticks() || !host.decisions())
        {
            plugin::warn("squad: this game build gives no entity handles, no server tick or no decisions");
            return false;
        }
        // Each of these only takes away what it is for.
        const auto wish = [](bool found, const char* what) {
            if (!found)
                plugin::warn("squad: bindings lack a part, so %s", what);
            return found;
        };
        l.has_life = wish(field("entity.life_state", 1, l.life_state) && build.value("life_state.alive", l.alive),
                          "only health tells who is dead");
        l.has_health = wish(field("npc.max_health", 4, l.max_health), "wounds are measured against the health left");
        l.has_shield = wish(field("npc.shield", 4, l.shield) && field("npc.max_shield", 4, l.max_shield),
                            "shields do not count");
        l.has_angles = wish(field("entity.angles", sizeof(Vec3), l.angles), "nobody knows where a soldier looks");
        l.has_enemy = wish(field("npc.enemy", 4, l.enemy), "no soldier is credited with a hit");
        l.has_weapon = wish(field("character.active_weapon", 4, l.weapon), "every soldier counts as armed");
        l.has_fired = wish(field("character.last_fired_time", 4, l.last_fired), "nobody is blamed for a wound");
        l.has_reload = l.has_weapon && wish(field("weapon.in_reload", 1, l.in_reload), "nobody is seen reloading");
        l.has_grenade = wish(field("npc.grenade_weapon", 8, l.grenade), "no soldier counts as a grenadier");
        l.has_script_state = wish(field("npc.state", 4, l.state) && build.value("state.script", l.script_state),
                                  "scripted soldiers get orders too");
        l.has_settings =
            wish(field("npc.settings_index", 4, l.settings_index) && build.global("ai_settings", l.row_table) &&
                     build.size("ai_settings", l.row_size) &&
                     field("ai_settings.mechanical", 1, l.row_mechanical) &&
                     field("ai_settings.non_combat", 1, l.row_non_combat),
                 "machines get their trait row only from a level key");
        if (const Field* const own = build.field("ai_settings.default_weapon"); own && l.has_settings)
            l.row_weapon = own->at;
        wish(players_.load(build), "players of the own side are not noticed");

        g_host = &host;
        core_ = std::make_unique<Coordinator>(host.kernel());
        service_ = std::make_unique<CoordinatorService>(*core_);
        places_ = std::make_unique<PlaceFinder>(*core_);
        BodyQuestions ask;
        ask.plan_throw = [this](Handle who, const Vec3& at, spatial::Throw& out) {
            return body_ && body_->plan_throw(who, at, out);
        };
        ask.dealt = [this](Handle who, Handle enemy, double distance, double& out) {
            WeaponEffect effect;
            if (!body_ || !body_->weapon_effect(who, distance, effect, enemy))
                return false;
            out = share_of(effect, enemy);
            return true;
        };
        ask.taken = [this](Handle who, Handle enemy, double distance, double& out) {
            WeaponEffect effect;
            if (!body_ || !body_->enemy_effect(who, enemy, distance, effect))
                return false;
            out = share_of(effect, who);
            return true;
        };
        ask.can_use = [this](Handle who, std::string_view purpose, const Vec3& at, Handle target) {
            return can_use(who, purpose, at, target);
        };
        places_->questions(std::move(ask));
        has_sync_ = sync_.load(host);
        if (!has_sync_)
            plugin::warn("squad: the engine's squads stay as they are, squad names of a map do not count");

        Problems problems;
        register_squad(host.registry(), *core_, &problems);
        register_places(host.registry(), *core_, *places_, &problems);
        register_squad_names(
            host.registry(), *core_, [this](std::string_view name, int team) { return sync_.named(name, team); },
            [this](SquadId squad) { return sync_.name_of(squad); }, &problems);
        register_deploys(
            host.registry(),
            [this, &host](Handle npc, std::string_view what, const Vec3* at, std::string& error) {
                return deploy_now(host, npc, what, at, error);
            },
            &problems);
        for (const std::string& problem : problems)
            plugin::warn("squad: script cannot use %s", problem.c_str());
        host.provide("squad", static_cast<SquadService*>(service_.get()));
        return true;
    }

    void configure(Host& host) override
    {
        std::string text_in;
        bool changed = false;
        if (!host.data(kFile, text_in, changed) || !changed)
            return;
        SquadSettings next;
        SquadGlueSettings glue;
        Problems problems;
        const bool good =
            read_squad_settings(text_in, next, problems) && read_squad_glue(text_in, next, glue, problems);
        for (const std::string& problem : problems)
            plugin::warn("%s: %s", kFile, problem.c_str());
        if (!good)
        {
            plugin::warn("%s cannot be used%s", kFile, configured_ ? ". The previous settings stay" : "");
            return;
        }
        abilities_ = abilities_of(next, glue);
        core_->configure(std::move(next));
        service_->loss_carry(glue.loss_carry);
        service_->verbs(glue.kinds());
        deploys_.configure(glue.deploys);
        places_->configure(std::move(glue));
        configured_ = true;
    }

    void level_start(Host&) override
    {
        core_->clear();
        places_->clear();
        deploys_.clear();
        sync_.clear();
        men_.clear();
        looks_.clear();
        targets_.clear();
        doing_.clear();
        throws_.clear();
        unseen_.clear();
        next_check_ = 0;
    }

    void unload() override
    {
        doing_.clear();
        throws_.clear();
    }

    void removed(void* npc) override
    {
        if (!npc)
            return;
        for (auto at = men_.begin(); at != men_.end();)
        {
            if (at->second.npc != npc)
            {
                ++at;
                continue;
            }
            const Handle who = at->first;
            // His squad does not know yet that he is gone.
            fall(who, at->second, g_host->time());
            sync_.forget(who);
            places_->gone(who);
            doing_.erase(who);
            at = men_.erase(at);
        }
    }

    void decision(Host& host, void* npc, const Snapshot& snapshot) override
    {
        if (!configured_ || !npc || snapshot.handle == kNoHandle)
            return;
        const auto [at, made] = men_.try_emplace(snapshot.handle);
        if (!made)
            return;
        Man& him = at->second;
        him.npc = npc;
        const double now = host.time();
        him.busy_until = now + places_->settings().map_work;
        him.last = vitality_of(npc);
    }

    void tick(Host& host, double now) override
    {
        if (!configured_)
            return;
        find_services(host);
        if (debug_ && !declared_)
        {
            declared_ = true;
            debug_->declare(kFlankSuccess);
        }
        places_->services(world_, knowledge_);
        for (const std::string& kind : places_->missing_clips())
            if (told_.insert("clip " + kind).second)
                plugin::log("squad: the world has no clip place %s, so nobody goes to one", kind.c_str());
        const SquadGlueSettings& set = places_->settings();

        for (auto& [who, him] : men_)
        {
            watch_man(host, who, him, now);
            // Under fire he sees less at the edge and notices later.
            if (MemberView view; senses_ && core_->view(who, now, view))
                senses_->set_pressure(who, view.suppression);
        }
        watch_targets(host, now);
        if (now >= next_check_)
        {
            next_check_ = now + set.engine_check;
            if (has_sync_)
                sync_.settle(host, *core_);
            check_traits(host);
            deploys_.settle(
                [&host](Handle one) {
                    const void* const entity = host.entity(one);
                    return entity && alive_now(entity);
                },
                [this](SquadId squad) { return core_->groups().find(squad) != nullptr; });
        }
        for (const SquadId squad : core_->groups().ids())
        {
            Look& look = looks_[squad];
            if (now < look.next)
                continue;
            look_at(host, squad, look, now);
        }
        for (auto at = looks_.begin(); at != looks_.end();)
            at = core_->groups().find(at->first) ? std::next(at) : looks_.erase(at);
        end_deeds(now);
    }

    void event(Host& host, const Event& said) override
    {
        if (!configured_)
            return;
        const double now = host.time();
        for (const WitnessRow& row : core_->settings().witness)
            if (row.event == said.kind)
            {
                see_it_happen(host, said, now);
                break;
            }
        if (said.kind == "squad.order_active")
            begin_deed(said, now);
        else if (said.kind == "squad.ordnance")
            use_ordnance(said, now);
        else if (said.kind == "squad.scene")
            play_scene(said);
        else if (said.kind == "opponent.vulnerable")
            weakness(said, now);
        else if (said.kind == "opponent.recovered")
            core_->recovered(said.squad, said.subject, said.text("kind"), now);
        else if (said.kind == "remains.found")
            find_body(said, now);
        else if (said.kind == "soldier.surrendered" || said.kind == "soldier.downed")
            out_of_fight(said.source, true, now);
        else if (said.kind == "soldier.rearmed" || said.kind == "soldier.recovered")
            out_of_fight(said.source, false, now);
        else if (said.kind == "soldier.ride_started" || said.kind == "soldier.ride_ended")
        {
            if (const auto at = men_.find(said.source); at != men_.end())
                at->second.riding = said.kind == "soldier.ride_started";
            core_->riding(said.source, said.kind == "soldier.ride_started");
        }
        else if (said.kind == "member.out_of_ammo")
        {
            if (const auto at = men_.find(said.source); at != men_.end())
                at->second.out_of_ammo = true;
            look_now(core_->groups().of(said.source), now);
        }
        else if (said.kind == "outfit.assigned")
            next_check_ = now;
        else if (said.kind == "actuation.thrown" || said.kind == "actuation.throw_failed")
            end_throw(host, said, now);
        else if (said.kind == "squad.flank")
        {
            if (debug_)
                debug_->measure(kFlankSuccess, said.number("success"));
        }
        else if (said.kind == "knowledge.reloading" || said.kind == "knowledge.healing" ||
                 said.kind == "knowledge.shield_broken" || said.kind == "knowledge.pre_aimed")
        {
            // Such a moment is short: the squad looks now and not at its next turn.
            look_now(core_->groups().of(said.source), now);
        }
        else if (said.kind == "perception.noise")
            hear(said, now);
        else if (said.kind == "script.key")
        {
            if (men_.find(said.subject) != men_.end())
                read_keys(said.subject);
        }
        else if (said.kind == "casualty.down" || said.kind == "casualty.leader_down")
        {
            // Nobody saw him fall: the others notice that he no longer answers.
            const auto quiet = unseen_.find(said.subject);
            if (quiet == unseen_.end())
                return;
            unseen_.erase(quiet);
            if (knowledge_ && said.source != kNoHandle)
                knowledge_->note_stimulus(said.source, kMissingMate, said.position, 1);
        }
    }

  private:
    struct Man
    {
        void* npc = nullptr;
        bool joined = false;
        bool dead = false;
        Vitality last;
        double busy_until = 0; // the map or a script walks him
        std::string named_row; // trait row of a level key
        std::string given_row; // trait row this module gave him
        double open_since = -1;
        bool out = false;         // he surrendered or lies wounded: he takes no part
        bool out_of_ammo = false; // he said so, until there are rounds in his weapon again
        bool riding = false;
        bool aside = false; // unarmed, or a player leads him: he belongs to them and gets no part
    };
    struct Look
    {
        double next = 0;
        std::string state = "relaxed";
        bool patrols = false; // a key says so
    };
    // What a man throws, until it has left his hand or never will.
    struct UnderWay
    {
        std::string machine; // a row of the deploys, else it is the grenade of an order
        SquadId squad = kNoSquad;
        Vec3 at;
        std::uint64_t order = 0;
        double burst = 0; // seconds from his hand to the burst
    };

    struct Deed
    {
        std::uint64_t order = 0;
        std::string does;
        bool relaxed_only = false;
    };

    void find_services(Host& host)
    {
        world_ = service_of<WorldApi>(host, "world");
        knowledge_ = service_of<Knowledge>(host, "knowledge");
        senses_ = service_of<Senses>(host, "senses");
        body_ = service_of<Actuation>(host, "actuation");
        script_ = service_of<ScriptBridge>(host, "script_bridge");
        debug_ = service_of<Debug>(host, "debug");
        outfits_ = service_of<Outfits>(host, "outfit");
        duties_ = service_of<Duties>(host, "duty");
#if NPCI_SQUAD_ORDNANCE
        ordnance_ = service_of<Ordnance>(host, "ordnance");
#endif
#if NPCI_SQUAD_REPERTOIRE
        repertoire_ = service_of<Repertoire>(host, "repertoire");
#endif
        const auto miss = [&](const void* service, const char* name, const char* what) {
            if (service)
                told_.erase(name);
            else if (told_.insert(name).second)
                plugin::log("squad: no service %s, so %s", name, what);
        };
        miss(world_, "world", "orders name no places and the ground does not count");
        miss(knowledge_, "knowledge", "a squad knows no enemy and starts no fight plan");
        miss(senses_, "senses", "nobody is known to see an enemy");
        miss(body_, "actuation", "weapons are not told apart and no guard, grenade or cease fire order is carried out");
        miss(script_, "script_bridge", "level keys on soldiers do not count");
        miss(outfits_, "outfit", "every soldier of a trait row is alike and nobody is trained to send out machines");
#if NPCI_SQUAD_ORDNANCE
        miss(ordnance_, "ordnance", "a squad throws only the grenades its soldiers carry");
#endif
#if NPCI_SQUAD_REPERTOIRE
        miss(repertoire_, "repertoire", "a squad plays no scenes together");
#endif
    }

    // Every ability a rule of the settings asks about.
    static std::set<std::string> abilities_of(const SquadSettings& set, const SquadGlueSettings& glue)
    {
        std::set<std::string> out;
        const auto note = [&out](std::string_view fact) {
            if (fact.size() > kAbility.size() && fact.substr(0, kAbility.size()) == kAbility)
                out.emplace(fact.substr(kAbility.size()));
        };
        const auto roles = [&note](const PlanTemplate& plan) {
            for (const PlanRole& role : plan.roles)
                for (const auto& [fact, weight] : role.suits)
                    note(fact);
        };
        for (const PlanTemplate& plan : set.planning.plans)
            roles(plan);
        for (const ReadyAnswer& row : set.ready)
            roles(row.cast);
        for (const AssistRow& row : set.assist)
            for (const FactTest& test : row.helper)
                note(test.name);
        for (const DeployRow& row : glue.deploys)
            if (!row.needs.empty())
                out.insert(row.needs);
        return out;
    }

    Facts person_of(Handle who) const
    {
        Facts out;
        Outfit outfit;
        if (!outfits_ || !outfits_->of(who, outfit))
            return out;
        for (const auto& [name, value] : outfit.traits)
            out[name] = outfits_->trait(who, name, value);
        for (const std::string& purpose : outfit.purposes)
            out[std::string(kPurposeFact) + purpose] = 1;
        for (const std::string& ability : abilities_)
            out[std::string(kAbility) + ability] = outfits_->can(who, ability) ? 1.0 : 0.0;
        if (!outfit.role.empty())
            out["role." + outfit.role] = 1;
        out["seniority"] = outfit.seniority;
        return out;
    }

    // His trait row with his own numbers in it.
    TraitRow personal(Handle who, const TraitRow& row) const
    {
        Outfit outfit;
        if (!outfits_ || !outfits_->of(who, outfit))
            return row;
        return personal_traits(core_->settings().tactics, row, &outfit.seniority,
                               [&](std::string_view name, double fallback) {
                                   return outfits_->trait(who, name, fallback);
                               });
    }

    void look_now(SquadId squad, double now)
    {
        if (const auto look = looks_.find(squad); look != looks_.end())
            look->second.next = now;
    }

    bool can_use(Handle who, std::string_view purpose, const Vec3& at, Handle target) const
    {
#if NPCI_SQUAD_ORDNANCE
        if (!ordnance_)
            return false;
        OrdnanceUse use;
        use.npc = who;
        use.purpose = std::string(purpose);
        use.at = at;
        use.target = target;
        std::string kind;
        return ordnance_->can(use, kind);
#else
        (void)who, (void)purpose, (void)at, (void)target;
        return false;
#endif
    }

    bool throw_for(Handle who, std::string_view purpose, const Vec3& at, Handle target, std::string& error)
    {
#if NPCI_SQUAD_ORDNANCE
        if (ordnance_)
        {
            OrdnanceUse use;
            use.npc = who;
            use.purpose = std::string(purpose);
            use.at = at;
            use.target = target;
            return ordnance_->use(use, error);
        }
#else
        (void)who, (void)purpose, (void)at, (void)target;
#endif
        error = "no_ordnance";
        return false;
    }

    // He was let to use his ordnance. What he throws counts once it has left his hand, what he set off counts now.
    void begin_use(Handle who, std::uint64_t order, double now)
    {
#if NPCI_SQUAD_ORDNANCE
        double burst = 0;
        if (ordnance_ && ordnance_->throwing(who, burst))
        {
            UnderWay& next = throws_[who];
            next = UnderWay();
            next.order = order;
            next.burst = burst;
            return;
        }
#endif
        core_->thrown(who, 0, now);
        core_->order_done(who, order, true, "", now);
    }

    bool has_ordnance() const
    {
#if NPCI_SQUAD_ORDNANCE
        return ordnance_ != nullptr;
#else
        return false;
#endif
    }

    // A step of a plan wants smoke, a scan or the like: by somebody who cannot be seen from there, then by the man who
    // throws most, then by the nearest.
    void use_ordnance(const Event& said, double now)
    {
        const Group* const group = core_->groups().find(said.squad);
        if (!group || !has_ordnance())
            return;
        const std::string purpose(said.text("purpose"));
        const auto exposed = [&](const Vec3& feet) {
            if (!world_ || !world_->ready())
                return false;
            const Vec3 up{0, 0, world_->body().standing_eye};
            return world_->sees(said.position + up, feet + up);
        };
        std::vector<std::tuple<bool, double, double, Handle>> order;
        for (const GroupMember& member : group->members)
        {
            const auto him = men_.find(member.who);
            if (him == men_.end() || him->second.dead || him->second.out || him->second.riding ||
                !can_use(member.who, purpose, said.position, said.subject))
                continue;
            const double rate = outfits_ ? outfits_->trait(member.who, "grenade_rate", 1) : 1.0;
            order.emplace_back(exposed(member.position), -rate,
                               static_cast<double>(distance(member.position, said.position)), member.who);
        }
        std::sort(order.begin(), order.end());
        std::string why;
        for (const auto& [seen, rate, away, who] : order)
            if (throw_for(who, purpose, said.position, said.subject, why))
            {
                begin_use(who, 0, now);
                return;
            }
    }

    void play_scene(const Event& said)
    {
#if NPCI_SQUAD_REPERTOIRE
        if (!repertoire_)
            return;
        ClipAsk ask;
        ask.use = std::string(said.text("use"));
        for (const std::string& name : words(said.text("men")))
        {
            const Handle who = static_cast<Handle>(std::strtoull(name.c_str(), nullptr, 10));
            const auto him = men_.find(who);
            BodyFacts body;
            // Whoever still walks is not at his place.
            if (him == men_.end() || him->second.dead || him->second.out ||
                (body_ && body_->body(who, body) && (body.moving || body.scripted)))
                continue;
            if (ask.npc == kNoHandle)
                ask.npc = who;
            else
                ask.partners.push_back(who);
        }
        if (ask.npc == kNoHandle)
            return;
        ask.has_toward = said.number("placed") > 0;
        if (ask.has_toward)
        {
            ask.toward = said.position;
            ask.travel = static_cast<double>(
                distance(read<Vec3>(men_.find(ask.npc)->second.npc, g_layout.origin), said.position));
        }
        ClipPick pick;
        std::string why;
        const bool found = repertoire_->pick(ask, pick, why);
        pick.action = "breach"; // of "priorities" in actuation.json
        if ((!found || !repertoire_->play(pick, why)) &&
            told_.insert("scene " + ask.use).second)
            plugin::log("squad: no scene %s, the soldiers go on without it: %s", ask.use.c_str(), why.c_str());
#else
        (void)said;
#endif
    }

    static std::vector<std::string> words(std::string_view line)
    {
        std::vector<std::string> out;
        while (!line.empty())
        {
            const std::size_t end = std::min(line.find(' '), line.size());
            if (end > 0)
                out.emplace_back(line.substr(0, end));
            line.remove_prefix(std::min(end + 1, line.size()));
        }
        return out;
    }

    void weakness(const Event& said, double now)
    {
        if (!core_->groups().find(said.squad))
            return;
        Weakness weak;
        weak.opponent = said.subject;
        weak.kind = std::string(said.text("kind"));
        weak.strength = said.number("strength");
        weak.confidence = said.number("confidence", 1);
        weak.until = now + said.number("seconds");
        weak.answers = words(said.text("answers"));
        core_->vulnerable(said.squad, weak, *places_, now);
        look_now(said.squad, now);
    }

    void find_body(const Event& said, double now)
    {
        const SquadId squad = core_->groups().of(said.source);
        const Group* const group = core_->groups().find(squad);
        if (!group || static_cast<int>(said.number("team")) != group->team)
            return;
        if (knowledge_)
            knowledge_->note_stimulus(said.source, kBody, said.position, 1);
        core_->trigger(squad, kBodyFound);
        look_now(squad, now);
    }

    void out_of_fight(Handle who, bool out, double now)
    {
        const auto at = men_.find(who);
        if (at == men_.end() || at->second.dead || at->second.out == out)
            return;
        at->second.out = out;
        at->second.aside = false; // looked at again
        const SquadId squad = core_->groups().of(who);
        if (out)
        {
            at->second.riding = false;
            core_->stood_down(who, now);
        }
        else
            core_->rearmed(who, now);
        look_now(squad, now);
    }

    // The one it happened to: the subject when it is 1 of ours, else the source.
    void see_it_happen(Host& host, const Event& said, double now)
    {
        const Handle whom = men_.find(said.subject) != men_.end() ? said.subject : said.source;
        const auto known = men_.find(whom);
        const void* const entity = host.entity(whom);
        if (known == men_.end() || !entity)
            return;
        core_->witnessed(said.kind, read<std::int32_t>(entity, g_layout.team), read<Vec3>(entity, g_layout.origin),
                         whom, now);
    }

    // What a weapon takes per second from his full health. 1 when nobody can say how much that is.
    double share_of(const WeaponEffect& effect, Handle victim) const
    {
        BodyFacts facts;
        return body_ && body_->body(victim, facts) && facts.max_health > 0
                   ? effect.damage_per_second / facts.max_health
                   : effect.damage_per_second > 0 ? 1.0 : 0.0;
    }

    // What the game's own data say about him, for the rules of the trait table.
    Facts traits_of(Handle who, const Man& him) const
    {
        const Layout& l = g_layout;
        Facts out;
        out["armed"] = !l.has_weapon || handle_at(him.npc, l.weapon) != kNoHandle ? 1.0 : 0.0;
        out["combat_ai"] = 1;
        out["bears_arms"] = out["armed"];
        if (l.has_settings)
        {
            const auto* const rows =
                read<const unsigned char*>(reinterpret_cast<const void*>(g_host->image().base + l.row_table), 0);
            const std::int32_t row = read<std::int32_t>(him.npc, l.settings_index);
            if (rows && row >= 0)
            {
                const unsigned char* const own = rows + static_cast<std::size_t>(row) * l.row_size;
                out["mechanical"] = read<std::uint8_t>(own, l.row_mechanical) != 0 ? 1.0 : 0.0;
                out["combat_ai"] = read<std::uint8_t>(own, l.row_non_combat) != 0 ? 0.0 : 1.0;
                if (l.row_weapon != 0 && read<char>(own, l.row_weapon) != 0)
                    out["bears_arms"] = 1;
            }
        }
        if (l.has_shield)
            out["max_shield"] = read<std::int32_t>(him.npc, l.max_shield);
        const Group* const group = core_->groups().find(core_->groups().of(who));
        if (l.has_health && group)
        {
            std::vector<double> all;
            for (const GroupMember& member : group->members)
                if (const auto mate = men_.find(member.who); mate != men_.end() && !mate->second.dead)
                    all.push_back(read<std::int32_t>(mate->second.npc, l.max_health));
            if (!all.empty())
            {
                const auto middle = all.begin() + static_cast<std::ptrdiff_t>(all.size() / 2);
                std::nth_element(all.begin(), middle, all.end());
                if (*middle > 0)
                    out["health_against_squad"] = read<std::int32_t>(him.npc, l.max_health) / *middle;
            }
        }
        return out;
    }

    // Who the veteran is depends on the others, so it is looked at again when the squad changes.
    void check_traits(Host&)
    {
        for (auto& [who, him] : men_)
        {
            const Group* const group = core_->groups().find(core_->groups().of(who));
            const GroupMember* const member = group ? group->find(who) : nullptr;
            // A row somebody else gave him stays.
            if (him.dead || !member || member->traits.id != him.given_row)
                continue;
            const TraitRow* const row =
                resolve_traits(core_->settings().tactics, him.named_row, traits_of(who, him));
            if (!row)
                continue;
            const TraitRow own = personal(who, *row);
            if (row->id == him.given_row && same_numbers(own, member->traits))
                continue;
            std::string error;
            if (core_->set_traits(who, own, error))
                him.given_row = row->id;
        }
    }

    std::string key_of(Handle who, const std::vector<std::string>& names) const
    {
        std::string value;
        if (script_)
            for (const std::string& name : names)
                if (script_->key(who, name, value) && !value.empty())
                    return value;
        return {};
    }

    // A number, or the name of a point of the scale.
    static double level_of(const std::string& text, const ProfileScale& scale, double fallback)
    {
        if (text.empty())
            return fallback;
        for (const Profile& point : scale.profiles)
            if (point.id == text)
                return point.level;
        char* end = nullptr;
        const double number = std::strtod(text.c_str(), &end);
        return end && end != text.c_str() && *end == '\0' && std::isfinite(number) ? number : fallback;
    }

    void read_keys(Handle who)
    {
        const auto at = men_.find(who);
        const Group* const group = core_->groups().find(core_->groups().of(who));
        if (at == men_.end() || !group || !script_)
            return;
        const SquadGlueSettings& set = places_->settings();
        const std::string row = key_of(who, set.traits_keys);
        if (row != at->second.named_row)
        {
            at->second.named_row = row;
            if (!row.empty() && !core_->settings().tactics.row(row))
                plugin::warn("squad: %s has no trait row %s", kFile, row.c_str());
        }
        const TacticsSettings& tactics = core_->settings().tactics;
        core_->level(group->id, level_of(key_of(who, set.aggression_keys), tactics.aggression, group->aggression),
                     level_of(key_of(who, set.difficulty_keys), tactics.difficulty, group->difficulty));
        const std::string walks = key_of(who, set.patrol_keys);
        if (!walks.empty())
            looks_[group->id].patrols = level_of(walks, ProfileScale(), 1) != 0;
    }

    void fall(Handle who, Man& him, double now)
    {
        if (him.dead)
            return;
        him.dead = true;
        if (!him.joined)
            return;
        const Group* const group = core_->groups().find(core_->groups().of(who));
        const GroupMember* const own = group ? group->find(who) : nullptr;
        bool witnessed = false;
        if (own)
            for (const GroupMember& mate : group->members)
            {
                const auto other = men_.find(mate.who);
                const double away = static_cast<double>(distance(mate.position, own->position));
                if (mate.who != who && other != men_.end() && !other->second.dead &&
                    away <= places_->settings().witness_radius)
                    witnessed = true;
            }
        if (!witnessed)
            unseen_.insert(who);
        core_->died(who, witnessed, now);
    }

    void watch_man(Host& host, Handle who, Man& him, double now)
    {
        if (him.dead)
            return;
        if (host.npc(who) != him.npc || !alive_now(him.npc))
        {
            fall(who, him, now);
            return;
        }
        const int team = read<std::int32_t>(him.npc, g_layout.team);
        SquadId own = core_->groups().of(who);
        if (own != kNoSquad)
        {
            const Group* const group = core_->groups().find(own);
            // The team module tells the squad about a man who changed sides. Without it he just leaves.
            if (group && group->team != team)
            {
                if (host.service("team"))
                    return;
                core_->leave(who);
                own = kNoSquad;
            }
        }
        const TacticsSettings& tactics = core_->settings().tactics;
        if (own == kNoSquad && him.out)
            return;
        if (own == kNoSquad && ((body_ && body_->own_behavior(who)) || !passes(tactics.managed, traits_of(who, him))))
            return;
        SquadId to = has_sync_         ? sync_.wanted(*core_, him.npc, who, team, own != kNoSquad, now)
                     : own == kNoSquad ? core_->create(team, now)
                                       : kNoSquad;
        if (to != kNoSquad && to != own)
        {
            him.named_row = key_of(who, places_->settings().traits_keys);
            const TraitRow* const row = resolve_traits(tactics, him.named_row, traits_of(who, him));
            if (row && core_->join(to, who, personal(who, *row), now))
            {
                him.given_row = row->id;
                him.joined = true;
                read_keys(who);
            }
        }
        // Unarmed, or a player leads him.
        const bool aside = body_ && (body_->unarmed(who) || body_->led(who));
        if (him.joined && !him.out && aside != him.aside)
        {
            him.aside = aside;
            if (aside)
                core_->bystander(who, now);
            else
                core_->rearmed(who, now);
        }
        const Vitality is = vitality_of(him.npc);
        const double lost = him.last.health + him.last.shield - is.health - is.shield;
        him.last = is;
        if (lost > 0 && is.most > 0 && him.joined)
        {
            const Handle by = shooter(who, now);
            core_->hurt(who, std::min(1.0, lost / is.most), by, now);
            const void* const enemy = by != kNoHandle ? host.entity(by) : nullptr;
            if (enemy && g_layout.has_angles)
            {
                const Vec3 way = read<Vec3>(enemy, g_layout.origin) - read<Vec3>(him.npc, g_layout.origin);
                if (dot(way, forward_of(him.npc)) < 0)
                    core_->flanked(who, now);
            }
        }
    }

    // Who of the known enemies shot just now. A man nobody knows about is not named.
    Handle shooter(Handle who, double now) const
    {
        if (!g_layout.has_fired || !knowledge_)
            return kNoHandle;
        Handle out = kNoHandle;
        double latest = now - places_->settings().hurt_by;
        for (const Contact& contact : knowledge_->contacts_of_squad(core_->groups().of(who)))
        {
            const void* const enemy = g_host->entity(contact.who);
            if (!enemy || !is_character(contact.who))
                continue;
            const double fired = static_cast<double>(read<float>(enemy, g_layout.last_fired));
            if (fired >= latest)
            {
                latest = fired;
                out = contact.who;
            }
        }
        return out;
    }

    // Only NPCs and players have the fields of a character.
    bool is_character(Handle who) const
    {
        BodyFacts facts;
        return g_host->npc(who) != nullptr || (body_ && body_->body(who, facts));
    }

    // A squad that shoots at somebody sees when it hits.
    void watch_targets(Host& host, double now)
    {
        if (!g_layout.has_enemy || !g_layout.has_fired)
            return;
        std::map<Handle, Handle> shot_by; // target to the soldier who shot last
        std::map<Handle, float> when;
        const double since = now - places_->settings().dealt_by;
        for (const auto& [who, him] : men_)
        {
            if (him.dead || !him.joined)
                continue;
            const Handle enemy = handle_at(him.npc, g_layout.enemy);
            const float fired = read<float>(him.npc, g_layout.last_fired);
            if (enemy == kNoHandle || (senses_ && !senses_->sees(who, enemy)))
                continue;
            targets_.try_emplace(enemy);
            const auto known = when.find(enemy);
            if (static_cast<double>(fired) >= since && (known == when.end() || known->second < fired))
            {
                when[enemy] = fired;
                shot_by[enemy] = who;
            }
        }
        for (auto at = targets_.begin(); at != targets_.end();)
        {
            const void* const enemy = host.entity(at->first);
            if (!enemy || !is_character(at->first))
            {
                at = targets_.erase(at);
                continue;
            }
            Target& target = at->second;
            const Vitality is = vitality_of(enemy);
            const bool down = !alive_now(enemy);
            const double lost = target.last.health + target.last.shield - is.health - is.shield;
            const auto hero = shot_by.find(at->first);
            if (target.seen && lost > 0 && is.most > 0 && hero != shot_by.end())
                core_->did_damage(hero->second, std::min(1.0, lost / is.most),
                                  target.last.shield > 0 && is.shield <= 0, down, now);
            target.last = is;
            target.seen = true;
            at = down ? targets_.erase(at) : std::next(at);
        }
    }

    void hear(const Event& said, double now)
    {
        const SquadGlueSettings& set = places_->settings();
        const double away = said.number("distance");
        if (said.text("stimulus") != set.near_miss_stimulus || away > set.near_miss_radius ||
            men_.find(said.source) == men_.end())
            return;
        WeaponFacts weapon;
        const bool known = body_ && said.subject != kNoHandle && body_->weapon(said.subject, weapon);
        core_->near_miss(said.source, away, known ? weapon.damage_near : 0, now);
    }

    std::string state_of(SquadId squad) const
    {
        if (!knowledge_)
            return "relaxed";
        const AlertLevel level = knowledge_->alert_of_squad(squad).level;
        if (level == AlertLevel::relaxed)
            return "relaxed";
        if (level == AlertLevel::suspicious)
            return "suspicious";
        return knowledge_->search(squad).phase == SearchPhase::running ? "search" : "combat";
    }

    void look_at(Host& host, SquadId squad, Look& look, double now)
    {
        const SquadGlueSettings& set = places_->settings();
        look.state = state_of(squad);
        const bool relaxed = look.state == "relaxed";
        look.next = now + (relaxed ? set.relaxed_look : set.look);

        SquadPicture picture;
        picture.state = look.state;
        const Group* const group = core_->groups().find(squad);
        std::vector<Handle> living;
        for (const GroupMember& member : group->members)
            if (const auto at = men_.find(member.who); at != men_.end() && !at->second.dead && !at->second.out)
                living.push_back(member.who);
        std::map<Handle, double> noticed; // by the enemy who knows most of him
        std::set<Handle> known_of;
        if (knowledge_)
        {
            const double throw_radius = throw_radius_of(set);
            picture.challenge = knowledge_->challenge(squad);
            const std::vector<Threat> threats = knowledge_->threats_of_squad(squad);
            for (const Contact& contact : knowledge_->contacts_of_squad(squad))
            {
                // Whoever gave up is nobody to fight.
                if (body_ && body_->stood_down(contact.who))
                    continue;
                const auto known = std::find_if(threats.begin(), threats.end(),
                                                [&](const Threat& one) { return one.who == contact.who; });
                if (known == threats.end())
                    continue;
                EnemyPicture enemy;
                enemy.threat = *known;
                // More than an unknown soldier for somebody who has shown what he can do.
                enemy.danger = 1 + core_->settings().features.threat_weight * contact.threat;
                enemy.visible = contact.visible;
                enemy.seconds_unseen = std::max(0.0, now - contact.perceived);
                const ResourceEstimate means = knowledge_->resources(squad, contact.who);
                enemy.hurt = means.hurt;
                enemy.reloading = means.reloading;
                enemy.healing = means.healing;
                enemy.shield_broken = means.shield_broken;
                enemy.magazine = means.magazine;
                enemy.ability_ready = means.ability_ready;
                enemy.ability_seen = means.ability_seen;
                enemy.evidence = means.confidence;
                enemy.weak_known = true;
                for (const Vulnerability& one : knowledge_->vulnerabilities(contact.who, squad))
                {
                    Weakness weak;
                    weak.opponent = contact.who;
                    weak.kind = one.kind;
                    weak.strength = one.strength;
                    weak.confidence = one.confidence;
                    weak.until = one.until;
                    enemy.weak.push_back(std::move(weak));
                }
                const std::vector<WatchedSoldier> watched = knowledge_->watched(contact.who, living);
                enemy.unaware = !watched.empty();
                for (const WatchedSoldier& man : watched)
                {
                    enemy.unaware = enemy.unaware && man.state.unaware;
                    double& most = noticed[man.soldier];
                    most = std::max(most, man.state.level);
                    if (!man.state.unaware)
                        known_of.insert(man.soldier);
                }
                double share = 0;
                if (!contact.visible)
                    enemy.has_aim =
                        knowledge_->best_area(squad, contact.who, static_cast<float>(throw_radius), enemy.aim, share) &&
                        share > 0;
                // Learned only from players; for everybody else the list is empty.
                for (const Prediction& next : knowledge_->predictions(squad, contact.who))
                    enemy.will[next.what] = next.chance * next.confidence;
                for (const Habit& habit : knowledge_->habits(squad, contact.who))
                    enemy.habits[habit.what] = habit.share * habit.confidence;
                picture.enemies.push_back(enemy);
            }
        }

        firepower_.clear();
        double busy = 0, looked_at = 0;
        std::vector<Handle> buried;
        std::vector<std::pair<Handle, Vec3>> eyes;
        bool anybody = false;
        for (const GroupMember& member : group->members)
        {
            const auto at = men_.find(member.who);
            if (at == men_.end() || at->second.dead)
            {
                // The fight is over and everybody knows: the squad no longer counts him.
                if (relaxed && !member.believed_alive)
                    buried.push_back(member.who);
                continue;
            }
            // He surrendered or lies wounded: his squad counts him out.
            if (at->second.out)
                continue;
            anybody = true;
            // He belongs to them but gets no part in what they do.
            if (at->second.aside)
                continue;
            Man& him = at->second;
            MemberPicture seen = picture_of(host, squad, member, him, picture.enemies, now, eyes);
            if (const auto level = noticed.find(member.who); level != noticed.end())
            {
                seen.noticed = level->second;
                seen.unnoticed = known_of.find(member.who) == known_of.end();
                looked_at = std::max(looked_at, seen.noticed);
            }
            // The map gave him a post or a path. While all is calm nobody plans with him and no other place is his.
            if (relaxed && duties_ && duties_->holds(member.who))
                seen.can_act = false;
            else if (relaxed)
            {
                Order order;
                if (seen.moving && !core_->order_for(member.who, now, order))
                    him.busy_until = now + set.map_work;
                if (now < him.busy_until)
                    busy = 1;
                else if (!seen.moving && !places_->has_post(member.who))
                    places_->post(member.who, seen.position, seen.facing);
            }
            picture.members.push_back(std::move(seen));
        }
        if (!anybody)
            for (const GroupMember& member : group->members)
                if (std::find(buried.begin(), buried.end(), member.who) == buried.end())
                    buried.push_back(member.who);

        if (relaxed && look.patrols)
            places_->roam(squad);
        if (relaxed)
            places_->walk_patrol(squad);
        else if (look.state != "suspicious")
            picture.world = places_->ground(squad, now);
        if (look.state == "search")
            places_->watch_search(squad, eyes);
        if (relaxed)
            picture.world["rts"] = static_cast<double>(places_->patrol_of(squad).size());
        picture.world["wary"] = knowledge_ ? knowledge_->alert_of_squad(squad).search : 1.0;
        picture.world["busy"] = busy;
        picture.world["looked_at"] = looked_at;
        // Whom all their weapons together would take that long to bring down is armored for this squad.
        for (EnemyPicture& enemy : picture.enemies)
            if (const auto known = firepower_.find(enemy.threat.who); known != firepower_.end())
                enemy.armored = known->second > 0 ? clamp01(1 / (known->second * set.armored)) : 1.0;
        for (EnemyPicture& enemy : picture.enemies)
            enemy.heavy = body_ && body_->heavy_armor(enemy.threat.who);
        picture.friend_present = friend_near(squad, group->team, group->centre());

        // This can end the squad: nothing of `group` may be used after it.
        for (const Handle who : buried)
            core_->leave(who);
        if (!anybody)
            return;
        core_->look(squad, picture, *places_, now);
        deploy(host, squad, picture, now);
    }

    // A drone, a tick or whatever else the settings list, by 1 man who has his hands free.
    void deploy(Host& host, SquadId squad, const SquadPicture& picture, double now)
    {
        const Group* const group = core_->groups().find(squad);
        if (!group || !script_ || !body_)
            return;
        deploys_.fight(squad, picture.state == "combat", now);
        if (picture.enemies.empty())
            return;
        std::vector<DeployMan> men;
        std::map<Handle, const EnemyPicture*> against;
        for (const MemberPicture& member : picture.members)
        {
            DeployMan man;
            man.who = member.who;
            const EnemyPicture* nearest = nullptr;
            for (const EnemyPicture& enemy : picture.enemies)
                if (const double apart = distance(member.position, enemy.threat.position);
                    !nearest || apart < man.distance)
                {
                    nearest = &enemy;
                    man.distance = apart;
                }
            against[member.who] = nearest;
            Order order;
            const auto& verbs = places_->settings().verbs;
            const auto verb = core_->order_for(member.who, now, order) ? verbs.find(order.verb) : verbs.end();
            const bool deed = verb != verbs.end() && !verb->second.does.empty();
            man.free = member.can_act && !member.reloading && !member.moving && !deed;
            man.seen = member.sees_enemy;
            man.cover = std::max(0.0, member.cover);
            if (outfits_)
                man.can = [this, who = member.who](std::string_view ability) { return outfits_->can(who, ability); };
            men.push_back(man);
        }
        Handle who = kNoHandle;
        const DeployRow* const row = deploys_.next(
            squad, men, [&](std::string_view key) { return core_->tuning(squad, key, 0); },
            core_->tuning(squad, "first_deploy_delay_s", 0), core_->tuning(squad, "deploy_scale", 1), now, who,
            core_->features(squad));
        if (!row)
            return;
        const EnemyPicture& enemy = *against[who];
        const int team = group->team;
        std::string why;
        if (row->places.empty())
        {
            send_out(host, *row, who, enemy.threat.who, squad, team,
                     enemy.has_aim ? enemy.aim : enemy.threat.position, now, why);
            return;
        }
        PlaceWish wish;
        wish.squad = squad;
        wish.who = who;
        wish.threat = enemy.threat;
        wish.has_threat = true;
        for (const MemberPicture& member : picture.members)
            if (member.who == who)
                wish.from = member.position;
        for (const std::string& name : row->places)
        {
            wish.place = name;
            PlaceFound found;
            // What the place looks at is where the enemy has to pass.
            if (places_->place(wish, found) && send_out(host, *row, who, enemy.threat.who, squad, team,
                                                        found.has_watch ? found.watch : found.position, now, why))
                return;
        }
        deploys_.done(squad, *row, who, false, kNoHandle, now);
    }

    // The same because a script asks for it, whatever the squad would choose.
    bool deploy_now(Host& host, Handle who, std::string_view what, const Vec3* at, std::string& why)
    {
        const DeployRow* const row = deploys_.row(what);
        if (!row)
            why = "npc-tactics.json lists no machine " + std::string(what) + " under deploys";
        else if (!script_ || !body_)
            why = "the parts of the plugin that do it are off";
        else if (!body_->manages(who) || body_->unarmed(who) || body_->led(who))
            why = "the plugin does not steer him: he has to be alive, armed and past his first decision";
        else if (!row->needs.empty() && !(outfits_ && outfits_->can(who, row->needs)))
            why = "his role in outfit.json does not have the ability " + row->needs;
        if (!why.empty())
            return false;
        BodyFacts him, enemy;
        if (!body_->body(who, him))
        {
            why = "he is gone";
            return false;
        }
        const bool has_enemy = him.enemy != kNoHandle && body_->body(him.enemy, enemy);
        if (row->thrown && !has_enemy)
        {
            why = "he has no enemy";
            return false;
        }
        const Vec3 place = at ? *at : has_enemy ? enemy.origin : him.origin;
        return send_out(host, *row, who, has_enemy ? him.enemy : kNoHandle, core_->groups().of(who), him.team,
                        place, core_->now(), why);
    }

    // The 1 way a machine is sent out. `why` tells what went wrong when it was not.
    bool send_out(Host& host, const DeployRow& chosen, Handle who, Handle enemy, SquadId squad, int team,
                  const Vec3& at, double now, std::string& why)
    {
        const DeployRow* const row = &chosen;
        Event facts;
        facts.kind = row->task;
        facts.time = now;
        facts.source = who;
        facts.subject = enemy;
        facts.squad = squad;
        facts.at(at);
        facts.set("team", static_cast<double>(team));
        ScriptValue result;
        std::string used;
        // The task needs his whole body, so a hand signal ends first. Nothing is made for a man who cannot use it.
        const bool ready = body_->free_body(who, row->action);
        if (!ready)
            why = body_->why();
        const ScriptStatus status = !ready                          ? ScriptStatus::done
                                    : script_->can_run(row->task) ? script_->run(row->task, facts, &result, &used)
                                                                  : ScriptStatus::no_function;
        const Handle made =
            status == ScriptStatus::done && result.type == ScriptType::entity ? result.entity : kNoHandle;
        const bool worked = made != kNoHandle && (!row->thrown || body_->throw_grenade(who, &at, made));
        if (!ready)
            ;
        else if (status != ScriptStatus::done)
            why = "the task " + row->task + " did not run: " + status_text(status);
        else if (made == kNoHandle)
            why = "the task " + row->task +
                  " gave nothing: he is busy, or this place, level or model lacks what it needs";
        else if (!worked)
            why = body_->why();
        // `row` stays valid: only configure() replaces the rows.
        const bool flies_later = worked && row->thrown;
        if (flies_later)
        {
            UnderWay& next = throws_[who];
            next = UnderWay();
            next.machine = row->name;
            next.squad = squad;
            next.at = at;
        }
        if (squad != kNoSquad && flies_later)
            deploys_.begin(squad, *row, who, now);
        else if (squad != kNoSquad)
            deploys_.done(squad, *row, who, worked, row->thrown ? kNoHandle : made, now);
        if (status != ScriptStatus::done && status != ScriptStatus::not_ready && told_.insert(row->task).second)
            plugin::warn("squad: nobody can send out a %s, the task %s did not run", row->name.c_str(),
                         row->task.c_str());
        if (!flies_later)
            tell_deploy(host, worked, who, worked ? made : kNoHandle, squad, at, row->name, why, now);
        return worked;
    }

    static void tell_deploy(Host& host, bool worked, Handle who, Handle made, SquadId squad, const Vec3& at,
                            std::string_view what, std::string_view why, double now)
    {
        Event said;
        said.kind = worked ? "squad.deployed" : "squad.deploy_refused";
        said.time = now;
        said.source = who;
        said.subject = made;
        said.squad = squad;
        said.at(at).set("what", what);
        if (!worked)
            said.set("reason", why);
        host.kernel().publish(std::move(said));
    }

    // Only here a throw counts as made: for the pace of the squad, its plan and whoever listens.
    void end_throw(Host& host, const Event& said, double now)
    {
        const auto found = throws_.find(said.source);
        if (found == throws_.end())
            return;
        const UnderWay done = found->second;
        throws_.erase(found);
        const bool worked = said.kind == "actuation.thrown";
        if (done.machine.empty())
        {
            if (worked)
                core_->thrown(said.source, done.burst, now);
            core_->order_done(said.source, done.order, worked, worked ? "" : "no_throw", now);
            return;
        }
        const DeployRow* const row = deploys_.row(done.machine);
        if (row && done.squad != kNoSquad)
            deploys_.done(done.squad, *row, said.source, worked, kNoHandle, now);
        tell_deploy(host, worked, said.source, kNoHandle, done.squad, done.at, done.machine, said.text("reason"), now);
    }

    // The circle a grenade or suppressive fire is meant for.
    static double throw_radius_of(const SquadGlueSettings& set)
    {
        for (const auto& [name, row] : set.places)
            if (row.find == "throw")
                return row.radius;
        return 0;
    }

    MemberPicture picture_of(Host& host, SquadId squad, const GroupMember& member, Man& him,
                             const std::vector<EnemyPicture>& enemies, double now,
                             std::vector<std::pair<Handle, Vec3>>& eyes)
    {
        const Layout& l = g_layout;
        MemberPicture out;
        out.who = member.who;
        out.position = read<Vec3>(him.npc, l.origin);
        out.facing = forward_of(him.npc);
        const double most = l.has_health ? read<std::int32_t>(him.npc, l.max_health) : him.last.health;
        out.health = most > 0 ? clamp01(him.last.health / most) : 1;
        out.can_act = !l.has_script_state || read<std::int32_t>(him.npc, l.state) != l.script_state;
        out.weapon.mechanical = member.traits.mechanical ? 1 : 0;
        out.weapon.grenades = l.has_grenade && read<const void*>(him.npc, l.grenade) ? 1 : 0;
#if NPCI_SQUAD_ORDNANCE
        if (ordnance_ && !ordnance_->kinds(member.who).empty())
            out.weapon.grenades = 1;
#endif
        if (l.has_reload)
            if (const Handle gun = handle_at(him.npc, l.weapon); gun != kNoHandle)
                if (const void* const weapon = host.entity(gun))
                    out.reloading = read<std::uint8_t>(weapon, l.in_reload) != 0;
        if (l.has_shield)
            places_->shield(member.who, read<std::int32_t>(him.npc, l.max_shield));

        bool crouched = false;
        Vec3 eye = out.position;
        if (world_ && world_->ready())
            eye.z += world_->body().standing_eye;
        BodyFacts body;
        if (body_ && body_->body(member.who, body))
        {
            out.moving = body.moving;
            out.can_act = out.can_act && !body.scripted;
            crouched = body.stance == Stance::crouched;
            eye = body.eye;
            if (length(body.aim) > 0)
                out.facing = normalized(body.aim);
        }
        WeaponFacts gun;
        if (body_ && body_->weapon(member.who, gun))
        {
            out.ammo = gun.clip_size > 0 ? clamp01(static_cast<double>(gun.clip) / gun.clip_size) : 1;
            out.weapon.magazine = gun.clip_size;
            if (gun.clip > 0)
                him.out_of_ammo = false;
            out.weapon.shots_per_second = gun.shots_per_second;
            out.weapon.burst_shots = (gun.burst_min + gun.burst_max) / 2.0;
            out.weapon.burst_rest = (std::max(0.0, gun.rest_min) + std::max(0.0, gun.rest_max)) / 2;
            out.weapon.reach = gun.engage_max > 0 ? gun.engage_max : gun.range;
            out.weapon.standoff = gun.engage_min;
            out.weapon.close_damage = gun.damage_near;
            out.weapon.suppresses = gun.suppresses ? 1 : 0;
        }
        out.person = person_of(member.who);
        out.out_of_ammo = him.out_of_ammo;
        out.riding = him.riding;
        if (body_)
            out.lane_blocked = body_->lane(member.who).blocked;
        for (const EnemyPicture& enemy : enemies)
        {
            const bool sees = senses_ && senses_->sees(member.who, enemy.threat.who);
            out.sees_enemy = out.sees_enemy || sees;
            WeaponEffect effect;
            const double away = static_cast<double>(distance(out.position, enemy.threat.position));
            if (!body_ || !body_->weapon_effect(member.who, away, effect, enemy.threat.who))
                continue;
            firepower_[enemy.threat.who] += share_of(effect, enemy.threat.who);
            // What he sees he can hit. For the rest the ground between them decides how much of it he could.
            const double open = sees ? 1.0
                                     : core_->settings().features.blind_share *
                                           places_->sight(out.position, enemy.threat.position);
            out.odds.push_back(
                {enemy.threat.who, clamp01(effect.hit * open), share_of(effect, enemy.threat.who) * open});
        }
        if (!enemies.empty())
            out.cover = places_->cover_of(squad, out.position, crouched);
        // In the open: on the move while somebody can hit him.
        if (!out.moving || enemies.empty() || out.cover >= 1)
            him.open_since = -1;
        else if (him.open_since < 0)
            him.open_since = now;
        out.exposed = him.open_since >= 0 ? now - him.open_since : 0;
        eyes.emplace_back(member.who, eye);
        return out;
    }

    // A player of the own side, or another squad of it.
    bool friend_near(SquadId squad, int team, const Vec3& centre) const
    {
        const double radius = places_->settings().ground_radius;
        for (const SquadId other : core_->groups().ids())
        {
            const Group* const group = core_->groups().find(other);
            if (other != squad && group && group->team == team && group->living() > 0 &&
                static_cast<double>(distance(group->centre(), centre)) <= radius)
                return true;
        }
        for (const void* const player : players_.all(g_host->image()))
            if (alive_now(player) && read<std::int32_t>(player, g_layout.team) == team &&
                static_cast<double>(distance(read<Vec3>(player, g_layout.origin), centre)) <= radius)
                return true;
        return false;
    }

    // What an order means besides moving and shooting. The member planner does the rest.
    void begin_deed(const Event& said, double now)
    {
        Order order;
        if (!body_ || !core_->order_for(said.source, now, order))
            return;
        const auto& verbs = places_->settings().verbs;
        const auto verb = verbs.find(order.verb);
        if (verb == verbs.end() || verb->second.does.empty())
            return;
        const std::string& does = verb->second.does;
        if (does == "grenade")
        {
            // A place somebody named, else the one the throw was planned for. His sector is no such place.
            const Vec3* const at = order.has_position ? &order.position : order.at_watch ? &order.watch : nullptr;
            spatial::Throw arc;
            // What it is for decides what he throws. The service looks at the throw itself.
            if (at && !order.purpose.empty() && has_ordnance())
            {
                std::string why;
                if (throw_for(said.source, order.purpose, *at, order.target, why))
                    begin_use(said.source, order.id, now);
                else
                    core_->order_done(said.source, order.id, false, why, now);
                return;
            }
#if NPCI_SQUAD_ORDNANCE
            if (std::string none; ordnance_ && !ordnance_->ready(said.source, {}, none))
            {
                core_->order_done(said.source, order.id, false, none, now);
                return;
            }
#endif
            // Mates have moved since it was planned, so it is looked at once more.
            const bool safe = !at || (body_->plan_throw(said.source, *at, arc) && arc.found);
            const bool thrown = safe && body_->throw_grenade(said.source, at);
            if (!thrown)
            {
                core_->order_done(said.source, order.id, false, "no_throw", now);
                return;
            }
            UnderWay& next = throws_[said.source];
            next = UnderWay();
            next.order = order.id;
            next.burst = static_cast<double>(arc.burst_seconds);
            return;
        }
        if (does == "surrender")
        {
            // It outlives the order: he stays unarmed until somebody gives him his weapon back.
            std::string why;
            const bool gave_up = body_->stand_down(said.source, true, why);
            core_->order_done(said.source, order.id, gave_up, gave_up ? "" : why, now);
            return;
        }
        // Standing guard is only for a squad that suspects nothing.
        if (does == "guard_post" &&
            (state_of(order.squad) != "relaxed" || (duties_ && duties_->holds(said.source))))
            return;
        const bool begun = does == "guard_post" ? body_->guard_post(said.source, true)
                                                : does == "cease_fire" && body_->cease_fire(said.source, true);
        if (begun)
            doing_[said.source] = Deed{order.id, does, does == "guard_post"};
    }

    void end_deeds(double now)
    {
        for (auto at = doing_.begin(); at != doing_.end();)
        {
            Order order;
            const bool holds = core_->order_for(at->first, now, order) && order.id == at->second.order &&
                               (!at->second.relaxed_only || state_of(order.squad) == "relaxed");
            if (holds)
            {
                ++at;
                continue;
            }
            if (body_)
            {
                if (at->second.does == "guard_post")
                    body_->guard_post(at->first, false);
                else
                    body_->cease_fire(at->first, false);
            }
            at = doing_.erase(at);
        }
    }

    struct Target
    {
        Vitality last;
        bool seen = false;
    };

    std::unique_ptr<Coordinator> core_;
    std::unique_ptr<CoordinatorService> service_;
    std::unique_ptr<PlaceFinder> places_;
    DeployCore deploys_;
    SquadSync sync_;
    PlayerList players_;
    bool has_sync_ = false;
    bool configured_ = false;
    WorldApi* world_ = nullptr;
    Knowledge* knowledge_ = nullptr;
    Senses* senses_ = nullptr;
    Actuation* body_ = nullptr;
    ScriptBridge* script_ = nullptr;
    Debug* debug_ = nullptr;
    Outfits* outfits_ = nullptr;
    Duties* duties_ = nullptr;
#if NPCI_SQUAD_ORDNANCE
    Ordnance* ordnance_ = nullptr;
#endif
#if NPCI_SQUAD_REPERTOIRE
    Repertoire* repertoire_ = nullptr;
#endif
    std::set<std::string> abilities_;     // the abilities the settings ask about
    std::map<Handle, double> firepower_;  // of the squad looked at: what goes down of an enemy's health per second
    bool declared_ = false;
    std::set<std::string> told_;
    std::map<Handle, Man> men_;
    std::map<SquadId, Look> looks_;
    std::map<Handle, Target> targets_;
    std::map<Handle, Deed> doing_;
    std::map<Handle, UnderWay> throws_;
    std::set<Handle> unseen_; // fell where no mate was near
    double next_check_ = 0;
};
} // namespace

Module* squad_module()
{
    static SquadModule module;
    return &module;
}
} // namespace npci
