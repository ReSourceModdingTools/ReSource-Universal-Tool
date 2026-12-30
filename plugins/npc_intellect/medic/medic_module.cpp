// The acts with the wounded and the dead in the game: hands the core what it asks about people, bodies, clips and
// places, and plays what it decided through the service "actuation".
#include <cctype>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "../actuation/actuation_api.hpp"
#include "../core/engine_class.hpp"
#include "../core/module.hpp"
#include "../knowledge/knowledge_api.hpp"
#include "../member/member_api.hpp"
#include "../outfit/outfit_api.hpp"
#include "../plugin.hpp"
#include "../remains/remains_api.hpp"
#include "../repertoire/clip_facts.hpp"
#include "../squad/squad_api.hpp"
#include "../world/world_api.hpp"
#include "medic_core.hpp"

namespace npci
{
namespace
{
constexpr const char* kFile = "medic.json";
constexpr const char* kAction = "medic"; // of "priorities" in actuation.json
constexpr const char* kCover = "cover";
constexpr double kDegrees = 57.295779513082320876;

class MedicModule final : public Module, public MedicWorld
{
  public:
    bool load(Host& host) override
    {
        if (!host.entities() || !host.ticks())
        {
            plugin::warn("medic: this game build gives no entity handles or no server tick");
            return false;
        }
        const Field* const handle = host.build().field("entity.handle");
        if (!handle || handle->size != sizeof(Handle))
        {
            plugin::warn("medic: bindings lack the field entity.handle");
            return false;
        }
        handle_ = handle->at;
        if (!classes_.load(host.build()))
            plugin::warn("medic: bindings lack the AI class, so no act with a machine or a creature comes up");
        host_ = &host;
        core_ = std::make_unique<MedicCore>(host.kernel(), *this);
        Problems problems;
        register_medic(host.registry(), *core_, &problems);
        for (const std::string& problem : problems)
            plugin::warn("medic: script cannot use %s", problem.c_str());
        host.provide("medic", static_cast<Medic*>(core_.get()));
        return true;
    }

    void unload() override
    {
        if (core_ && find_services())
            core_->release_all();
    }

    void configure(Host& host) override
    {
        std::string source;
        bool changed = false;
        if (!host.data(kFile, source, changed) || !changed)
            return;
        MedicSettings next;
        Problems problems;
        const bool good = read_medic_settings(source, next, problems);
        for (const std::string& problem : problems)
            plugin::warn("%s: %s", kFile, problem.c_str());
        if (!good)
        {
            plugin::warn("%s cannot be used%s", kFile, configured_ ? ". The previous settings stay" : "");
            return;
        }
        // Whoever is in an act is let go of first, which needs the hands.
        if (!find_services())
            core_->clear();
        core_->configure(std::move(next));
        configured_ = true;
    }

    void level_start(Host&) override
    {
        core_->clear();
        seen_.clear();
        fought_.clear();
        told_.clear();
        facing_.clear();
        clips_.clear();
    }

    void decision(Host&, void* npc, const Snapshot&) override
    {
        if (npc)
            seen_.insert(read<Handle>(npc, handle_));
    }

    void event(Host&, const Event& said) override
    {
        if (said.kind == "soldier.downed")
            core_->look_now();
    }

    void removed(void* npc) override
    {
        if (!npc)
            return;
        const Handle who = read<Handle>(npc, handle_);
        seen_.erase(who);
        if (find_services())
            core_->gone(who);
    }

    void tick(Host&, double now) override
    {
        if (!configured_ || !find_services())
            return;
        // `hands_` may be there while the squads are not: then nobody is a soldier and only bodies are left.
        if (squads_)
            for (const SquadId squad : squads_->squads())
            {
                SquadService::Condition facts;
                if (squads_->condition(squad, facts) && facts.in_combat)
                    fought_[squad] = now;
            }
        core_->tick(now);
    }

    std::vector<Handle> soldiers() override
    {
        std::vector<Handle> out;
        if (squads_)
            for (const SquadId squad : squads_->squads())
                for (const Handle who : squads_->members(squad))
                    out.push_back(who);
        return out;
    }

    std::vector<Handle> others() override
    {
        std::vector<Handle> out;
        for (const Handle who : seen_)
            if (!squads_ || squads_->squad_of(who) == kNoSquad)
                out.push_back(who);
        return out;
    }

