// Glue of the ordnance module: who carries what comes from the role, the arc from the world module, the weapon from a
// script of the game, and the throw is the game's own.
#include <algorithm>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "../actuation/actuation_api.hpp"
#include "../core/engine_class.hpp"
#include "../core/module.hpp"
#include "../knowledge/knowledge_api.hpp"
#include "../outfit/outfit_api.hpp"
#include "../plugin.hpp"
#include "../script_bridge/script_bridge_api.hpp"
#include "../squad/player_list.hpp"
#include "../squad/squad_api.hpp"
#include "../world/world_api.hpp"
#include "ordnance_core.hpp"

namespace npci
{
namespace
{
constexpr const char* kFile = "ordnance.json";
constexpr const char* kWeaponTask = "ordnance.weapon"; // of script-bridge.json
constexpr const char* kLanding = "world.grenade_thrown"; // where the game's own grenade will land
constexpr const char* kThrown = "actuation.thrown";
constexpr const char* kNotThrown = "actuation.throw_failed";
constexpr const char* kRate = "grenade_rate"; // of a squad in npc-tactics.json and of a man in outfit.json

class OrdnanceModule final : public Module
{
  public:
    bool load(Host& host) override
    {
        const Build& build = host.build();
        const Field* const handle = build.field("entity.handle");
        if (!handle || handle->size != 4 || !build.value("handle.invalid", invalid_))
        {
            plugin::warn("ordnance: bindings lack the handle of an entity");
            return false;
        }
        if (!host.entities() || !host.ticks())
        {
            plugin::warn("ordnance: this game build gives no entity handles or no server tick");
            return false;
        }
        handle_ = handle->at;
        if (!players_.load(build))
            plugin::warn("ordnance: bindings lack the list of players, so players on his side are not kept clear");
        host_ = &host;
        core_ = std::make_unique<OrdnanceCore>(host.kernel(), ports());
        Problems problems;
        register_ordnance(host.registry(), *core_, &problems);
        for (const std::string& problem : problems)
            plugin::warn("ordnance: script cannot use %s", problem.c_str());
        host.provide("ordnance", static_cast<Ordnance*>(core_.get()));
        return true;
    }

    void configure(Host& host) override
    {
        std::string text_in;
        bool changed = false;
        if (!host.data(kFile, text_in, changed) || !changed)
            return;
        OrdnanceSettings next;
        Problems problems;
        const bool good = read_ordnance_settings(text_in, next, problems);
        for (const std::string& problem : problems)
            plugin::warn("%s: %s", kFile, problem.c_str());
        if (!good)
        {
            plugin::warn("%s cannot be used%s", kFile, configured_ ? ". The previous settings stay" : "");
            return;
        }
        core_->configure(std::move(next));
        configured_ = true;
        told_.clear();
    }

    void level_start(Host&) override
    {
        core_->clear();
        told_.clear();
        next_look_ = 0;
    }

    void removed(void* npc) override
    {
        if (npc)
            core_->gone(handle_of(npc));
    }

    void event(Host&, const Event& said) override
    {
        if (said.kind == kLanding && said.has_position)
            core_->left_hand(said.source, &said.position);
        else if (said.kind == kThrown)
            core_->left_hand(said.source, nullptr);
        else if (said.kind == kNotThrown)
            core_->held_back(said.source);
    }

    void tick(Host&, double now) override
    {
        if (!configured_)
            return;
        core_->tick(now);
        if (now < next_look_)
            return;
        next_look_ = now + core_->settings().look_seconds;
        look();
    }

  private:
    template <class Api> Api* get(const char* name) const
    {
        return service_of<Api>(*host_, name);
    }

    Handle handle_of(const void* entity) const
    {
        const Handle handle = read<Handle>(entity, handle_);
        return static_cast<std::int64_t>(handle) == invalid_ ? kNoHandle : handle;
    }

