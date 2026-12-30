// Glue of the idle life: it says who is calm and free, finds the places and plays the clips. A module of its own, so
// it runs also where the engine sites of the patrol module are not known.
#include <algorithm>
#include <cmath>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "../core/module.hpp"
#include "../knowledge/knowledge_api.hpp"
#include "../plugin.hpp"
#include "../squad/squad_api.hpp"
#include "../world/world_api.hpp"
#if __has_include("../repertoire/repertoire_api.hpp")
#include "../repertoire/repertoire_api.hpp"
#define NPCI_HAS_REPERTOIRE 1
#endif
#include "duty_api.hpp"
#include "idle_api.hpp"
#include "idle_core.hpp"

namespace npci
{
namespace
{
constexpr const char* kFile = "idle.json";
constexpr const char* kAction = "scene"; // of "priorities" in actuation.json

class IdleModule final : public Module, public IdleWorld, public Pastime
{
  public:
    bool load(Host& host) override
    {
        const Field* const handle = host.build().field("entity.handle");
        if (!handle || handle->size != sizeof(Handle))
        {
            plugin::warn("idle: bindings lack the field entity.handle");
            return false;
        }
        if (!host.entities() || !host.ticks())
        {
            plugin::warn("idle: this game build gives no entity handles or no server tick");
            return false;
        }
        handle_ = handle->at;
        host_ = &host;
        life_ = std::make_unique<IdleLife>(host.kernel());
        host.provide("idle", static_cast<Pastime*>(this));
        return true;
    }

    void configure(Host& host) override
    {
        std::string text_in;
        bool changed = false;
        if (!host.data(kFile, text_in, changed) || !changed)
            return;
        IdleSettings next;
        Problems problems;
        const bool good = read_idle_settings(text_in, next, problems);
        for (const std::string& problem : problems)
            plugin::warn("%s: %s", kFile, problem.c_str());
        if (!good)
        {
            plugin::warn("%s cannot be used%s", kFile, configured_ ? ". The previous settings stay" : "");
            return;
        }
        life_->configure(std::move(next));
        configured_ = true;
        told_.clear();
    }

    void level_start(Host&) override
    {
        life_->clear();
        next_look_ = 0;
        told_.clear();
    }

    void removed(void* npc) override
    {
        if (npc)
            life_->gone(read<Handle>(npc, handle_));
    }

    void tick(Host& host, double now) override
    {
        if (!configured_ || now < next_look_)
            return;
        next_look_ = now + life_->settings().look;
        squads_ = service_of<SquadService>(host, "squad");
        knowledge_ = service_of<Knowledge>(host, "knowledge");
        hands_ = service_of<Actuation>(host, "actuation");
        ground_ = service_of<WorldApi>(host, "world");
        duties_ = service_of<Duties>(host, "duty");
        if (!squads_ || !knowledge_ || !hands_)
        {
            once("services", "idle: no squad, knowledge or actuation, so nobody passes the time");
            return;
        }
        life_->tick(*this, look(), now);
    }

    bool walks(Handle who) const override
    {
        const Duties* const duties = service_of<Duties>(*host_, "duty");
        return life_->walks(who) || (duties && duties->holds(who));
    }

    double clip_seconds(Handle who, const std::string& clip) const override
    {
        return hands_->has_sequence(who, clip) ? hands_->sequence_seconds(who, clip) : 0;
    }

    bool play(Handle who, const std::string& clip, const double* yaw) override
    {
        return hands_->play_sequence(who, clip, yaw, true, kAction);
    }

    bool knows_use(const std::string& use) const override
    {
#ifdef NPCI_HAS_REPERTOIRE
        if (const Repertoire* const all = service_of<Repertoire>(*host_, "repertoire"))
            for (const std::string& known : all->uses())
                if (known == use)
                    return true;
#endif
        (void)use;
        return false;
    }

    bool play_use(Handle who, Handle mate, const std::string& use, double& seconds) override
    {
#ifdef NPCI_HAS_REPERTOIRE
        Repertoire* const all = service_of<Repertoire>(*host_, "repertoire");
        ClipAsk ask;
        ask.use = use;
        ask.npc = who;
        if (mate != kNoHandle)
            ask.partners.push_back(mate);
        ClipPick pick;
        std::string error;
        if (!all || !all->pick(ask, pick, error))
            return false;
        pick.action = kAction;
        pick.holds = true; // the next clip of his life or clear() ends it
        if (!all->play(pick, error))
            return false;
        seconds = pick.seconds;
        return true;
#else
        (void)who, (void)mate, (void)use, (void)seconds;
        return false;
#endif
    }