    std::vector<BodyLook> bodies() override
    {
        std::vector<BodyLook> out;
        if (!remains_)
            return out;
        for (const Remain& remain : remains_->all())
        {
            BodyLook body;
            body.id = remain.id;
            body.actor = remains_->body(remain.id);
            body.place = remain.place;
            // As he was put there last, else as he faced when he lived.
            auto faced = facing_.find(body.actor);
            if (body.actor == kNoHandle || faced == facing_.end())
                faced = facing_.find(remain.was);
            body.yaw = faced != facing_.end() ? faced->second : 0;
            body.team = remain.team;
            body.died = remain.died;
            body.found = remain.found;
            out.push_back(body);
        }
        return out;
    }

    bool person(Handle who, PersonLook& out) override
    {
        BodyFacts body;
        if (!hands_->body(who, body))
            return false;
        out.place = body.origin;
        out.yaw = std::atan2(static_cast<double>(body.aim.y), static_cast<double>(body.aim.x)) * kDegrees;
        facing_[who] = out.yaw;
        out.team = body.team;
        out.kind = classes_.of(*host_, who);
        out.alive = body.alive;
        out.downed = hands_->downed(who);
        out.disabled = hands_->disabled(who);
        out.lies = hands_->lies(who);
        out.stood_down = hands_->stood_down(who);
        out.free = !body.scripted && !body.traversing && !hands_->riding(who);
        return true;
    }

    bool fact(Handle who, std::string_view name, double& out) override
    {
        BodyFacts body;
        if (!hands_->body(who, body))
            return false;
        if (name == "health")
        {
            out = body.max_health > 0 ? static_cast<double>(body.health) / body.max_health : 0;
            return body.max_health > 0;
        }
        if (name == "disabled")
        {
            out = hands_->disabled(who) ? 1 : 0;
            return true;
        }
        if (name == "enemy")
        {
            out = body.enemy != kNoHandle ? 1 : 0;
            return true;
        }
        if (name == "hit_s")
        {
            HitFacts hit;
            out = hands_->last_hit(who, hit) ? host_->time() - hit.at : std::numeric_limits<double>::max();
            return true;
        }
        if (name == "hit_group")
        {
            HitFacts hit;
            out = hands_->last_hit(who, hit) ? hit.group : 0;
            return true;
        }
        if (name == "hit_angle")
        {
            HitFacts hit;
            BodyFacts from;
            if (!hands_->last_hit(who, hit) || hit.attacker == who || !hands_->body(hit.attacker, from))
                return false;
            out = away_from(body.aim, from.origin - body.origin);
            return true;
        }
        if (name == "speed" || name == "move_angle")
        {
            const double speed = std::hypot(static_cast<double>(body.velocity.x), static_cast<double>(body.velocity.y));
            out = name == "speed" ? speed : speed > 0 ? away_from(body.aim, body.velocity) : 0;
            return true;
        }
        if (name == "crouched")
        {
            out = body.stance != Stance::standing ? 1 : 0;
            return true;
        }
        if (name == "alert")
        {
            if (!knowledge_)
                return false;
            out = static_cast<double>(static_cast<int>(knowledge_->alert_of_member(who).level));
            return true;
        }
        if (name == "exposed")
        {
            if (!world_ || !knowledge_)
                return false;
            const std::vector<Threat> threats = knowledge_->threats_of_member(who);
            out = threats.empty()
                      ? 0
                      : static_cast<double>(world_->exposure(body.origin, spatial::Stance::standing, threats).hittable);
            return true;
        }
        MemberView view;
        if (!squads_ || !squads_->member(who, view))
            return false;
        if (name == "mechanical")
            out = hands_->mechanical(who) ? 1 : 0;
        else if (name == "leader")
            out = view.leader ? 1 : 0;
        else if (name == "mates")
            out = static_cast<double>(squads_->members(view.squad).size()) - 1;
        else if (name == "calm_s")
        {
            const auto fought = fought_.find(view.squad);
            out = fought != fought_.end() ? host_->time() - fought->second : std::numeric_limits<double>::max();
        }
        else
        {
            once("medic.json asks for " + std::string(name) + ", which nobody knows");
            return false;
        }
        return true;
    }

    // Without the outfits everybody can do everything.
    bool can(Handle who, std::string_view ability) override
    {
        return !outfits_ || outfits_->can(who, ability);
    }

    bool clip(Handle who, const std::string& name, ClipLook& out) override
    {
        const std::map<std::string, ClipFacts>* const known = clips_of(who);
        if (!known)
            return false;
        const auto facts = known->find(lower(name));
        if (facts == known->end())
            return false;
        out.seconds = facts->second.seconds;
        out.loops = facts->second.loop;
        if (!(remains_ && remains_->is_body(who)))
            out.gives_way = hands_->sequence_seconds(who, name);
        out.travel = facts->second.movement;
        out.events_known = facts->second.readable;
        for (const ClipEvent& event : facts->second.events)
            out.events.push_back({event.name, event.options, event.at});
        return true;
    }

