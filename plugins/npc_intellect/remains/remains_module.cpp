// The record of the dead in the game: hears who died and which bodies the scripts left, and moves those bodies.
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>

#include "../actuation/actuation_api.hpp"
#include "../core/module.hpp"
#include "../plugin.hpp"
#include "../script_bridge/script_bridge_api.hpp"
#include "../squad/squad_api.hpp"
#include "remains_core.hpp"

namespace npci
{
namespace
{
constexpr const char* kFile = "remains.json";

class RemainsModule final : public Module, public RemainsHands
{
  public:
    bool load(Host& host) override
    {
        const Field* const handle = host.build().field("entity.handle");
        const Field* const origin = host.build().field("entity.origin");
        if (!host.entities() || !host.ticks() || !handle || handle->size != sizeof(Handle) || !origin)
        {
            plugin::warn("remains: this game build gives no entity handles, places or server tick");
            return false;
        }
        handle_ = handle->at;
        origin_ = origin->at;
        const Field* const flags = host.build().field("entity.flags");
        if (!flags || flags->size != sizeof(std::uint32_t) || !host.build().value("entity_flag.highlights", highlights_))
            plugin::warn("remains: this game build lets no entity take a highlight later");
        else
            flags_ = flags->at;
        host_ = &host;
        core_ = std::make_unique<RemainsCore>(host.kernel(), *this);
        Problems problems;
        register_remains(host.registry(), *core_, &problems);
        for (const std::string& problem : problems)
            plugin::warn("remains: script cannot use %s", problem.c_str());
        host.provide("remains", static_cast<Remains*>(core_.get()));
        return true;
    }

    void configure(Host& host) override
    {
        std::string source;
        bool changed = false;
        if (!host.data(kFile, source, changed) || !changed)
            return;
        RemainsSettings next;
        Problems problems;
        const bool good = read_remains_settings(source, next, problems);
        for (const std::string& problem : problems)
            plugin::warn("%s: %s", kFile, problem.c_str());
        if (!good)
            return;
        core_->configure(std::move(next));
        prepared_ = false;
    }

    void level_start(Host&) override
    {
        core_->clear();
        squads_of_.clear();
        wrecks_.clear();
        told_.clear();
        prepared_ = false;
    }

    // The squad forgets its dead before their death is told.
    void decision(Host& host, void* npc, const Snapshot&) override
    {
        const auto* const squads = service_of<SquadService>(host, "squad");
        if (!npc || !squads)
            return;
        const Handle who = read<Handle>(npc, handle_);
        if (const auto* const bodies = service_of<Actuation>(host, "actuation"))
        {
            if (bodies->lacks(who).has(Mechanic::corpse))
                wrecks_.insert(who);
            else
                wrecks_.erase(who);
        }
        if (const SquadId squad = squads->squad_of(who); squad != kNoSquad)
            squads_of_[who] = squad;
    }

    void event(Host&, const Event& said) override
    {
        const RemainsSettings& settings = core_->settings();
        if (said.kind == "soldier.died")
        {
            // Of a machine nothing is left that somebody would find, check or search.
            if (wrecks_.erase(said.source) != 0)
            {
                squads_of_.erase(said.source);
                return;
            }
            const auto known = squads_of_.find(said.source);
            const SquadId squad = known == squads_of_.end() ? said.squad : known->second;
            core_->died(said.source, said.position, squad, static_cast<int>(said.number("team")));
            squads_of_.erase(said.source);
        }
        else if (!settings.body_event.empty() && said.kind == settings.body_event)
            core_->left_body(said.source, said.subject);
        else if (!settings.weapon_event.empty() && said.kind == settings.weapon_event && allow_highlight(said.subject))
            run(settings.light_weapon, about(said.subject));
    }

    void tick(Host&, double now) override
    {
        if (!prepared_)
            prepare();
        core_->tick(now);
    }

    bool pose(Handle body, const std::string& clip, const Vec3& at, double yaw, double until_s) override
    {
        Event facts = about(body);
        facts.at(at).set("clip", std::string_view(clip)).set("yaw", yaw).set("until", until_s);
        return run(core_->settings().pose_body, facts);
    }
    bool take_away(Handle body) override
    {
        return run(core_->settings().remove_body, about(body));
    }
    bool where(Handle body, Vec3& out) const override
    {
        const void* const entity = host_->entity(body);
        if (!entity)
            return false;
        out = read<Vec3>(entity, origin_);
        return true;
    }

  private:
    // The engine takes and sends the highlights of an entity only if it got one in the tick it was made. All that says
    // so is a flag, which its setters put there in that tick, and a weapon in somebody's hands got none.
    bool allow_highlight(Handle entity)
    {
        void* const object = flags_ ? host_->entity(entity) : nullptr;
        if (!object)
            return false;
        write(object, flags_, read<std::uint32_t>(object, flags_) | static_cast<std::uint32_t>(highlights_));
        return true;
    }

    Event about(Handle body) const
    {
        Event facts;
        facts.source = body;
        facts.time = host_->time();
        return facts;
    }

    // Once in each level, as soon as its scripts run.
    void prepare()
    {
        auto* const script = service_of<ScriptBridge>(*host_, "script_bridge");
        if (!script || !script->ready())
            return;
        prepared_ = true;
        const RemainsSettings& settings = core_->settings();
        Event on;
        on.set("on", 1.0);
        run(settings.keep_bodies, on);
        for (const auto& [name, value] : settings.convars)
        {
            Event facts;
            facts.set("name", std::string_view(name)).set("value", std::string_view(value));
            run(settings.convar, facts);
        }
    }

    bool run(const std::string& task, const Event& facts)
    {
        auto* const script = service_of<ScriptBridge>(*host_, "script_bridge");
        if (task.empty() || !script)
            return false;
        ScriptValue result;
        std::string used;
        if (!script->can_run(task) || script->run(task, facts, &result, &used) != ScriptStatus::done)
        {
            if (told_.insert(task).second)
                plugin::log("remains: the loaded scripts cannot run %s", task.c_str());
            return false;
        }
        return result.type != ScriptType::boolean || result.number != 0;
    }

    Host* host_ = nullptr;
    std::uint32_t handle_ = 0, origin_ = 0, flags_ = 0;
    std::int64_t highlights_ = 0;
    std::unique_ptr<RemainsCore> core_;
    std::map<Handle, SquadId> squads_of_;
    std::set<Handle> wrecks_; // machines
    std::set<std::string> told_;
    bool prepared_ = false;
};
} // namespace

Module* remains_module()
{
    static RemainsModule module;
    return &module;
}
} // namespace npci
