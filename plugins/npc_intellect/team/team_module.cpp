// Glue of the team module. It tells the core about the players and about soldiers who changed sides, answers where 2
// squads can meet, and asks a script of the game for help from outside. A yes is only given for help that really
// was sent.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "../actuation/actuation_api.hpp"
#include "../comms/comms_api.hpp"
#include "../core/engine_class.hpp"
#include "../core/module.hpp"
#include "../knowledge/knowledge_api.hpp"
#include "../outfit/outfit_api.hpp"
#include "../plugin.hpp"
#include "../script_bridge/script_bridge_api.hpp"
#include "../senses/senses_api.hpp"
#include "../squad/places_core.hpp"
#include "../squad/player_list.hpp"
#include "../world/world_api.hpp"
#include "team_core.hpp"

namespace npci
{
namespace
{
constexpr const char* kFile = "team.json";

struct Layout
{
    std::uint32_t handle = 0, origin = 0, team = 0, health = 0, max_health = 0, shield = 0, max_shield = 0;
    std::int64_t invalid = 0;
    bool has_most = false, has_shield = false;
};

Host* g_host = nullptr;
Layout g_layout;

Handle handle_of(const void* entity)
{
    const Handle handle = read<Handle>(entity, g_layout.handle);
    return static_cast<std::int64_t>(handle) == g_layout.invalid ? kNoHandle : handle;
}

double share_of(const void* entity, std::uint32_t at, std::uint32_t most_at)
{
    const double most = read<std::int32_t>(entity, most_at);
    return most > 0 ? clamp01(read<std::int32_t>(entity, at) / most) : 0;
}

class TeamModule final : public Module, public TeamWorld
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
            plugin::warn("team: bindings lack the field %s", name);
            good = false;
        };
        needed("entity.handle", 4, l.handle);
        needed("entity.origin", sizeof(Vec3), l.origin);
        needed("entity.team", 4, l.team);
        needed("entity.health", 4, l.health);
        if (!build.value("handle.invalid", l.invalid))
        {
            plugin::warn("team: bindings lack the value handle.invalid");
            good = false;
        }
        if (!good)
            return false;
        if (!host.entities() || !host.ticks())
        {
            plugin::warn("team: this game build gives no entity handles or no server tick");
            return false;
        }
        l.has_most = field("npc.max_health", 4, l.max_health);
        l.has_shield = field("npc.shield", 4, l.shield) && field("npc.max_shield", 4, l.max_shield);
        if (!players_.load(build) || !l.has_most)
            plugin::warn("team: bindings lack a part of the players, so the pace does not follow how they do");
        if (!l.has_shield)
            plugin::warn("team: bindings lack the shield of a player, so only health counts for the pace");
        if (!classes_.load(build))
            plugin::warn("team: bindings lack the AI class, so nobody says what kind of machine was turned");