    bool place(const std::string& kind, Handle who, const Vec3& around, double within, PlaceLook& out) override
    {
        BodyFacts body;
        if (!world_ || !hands_->body(who, body))
            return false;
        Walker walker;
        walker.who = who;
        walker.position = body.origin;
        if (kind == kCover)
        {
            spatial::CoverQuery query;
            query.who = who;
            query.from = body.origin;
            query.centre = around;
            query.radius = static_cast<float>(within);
            if (knowledge_)
                query.threats = knowledge_->threats_of_member(who);
            const spatial::CoverAnswer found = world_->cover(walker, query, 1);
            if (found.best.empty())
                return false;
            out.position = found.best.front().spot.position;
            out.yaw = static_cast<double>(found.best.front().spot.yaw);
            out.has_yaw = true;
            return true;
        }
        if (!world_->clip_place_kind(kind))
        {
            once("world.json has no clip place " + kind);
            return false;
        }
        const std::vector<spatial::ClipPlace> found =
            world_->clip_places(walker, kind, around, static_cast<float>(within), {}, 1);
        if (found.empty())
            return false;
        out.position = found.front().position;
        out.yaw = static_cast<double>(found.front().yaw);
        out.has_yaw = true;
        return true;
    }

    std::vector<Vec3> way(Handle who, const Vec3& from, const Vec3& to) override
    {
        if (!world_)
            return {from, to};
        Walker walker;
        walker.who = who;
        walker.position = from;
        RouteWish wish;
        wish.caution = 0;
        wish.cover_stops = wish.ride = false;
        std::vector<Vec3> out;
        for (const spatial::Leg& leg : world_->route(walker, to, wish).legs)
            out.insert(out.end(), leg.points.begin(), leg.points.end());
        return out;
    }

    double travel_seconds(Handle who, const Vec3& to) override
    {
        BodyFacts body;
        if (!world_ || !hands_->body(who, body))
            return -1;
        Walker walker;
        walker.who = who;
        walker.position = body.origin;
        return static_cast<double>(world_->travel_seconds(walker, to));
    }

    bool clear(const Vec3& from, const Vec3& to) override
    {
        return !world_ || world_->walk_clear(from, to);
    }

    bool walk(Handle who, const Vec3& to, double seconds) override
    {
        if (!members_)
            return false;
        const MedicSettings& settings = core_->settings();
        MemberOrder order;
        order.by = "medic";
        order.kind = settings.walk;
        order.goal = to;
        order.has_goal = true;
        order.priority = static_cast<int>(settings.walk_priority);
        order.issued = host_->time();
        order.expires = order.issued + seconds;
        order.at_risk = settings.walk_at_risk;
        return members_->order(who, order);
    }

    void stop_walk(Handle who) override
    {
        if (members_)
            members_->cancel_order(who, "medic");
    }

    bool play(const std::vector<PartPlay>& parts, const Vec3& at, double yaw, std::string& error) override
    {
        // The service holds the death off for all parts of a call or for none.
        std::vector<ClipPart> living, held, inside;
        std::vector<const PartPlay*> dead;
        for (const PartPlay& part : parts)
            if (remains_ && remains_->is_body(part.who))
                dead.push_back(&part);
            else
                (part.begin > 0 && !part.placed ? inside : part.hold_death ? held : living)
                    .push_back({part.who, part.clip, part.stays ? 0 : part.begin + part.until, part.stays,
                                part.repeats, true, kAction, part.begin, part.blend});
        bool good = (living.empty() && held.empty() && inside.empty()) || playing_;
        if (!good)
            error = "the service clips is missing";
        good = good && (living.empty() || playing_->play_parts(living, at, yaw, false, error));
        good = good && (held.empty() || playing_->play_parts(held, at, yaw, true, error));
        // Around a place the game would also move him by all that the clip travels before that point.
        for (const ClipPart& part : inside)
            good = good && playing_->play_clip(part, nullptr, true, error);
        for (const PartPlay* const part : dead)
            if (good)
            {
                good = remains_->pose_body(part->who, part->clip, at, yaw, part->until);
                if (good)
                    facing_[part->who] = yaw;
                else
                    error = "the body cannot be put into " + part->clip;
            }
        if (!good)
            for (const PartPlay& part : parts)
                stop(part.who);
        return good;
    }