    void once(const std::string& what)
    {
        if (told_.insert(what).second)
            plugin::log("ordnance: %s", what.c_str());
    }

    // What a level lacks is said once, and the throws at known threats are worked out before anybody asks.
    void look()
    {
        const auto* const actuation = get<Actuation>("actuation");
        auto* const world = get<WorldApi>("world");
        auto* const script = get<ScriptBridge>("script_bridge");
        const auto* const squads = get<SquadService>("squad");
        const auto* const knowledge = get<Knowledge>("knowledge");
        if (!actuation || !world || !script)
        {
            once("a service of actuation, world or script_bridge is missing, so nobody throws anything");
            return;
        }
        if (!world->ready() || !script->ready())
            return;
        for (const OrdnanceKind& kind : core_->settings().kinds)
        {
            WeaponFacts facts;
            if (kind.weapon.empty() ? !script->can_run(kind.task) : !actuation->weapon_named(kind.weapon, facts))
                once("this level has no " + (kind.weapon.empty() ? "script for " + kind.task : kind.weapon) + ", " +
                     kind.id + " is not used");
            else if (!kind.weapon.empty() && !world->projectile(kind.projectile))
                once("world.json has no projectile " + kind.projectile + ", " + kind.id + " is not used");
        }
        if (!script->can_run(kWeaponTask))
            once("no script can hand out a weapon, so nobody throws anything");
        if (!squads || !knowledge)
            return;
        for (const SquadId squad : squads->squads())
        {
            const std::vector<Threat> threats = knowledge->threats_of_squad(squad);
            if (threats.empty())
                continue;
            for (const Handle who : squads->members(squad))
                for (const Threat& threat : threats)
                    for (const std::string& purpose : core_->settings().prepared)
                        core_->prepare({who, purpose, threat.position, threat.who});
        }
    }

    std::vector<spatial::Friend> friends(Handle npc, float seconds) const
    {
        std::vector<spatial::Friend> out;
        const auto* const actuation = get<Actuation>("actuation");
        BodyFacts self;
        if (!actuation || !actuation->body(npc, self))
            return out;
        const auto add = [&](Handle who) {
            BodyFacts body;
            if (who != kNoHandle && actuation->body(who, body) && body.alive && body.team == self.team)
                out.push_back({who, body.origin + body.velocity * seconds});
        };
        add(npc);
        if (const auto* const squads = get<SquadService>("squad"))
            for (const SquadId squad : squads->squads())
                for (const Handle who : squads->members(squad))
                    if (who != npc)
                        add(who);
        for (const void* const player : players_.all(host_->image()))
            add(handle_of(player));
        return out;
    }

    Event facts(const char* task, Handle npc, const Vec3& at) const
    {
        Event out;
        out.kind = task;
        out.time = host_->time();
        out.source = npc;
        const auto* const squads = get<SquadService>("squad");
        out.squad = squads ? squads->squad_of(npc) : kNoSquad;
        out.at(at);
        return out;
    }

    bool run(const std::string& task, const Event& with, ScriptValue& result)
    {
        auto* const script = get<ScriptBridge>("script_bridge");
        if (!script || !script->can_run(task))
            return false;
        std::string used;
        const ScriptStatus status = script->run(task, with, &result, &used);
        if (status != ScriptStatus::done && status != ScriptStatus::not_ready && told_.insert(task).second)
            plugin::warn("ordnance: the task %s did not run", task.c_str());
        return status == ScriptStatus::done;
    }