        g_host = &host;
        core_ = std::make_unique<TeamCore>(host.kernel());
        core_->world(this);
        Problems problems;
        register_team(host.registry(), *core_, &problems);
        for (const std::string& problem : problems)
            plugin::warn("team: script cannot use %s", problem.c_str());
        host.provide("team", static_cast<TeamService*>(core_.get()));
        return true;
    }

    void configure(Host& host) override
    {
        std::string text_in;
        bool changed = false;
        if (!host.data(kFile, text_in, changed) || !changed)
            return;
        TeamSettings next;
        Problems problems;
        const bool good = read_team_settings(text_in, next, problems);
        for (const std::string& problem : problems)
            plugin::warn("%s: %s", kFile, problem.c_str());
        if (!good)
        {
            plugin::warn("%s cannot be used%s", kFile, configured_ ? ". The previous settings stay" : "");
            return;
        }
        core_->configure(std::move(next));
        configured_ = true;
    }

    void level_start(Host&) override
    {
        core_->clear();
        seen_.clear();
        next_look_ = 0;
    }

    void removed(void* npc) override
    {
        if (npc)
            core_->gone(handle_of(npc));
    }

    void tick(Host& host, double now) override
    {
        if (!configured_ || now < next_look_)
            return;
        next_look_ = now + core_->settings().glue.look;
        squads_ = service_of<SquadService>(host, "squad");
        world_ = service_of<WorldApi>(host, "world");
        knowledge_ = service_of<Knowledge>(host, "knowledge");
        senses_ = service_of<Senses>(host, "senses");
        script_ = service_of<ScriptBridge>(host, "script_bridge");
        body_ = service_of<Actuation>(host, "actuation");
        comms_ = service_of<CommsApi>(host, "comms");
        outfits_ = service_of<Outfits>(host, "outfit");
        const auto miss = [&](const void* service, const char* name, const char* what) {
            if (service)
                told_.erase(name);
            else if (told_.insert(name).second)
                plugin::log("team: no service %s, so %s", name, what);
        };
        miss(squads_, "squad", "there is nothing to do but the pace of the fight");
        miss(world_, "world", "squads do not link up and no squad comes to help");
        miss(knowledge_, "knowledge", "nobody is known to fight a player");
        miss(senses_, "senses", "a turned machine is noticed only from close by");
        miss(script_, "script_bridge", "no help comes from outside the level");
        miss(body_, "actuation", "a caller goes on firing");
        miss(comms_, "comms", "every radio counts as working");
        miss(outfits_, "outfit", "roles and seniority do not count for a call");
        if (world_ && !world_->ready())
            world_ = nullptr;

        core_->squads(squads_);
        if (squads_)
            watch_sides(host);
        core_->tick(look_at_players(host, now), now);
    }

    void event(Host&, const Event& said) override
    {
        if (configured_)
            core_->heard(said);
    }

    bool position(Handle who, Vec3& out) override
    {
        const void* const entity = who != kNoHandle ? g_host->entity(who) : nullptr;
        if (!entity)
            return false;
        out = read<Vec3>(entity, g_layout.origin);
        return true;
    }

    bool meeting_point(SquadId a, SquadId b, MeetingPoint& out) override
    {
        Walker one, other;
        if (!world_ || !walker(a, one) || !walker(b, other))
            return false;
        std::vector<Threat> threats;
        if (knowledge_)
        {
            // Each side only brings what it knows itself.
            threats = knowledge_->threats_of_squad(a);
            for (const Threat& threat : knowledge_->threats_of_squad(b))
                if (std::none_of(threats.begin(), threats.end(),
                                 [&](const Threat& known) { return known.who == threat.who; }))
                    threats.push_back(threat);
        }
        const spatial::RallyPoint found = world_->rally(one, other, threats);
        if (!found.found)
            return false;
        out.position = found.position;
        out.resource = point_resource(found.position);
        out.seconds = static_cast<double>(std::max(found.seconds_a, found.seconds_b));
        return true;
    }

    bool travel(SquadId squad, const Vec3& to, double& seconds) override
    {
        Walker man;
        if (!world_ || !walker(squad, man))
            return false;
        seconds = static_cast<double>(world_->travel_seconds(man, to));
        return seconds >= 0;
    }

    bool sees(Handle observer, Handle target) override
    {
        return senses_ && senses_->sees(observer, target);
    }

    std::string threat_class(Handle who) override
    {
        return classes_.of(*g_host, who);
    }

    std::vector<Handle> engaged(SquadId squad) override
    {
        std::vector<Handle> out;
        if (knowledge_)
            for (const Contact& contact : knowledge_->contacts_of_squad(squad))
                if (seen_.find(contact.who) != seen_.end())
                    out.push_back(contact.who);
        return out;
    }

    Landing landing(SquadId squad, const Vec3& where, const BackupEntry& way, Vec3& out) override
    {
        if (!world_)
            return Landing::unknown;
        const std::vector<Threat> threats = knowledge_ ? knowledge_->threats_of_squad(squad) : std::vector<Threat>{};
        const std::size_t looks = static_cast<std::size_t>(way.looks);
        if (way.sky > 0)
        {
            bool unfinished = false;
            for (const spatial::DropPlace& place :
                 world_->drop_places(where, static_cast<float>(way.nearest), static_cast<float>(way.farthest), threats,
                                     static_cast<float>(way.sky), static_cast<float>(way.room), looks,
                                     &unfinished))
                if (static_cast<double>(place.seen) <= way.seen_most)
                {
                    out = place.position;
                    return Landing::found;
                }
            // Out of time is not the same as no place: then whoever brings them looks near the caller.
            return unfinished ? Landing::unknown : Landing::none;
        }
        for (const spatial::EntrySpot& spot : world_->entries(where, {way.id}, threats, {}, looks))
        {
            const double away = static_cast<double>(distance(spot.position, where));
            if (static_cast<double>(spot.exposure) > way.seen_most || away < way.nearest || away > way.farthest)
                continue;
            out = spot.position;
            return Landing::found;
        }
        return Landing::none;
    }

    void caller_facts(Handle who, Facts& out) override
    {
        const void* const entity = who != kNoHandle ? g_host->entity(who) : nullptr;
        if (!entity || read<std::int32_t>(entity, g_layout.health) <= 0)
            out["alive"] = 0;
        if (body_)
            out["stood_down"] = body_->stood_down(who) ? 1 : 0;
        double until = 0, strength = 0;
        if (knowledge_)
            out["disoriented"] = knowledge_->disoriented(who, until, strength) ? strength : 0;
        Outfit outfit;
        if (!outfits_ || !outfits_->of(who, outfit))
            return;
        out["seniority"] = outfit.seniority;
        if (!outfit.role.empty())
            out["role." + outfit.role] = 1;
        for (const auto& [name, value] : outfit.traits)
            out["trait." + name] = outfits_->trait(who, name, value);
    }

    bool radio_works(SquadId squad) override
    {
        return !comms_ || comms_->radio_works(squad);
    }

    double ability(Handle who, std::string_view name, double fallback) override
    {
        return outfits_ && outfits_->can(who, name) ? outfits_->ability(who, name, fallback) : fallback;
    }

    void hold_fire(Handle who, double until) override
    {
        if (body_)
            body_->hold_fire_until(who, until);
    }

    bool call_task(std::string_view task, SquadId squad, Handle caller, const Vec3& where, const Facts& numbers,
                   Handle& provider, double& eta) override
    {
        if (!script_)
            return false;
        if (!script_->can_run(task))
        {
            if (script_->ready() && told_.insert("task " + std::string(task)).second)
                plugin::log("team: the loaded scripts cannot run %s, so no help comes that way",
                            std::string(task).c_str());
            return false;
        }
        Event facts;
        facts.kind = std::string(task);
        facts.time = g_host->time();
        facts.source = caller;
        facts.squad = squad;
        facts.at(where);
        for (const auto& [name, value] : numbers)
            facts.set(name, value);
        facts.set("team", squads_ ? static_cast<double>(squads_->team_of(squad)) : 0.0);
        ScriptValue result;
        std::string used;
        if (script_->run(task, facts, &result, &used) != ScriptStatus::done)
            return false;
        // Only an answer that says when or who is a promise.
        if (result.type == ScriptType::integer || result.type == ScriptType::number)
        {
            eta = result.number;
            return std::isfinite(eta) && eta > 0;
        }
        Vec3 from;
        if (result.type != ScriptType::entity || !position(result.entity, from))
            return false;
        provider = result.entity;
        Walker comer;
        comer.who = provider;
        comer.position = from;
        const float way = world_ ? world_->travel_seconds(comer, where) : -1.0f;
        // What flies in has no way on the ground. Its distance is the best guess there is.
        const float pace = world_ ? world_->run_speed() : 0.0f;
        if (way < 0 && pace <= 0)
            return false;
        eta = static_cast<double>(way >= 0 ? way : distance(from, where) / pace);
        return true;
    }

  private:
    struct Player
    {
        double left = -1; // health and shield at the last look, as shares
        double hit = -kAnyNumber;
    };

    // The man of the squad who leads it, else anybody.
    bool walker(SquadId squad, Walker& out)
    {
        if (!squads_)
            return false;
        const Handle leader = squads_->leader(squad);
        if (position(leader, out.position))
        {
            out.who = leader;
            return true;
        }
        for (const Handle who : squads_->members(squad))
            if (position(who, out.position))
            {
                out.who = who;
                return true;
            }
        return false;
    }

    void watch_sides(Host& host)
    {
        for (const SquadId squad : squads_->squads())
        {
            const int side = squads_->team_of(squad);
            for (const Handle who : squads_->members(squad))
                if (const void* const npc = host.npc(who))
                    if (const int now_on = read<std::int32_t>(npc, g_layout.team); now_on != side)
                        core_->changed_side(who, side, now_on);
        }
    }

    std::vector<PlayerPicture> look_at_players(Host& host, double now)
    {
        std::vector<PlayerPicture> out;
        if (!g_layout.has_most)
            return out;
        std::map<Handle, Player> still_here;
        for (const void* const entity : players_.all(host.image()))
        {
            PlayerPicture player;
            player.who = handle_of(entity);
            if (player.who == kNoHandle)
                continue;
            player.team = read<std::int32_t>(entity, g_layout.team);
            player.alive = read<std::int32_t>(entity, g_layout.health) > 0;
            player.health = share_of(entity, g_layout.health, g_layout.max_health);
            player.shield = g_layout.has_shield ? share_of(entity, g_layout.shield, g_layout.max_shield) : 0;
            const auto known = seen_.find(player.who);
            Player memo = known != seen_.end() ? known->second : Player();
            const double left = player.health + player.shield;
            if (memo.left >= 0 && left < memo.left)
                memo.hit = now;
            memo.left = left;
            player.fighting = now - memo.hit <= core_->settings().glue.fighting;
            still_here[player.who] = memo;
            out.push_back(player);
        }
        for (const auto& [who, memo] : seen_)
            if (still_here.find(who) == still_here.end())
                core_->gone(who);
        seen_ = std::move(still_here);

        std::set<Handle> fought;
        if (squads_)
            for (const SquadId squad : squads_->squads())
            {
                SquadService::Condition facts;
                if (!squads_->condition(squad, facts) || !facts.in_combat)
                    continue;
                for (const Handle who : engaged(squad))
                    fought.insert(who);
            }
        for (PlayerPicture& player : out)
            player.fighting = player.fighting || fought.count(player.who) != 0;
        return out;
    }

    std::unique_ptr<TeamCore> core_;
    EngineClasses classes_;
    PlayerList players_;
    bool configured_ = false;
    double next_look_ = 0;
    SquadService* squads_ = nullptr;
    WorldApi* world_ = nullptr;
    Knowledge* knowledge_ = nullptr;
    Senses* senses_ = nullptr;
    ScriptBridge* script_ = nullptr;
    Actuation* body_ = nullptr;
    CommsApi* comms_ = nullptr;
    Outfits* outfits_ = nullptr;
    std::set<std::string> told_;
    std::map<Handle, Player> seen_; // every connected player
};
} // namespace

Module* team_module()
{
    static TeamModule module;
    return &module;
}
} // namespace npci