    void clear(Handle who) override
    {
        hands_->clear_clip(who, kAction);
    }

    bool find_place(const IdleMan& man, const std::string& kind, double within, const std::vector<Vec3>& taken,
                    IdlePlace& out) override
    {
        if (!ground_ || !ground_->ready())
            return false;
        if (!ground_->clip_place_kind(kind))
        {
            once(kind, "idle: world.json has no clip place " + kind);
            return false;
        }
        Walker walker;
        walker.who = man.who;
        walker.position = man.at;
        const std::vector<spatial::ClipPlace> places =
            ground_->clip_places(walker, kind, man.at, static_cast<float>(within), taken, 1);
        if (places.empty())
            return false;
        out.at = places.front().position;
        out.yaw = static_cast<double>(places.front().yaw);
        return true;
    }

    bool find_round(const IdleMan& man, const Vec3& home, double radius, double degrees, Vec3& out) override
    {
        if (!ground_ || !ground_->ready())
            return false;
        Walker walker;
        walker.who = man.who;
        walker.position = man.at;
        constexpr double kRadians = 0.017453292519943295;
        const Vec3 way{static_cast<float>(std::cos(degrees * kRadians)), static_cast<float>(std::sin(degrees * kRadians)),
                       0};
        // Inside a building the full distance is often beyond the wall.
        for (const double share : {1.0, 0.75, 0.5})
        {
            spatial::Place place;
            if (ground_->ground(home + way * static_cast<float>(radius * share), place) &&
                ground_->travel_seconds(walker, place.position) >= 0)
            {
                out = place.position;
                return true;
            }
        }
        return false;
    }

    bool go(Handle who, const Vec3& to, double arrive) override
    {
        LegRequest leg;
        leg.point = to;
        leg.arrive_radius = static_cast<float>(arrive);
        return hands_->move_to(who, leg);
    }

    LegState leg(Handle who) const override
    {
        return hands_->leg(who);
    }

  private:
    std::vector<IdleMan> look() const
    {
        std::vector<IdleMan> men;
        for (const SquadId squad : squads_->squads())
        {
            SquadService::Condition state;
            const bool quiet = knowledge_->alert_of_squad(squad).level == AlertLevel::relaxed &&
                               squads_->condition(squad, state) && !state.in_combat;
            for (const Handle who : squads_->members(squad))
            {
                BodyFacts body;
                if (!hands_->body(who, body) || !body.alive)
                    continue;
                IdleMan man;
                man.who = who;
                man.at = body.origin;
                man.calm = quiet && body.enemy == kNoHandle &&
                           knowledge_->alert_of_member(who).level == AlertLevel::relaxed;
                man.free = !body.traversing && !hands_->stood_down(who) && !hands_->led(who) && !hands_->riding(who);
                man.moving = body.moving;
                man.scripted = body.scripted;
                Order order;
                const std::vector<std::string>& routines = life_->settings().routines;
                man.ordered = squads_->order_for(who, order) &&
                              std::find(routines.begin(), routines.end(), order.plan) == routines.end();
                man.armed = !hands_->unarmed(who);
                man.pastimes = !hands_->lacks(who).has(Mechanic::pastime);
                man.wanted = duties_ && duties_->holds(who);
                men.push_back(man);
            }
        }
        return men;
    }

    void once(const std::string& key, const std::string& line)
    {
        if (told_.insert(key).second)
            plugin::log("%s", line.c_str());
    }

    Host* host_ = nullptr;
    std::uint32_t handle_ = 0;
    std::unique_ptr<IdleLife> life_;
    bool configured_ = false;
    double next_look_ = 0;
    SquadService* squads_ = nullptr;
    Knowledge* knowledge_ = nullptr;
    Actuation* hands_ = nullptr;
    WorldApi* ground_ = nullptr;
    Duties* duties_ = nullptr;
    std::set<std::string> told_;
};
} // namespace

Module* idle_module()
{
    static IdleModule module;
    return &module;
}
} // namespace npci