    OrdnancePorts ports()
    {
        OrdnancePorts out;
        out.loaded = [this](const std::string& weapon) {
            const auto* const actuation = get<Actuation>("actuation");
            auto* const script = get<ScriptBridge>("script_bridge");
            WeaponFacts facts;
            return actuation && script && script->can_run(kWeaponTask) && actuation->weapon_named(weapon, facts);
        };
        out.can_run = [this](const std::string& task) {
            auto* const script = get<ScriptBridge>("script_bridge");
            return script && script->can_run(task);
        };
        out.projectile = [this](const std::string& id) {
            const auto* const world = get<WorldApi>("world");
            return world && world->ready() && world->projectile(id);
        };
        out.able = [this](Handle npc, const std::string& ability) {
            const auto* const outfits = get<Outfits>("outfit");
            return !outfits || outfits->can(npc, ability);
        };
        out.preferred = [this](Handle npc) {
            const auto* const outfits = get<Outfits>("outfit");
            Outfit outfit;
            return outfits && outfits->of(npc, outfit) ? outfit.ordnance : std::vector<std::string>();
        };
        out.rate = [this](Handle npc) {
            const auto* const squads = get<SquadService>("squad");
            const auto* const outfits = get<Outfits>("outfit");
            const SquadId squad = squads ? squads->squad_of(npc) : kNoSquad;
            return (squad != kNoSquad ? squads->tuning(squad, kRate, 1) : 1.0) *
                   (outfits ? outfits->trait(npc, kRate, 1) : 1.0);
        };
        out.load = [this](Handle npc) {
            const auto* const outfits = get<Outfits>("outfit");
            return outfits ? outfits->trait(npc, "grenade_supply", 1) : 1.0;
        };
        out.squad_of = [this](Handle npc) {
            const auto* const squads = get<SquadService>("squad");
            return squads ? squads->squad_of(npc) : kNoSquad;
        };
        out.place = [this](Handle npc, Vec3& feet, Vec3& hand) {
            const auto* const actuation = get<Actuation>("actuation");
            BodyFacts body;
            if (!actuation || !host_->npc(npc) || !actuation->body(npc, body) || !body.alive)
                return false;
            feet = body.origin;
            hand = body.eye;
            return true;
        };
        out.friends = [this](Handle npc, float seconds) { return friends(npc, seconds); };
        out.solve = [this](const ThrowWish& wish) {
            auto* const world = get<WorldApi>("world");
            return world && world->ready() ? world->throw_arc(wish) : spatial::Throw();
        };
        out.give = [this](Handle npc, const std::string& weapon) {
            Event with = facts(kWeaponTask, npc, {});
            with.set("weapon", std::string_view(weapon));
            ScriptValue result;
            return run(kWeaponTask, with, result) && result.type == ScriptType::entity ? result.entity : kNoHandle;
        };
        out.toss = [this](Handle npc, const Vec3& aim, Handle weapon, std::string& error) {
            auto* const actuation = get<Actuation>("actuation");
            if (actuation && actuation->throw_grenade(npc, &aim, weapon))
                return true;
            error = actuation ? actuation->why() : "nothing carries out throws";
            return false;
        };
        out.trigger = [this](Handle npc, const OrdnanceKind& kind, const Vec3& at) {
            Event with = facts(kind.task.c_str(), npc, at);
            with.set("radius", kind.radius).set("seconds", kind.seconds).set("cone", kind.cone);
            ScriptValue result;
            return run(kind.task, with, result) && (result.type != ScriptType::boolean || result.number != 0);
        };
        out.left = [this](Handle npc, const OrdnanceKind& kind, const Vec3& lands) {
            Event with = facts(kind.out_task.c_str(), npc, lands);
            with.set("weapon", std::string_view(kind.weapon));
            ScriptValue result;
            run(kind.out_task, with, result);
        };
        out.zone = [this](const spatial::Zone& zone) {
            if (auto* const world = get<WorldApi>("world"))
                world->set_danger(zone);
        };
        return out;
    }

    Host* host_ = nullptr;
    std::uint32_t handle_ = 0;
    std::int64_t invalid_ = 0;
    PlayerList players_;
    std::unique_ptr<OrdnanceCore> core_;
    bool configured_ = false;
    double next_look_ = 0;
    std::set<std::string> told_;
};
} // namespace

Module* ordnance_module()
{
    static OrdnanceModule module;
    return &module;
}
} // namespace npci