    bool begins(Handle who, const std::string& clip, Vec3& offset, double& turn) override
    {
        return playing_ && playing_->clip_begins(who, clip, offset, turn);
    }

    bool carries(Handle who, const std::string& clip, double seconds, Vec3& out) override
    {
        return playing_ && playing_->clip_carries(who, clip, seconds, out);
    }

    // A body stays as it lies.
    void stop(Handle who) override
    {
        if (who != kNoHandle && !(remains_ && remains_->is_body(who)))
            hands_->clear_clip(who, kAction);
    }

    void own(Handle who, double until) override
    {
        if (members_)
            members_->take_body(who, until);
    }

    bool drop_weapon(Handle who) override
    {
        std::string error;
        return hands_->drop_weapon(who, error);
    }

    bool set_downable(Handle who, bool on) override
    {
        return hands_->set_downable(who, on);
    }

    bool heal(Handle who, double health) override
    {
        BodyFacts body;
        const double missing = hands_->body(who, body) ? health * body.max_health - body.health : 0;
        return missing <= 0 || hands_->heal(who, missing);
    }

    bool get_up(Handle who, double health) override
    {
        return hands_->get_up(who, health);
    }

    void found(std::uint64_t body, Handle by) override
    {
        if (remains_)
            remains_->mark_found(body, by);
    }

    void remove_body(std::uint64_t body) override
    {
        if (remains_)
            remains_->remove(body);
    }

  private:
    // False without the hands: then nothing can be done with anybody.
    bool find_services()
    {
        hands_ = service_of<Actuation>(*host_, "actuation");
        squads_ = service_of<SquadService>(*host_, "squad");
        knowledge_ = service_of<Knowledge>(*host_, "knowledge");
        members_ = service_of<Members>(*host_, "member");
        outfits_ = service_of<Outfits>(*host_, "outfit");
        remains_ = service_of<Remains>(*host_, "remains");
        playing_ = service_of<ClipHands>(*host_, "clips");
        world_ = service_of<WorldApi>(*host_, "world");
        if (world_ && !world_->ready())
            world_ = nullptr;
        return hands_ != nullptr;
    }

    // Degrees between where he looks and there, on the ground: 0 ahead of him, 180 behind him.
    static double away_from(const Vec3& aim, const Vec3& there)
    {
        const double turn = std::atan2(static_cast<double>(there.y), static_cast<double>(there.x)) -
                            std::atan2(static_cast<double>(aim.y), static_cast<double>(aim.x));
        return std::abs(std::remainder(turn * kDegrees, 360.0));
    }

    static std::string lower(std::string name)
    {
        for (char& c : name)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return name;
    }

    // Read once for each model. Null when it cannot be read now.
    const std::map<std::string, ClipFacts>* clips_of(Handle who)
    {
        const std::string model = playing_ ? playing_->model_of(who) : std::string();
        if (model.empty())
            return nullptr;
        const auto known = clips_.find(model);
        if (known != clips_.end())
            return &known->second;
        std::vector<ClipFacts> facts;
        if (!playing_->clip_facts(who, facts))
            return nullptr;
        std::map<std::string, ClipFacts>& all = clips_[model];
        for (ClipFacts& each : facts)
        {
            std::string name = lower(each.name);
            all.insert_or_assign(std::move(name), std::move(each));
        }
        return &all;
    }

    void once(const std::string& line)
    {
        if (told_.insert(line).second)
            plugin::log("medic: %s", line.c_str());
    }

    Host* host_ = nullptr;
    std::uint32_t handle_ = 0;
    std::unique_ptr<MedicCore> core_;
    EngineClasses classes_;
    bool configured_ = false;
    std::set<Handle> seen_;            // every NPC that made a decision
    std::map<SquadId, double> fought_; // when a squad was in a fight the last time
    std::set<std::string> told_;
    std::map<Handle, double> facing_; // degrees, of everybody seen and of every body put somewhere
    std::map<std::string, std::map<std::string, ClipFacts>> clips_; // model: its clips by lower-case name
    Actuation* hands_ = nullptr;
    SquadService* squads_ = nullptr;
    Knowledge* knowledge_ = nullptr;
    Members* members_ = nullptr;
    Outfits* outfits_ = nullptr;
    Remains* remains_ = nullptr;
    ClipHands* playing_ = nullptr;
    WorldApi* world_ = nullptr;
};
} // namespace

Module* medic_module()
{
    static MedicModule module;
    return &module;
}
} // namespace npci
