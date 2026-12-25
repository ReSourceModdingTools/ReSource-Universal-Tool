// Glue of the ropes: who may, where he wants to be, and what the engine and the scripts do about it.
#include <algorithm>
#include <cmath>
#include <memory>
#include <numbers>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "../actuation/actuation_api.hpp"
#include "../core/module.hpp"
#include "../knowledge/knowledge_api.hpp"
#include "../knowledge/script_entries.hpp"
#include "../member/member_api.hpp"
#include "../outfit/outfit_api.hpp"
#include "../plugin.hpp"
#include "../script_bridge/script_bridge_api.hpp"
#include "../squad/squad_api.hpp"
#include "../world/world_api.hpp"
#include "ropes_core.hpp"

namespace npci
{
namespace
{
constexpr const char* kFile = "ropes.json";
constexpr const char* kAction = "ride"; // of "priorities" in actuation.json
constexpr const char* kMakeTask = "ropes.make";
constexpr const char* kOverTask = "ropes.over";
constexpr const char* kGoTo = "go_to"; // a kind of order of member.json

class RopesModule final : public Module, public RopeWorld
{
  public:
    bool load(Host& host) override
    {
        if (!host.entities() || !host.ticks())
        {
            plugin::warn("ropes: this game build gives no entity handles or no server tick");
            return false;
        }
        host_ = &host;
        core_ = std::make_unique<RopesCore>(host.kernel());
        register_entries(host.registry());
        return true;
    }

    void configure(Host& host) override
    {
        std::string text_in;
        bool changed = false;
        if (!host.data(kFile, text_in, changed) || !changed)
            return;
        RopeSettings next;
        Problems problems;
        const bool good = read_rope_settings(text_in, next, problems);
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
        next_look_ = 0;
        told_.clear();
    }

    void tick(Host& host, double now) override
    {
        if (!configured_ || (now < next_look_ && !core_->pressed()))
            return;
        next_look_ = now + core_->settings().look;
        script_ = service_of<ScriptBridge>(host, "script_bridge");
        squads_ = service_of<SquadService>(host, "squad");
        knowledge_ = service_of<Knowledge>(host, "knowledge");
        hands_ = service_of<Actuation>(host, "actuation");
        members_ = service_of<Members>(host, "member");
        outfits_ = service_of<Outfits>(host, "outfit");
        world_ = service_of<WorldApi>(host, "world");
        if (!squads_ || !knowledge_ || !hands_ || !members_ || !world_)
        {
            once("ropes: needs the modules squad, knowledge, actuation, member and world, so nobody uses ropes");
            return;
        }
        if (world_->ready())
            core_->tick(*this, look(), now);
    }

    // ---- RopeWorld ----

    bool ground(const Vec3& at, Vec3& out) override
    {
        spatial::Place place;
        if (!world_->ground(at, place))
            return false;
        out = place.position;
        return true;
    }

    bool free(const Vec3& from, const Vec3& to, Vec3* stop) override
    {
        Vec3 end;
        const bool clear = world_->level_clear(from, to, end);
        if (!clear && stop)
            *stop = end;
        return clear;
    }

    double walk(Handle who, const Vec3& from, const Vec3& to) override
    {
        Walker walker;
        walker.who = who;
        walker.position = from;
        return static_cast<double>(world_->travel_seconds(walker, to));
    }

    bool walk_open() const override
    {
        return world_->last_open();
    }

    double run_speed() const override
    {
        return static_cast<double>(world_->run_speed());
    }

    bool go(Handle who, const Vec3& at, double seconds) override
    {
        MemberOrder order;
        order.by = "ropes";
        order.kind = kGoTo;
        order.goal = at;
        order.has_goal = true;
        order.priority = static_cast<int>(core_->settings().priority);
        order.issued = host_->time();
        order.expires = order.issued + seconds;
        return members_->order(who, order);
    }

    void stop_going(Handle who) override
    {
        members_->cancel_order(who, "ropes");
    }

    void own(Handle who, double until) override
    {
        members_->take_body(who, until);
    }

    double clip_seconds(Handle who, const std::string& clip) const override
    {
        return hands_->has_sequence(who, clip) ? hands_->sequence_seconds(who, clip) : 0;
    }

    bool play(Handle who, const std::string& clip, const Vec3& facing) override
    {
        BodyFacts body;
        if (!hands_->body(who, body))
            return false;
        const double yaw = std::atan2(static_cast<double>(facing.y - body.origin.y),
                                      static_cast<double>(facing.x - body.origin.x)) *
                           180 / std::numbers::pi;
        return hands_->play_sequence(who, clip, &yaw, true, kAction);
    }

    void clear_clip(Handle who) override
    {
        hands_->clear_clip(who, kAction);
    }

    bool can_make() override
    {
        if (script_ && script_->ready() && script_->can_run(kMakeTask))
            return true;
        once("ropes: the loaded scripts have no function for ropes.make, so nobody uses ropes");
        return false;
    }

    Handle make(const RopeOrder& rope, const RopeWay& way) override
    {
        Event facts;
        facts.source = rope.who;
        facts.at(rope.on);
        const auto place = [&](const std::string& name, const Vec3& at) {
            facts.set(name + "_x", static_cast<double>(at.x));
            facts.set(name + "_y", static_cast<double>(at.y));
            facts.set(name + "_z", static_cast<double>(at.z));
        };
        place("top", rope.top);
        place("foot", rope.foot);
        place("off", rope.off);
        facts.set("model", std::string_view(way.model));
        facts.set("end_model", std::string_view(way.end_model));
        facts.set("sound", std::string_view(way.sound));
        facts.set("end_sound", std::string_view(way.end_sound));
        ScriptValue line;
        if (!script_ || !script_->ready() || script_->run(kMakeTask, facts, &line, nullptr) != ScriptStatus::done ||
            line.type != ScriptType::entity)
            return kNoHandle;
        return line.entity;
    }

    void unmake(Handle line) override
    {
        Event facts;
        facts.subject = line;
        facts.set("effect", std::string_view(core_->settings().breaks));
        if (script_ && script_->ready() && script_->can_run(kOverTask))
            script_->run(kOverTask, facts, nullptr, nullptr);
    }

    bool there(Handle line) const override
    {
        return host_->entity(line) != nullptr;
    }

    bool ride(Handle who, Handle line, RopeKind kind, const Vec3& on, const Vec3& off) override
    {
        RideRequest ride;
        ride.line = line;
        ride.on = on;
        ride.off = off;
        ride.rope = kind == RopeKind::rappel;
        std::string error;
        if (hands_->ride(who, ride, error))
            return true;
        once("ropes: " + error);
        return false;
    }

    bool riding(Handle who) const override
    {
        return hands_->riding(who);
    }

  private:
    std::vector<RopeSquad> look() const
    {
        const RopeSettings& settings = core_->settings();
        const auto able = [&](Handle who, const std::string& ability) {
            return outfits_ && !ability.empty() && outfits_->can(who, ability);
        };
        std::vector<RopeSquad> out;
        for (const SquadId id : squads_->squads())
        {
            RopeSquad squad;
            squad.id = id;
            const AlertState alert = knowledge_->alert_of_squad(id);
            squad.level = alert.level;
            // Where the enemy was perceived last, else what worries them.
            bool has_place = alert.has_cause;
            Vec3 place = alert.cause;
            double latest = -1;
            for (const Contact& contact : knowledge_->contacts_of_squad(id))
                if (const double known = contact.visible ? host_->time() : contact.perceived; known > latest)
                {
                    latest = known;
                    place = contact.position;
                    has_place = true;
                }
            for (const Handle who : squads_->members(id))
            {
                BodyFacts body;
                if (!hands_->body(who, body) || !body.alive)
                    continue;
                RopeMan man;
                man.who = who;
                man.at = body.origin;
                double until = 0, strength = 0;
                man.unable = hands_->downed(who)       ? "downed"
                             : hands_->stood_down(who) ? "stood_down"
                             : hands_->led(who)        ? "led"
                                                       : "";
                man.fit = man.unable.empty() && !knowledge_->disoriented(who, until, strength) && !body.scripted && !body.traversing && !hands_->riding(who);
                man.rappel = able(who, settings.rappel.ability);
                man.zipline = able(who, settings.zipline.ability);
                Order order;
                if (squads_->order_for(who, order) && order.has_position)
                {
                    man.goal = order.position;
                    man.has_goal = true;
                }
                else if (has_place && alert.level != AlertLevel::relaxed)
                {
                    man.goal = place;
                    man.has_goal = true;
                }
                squad.men.push_back(man);
            }
            if (!squad.men.empty())
                out.push_back(std::move(squad));
        }
        return out;
    }

    bool may(Handle who, RopeKind kind) const
    {
        const RopeSettings& settings = core_->settings();
        const auto* const outfits = service_of<Outfits>(*host_, "outfit");
        RopeMan man;
        man.who = who;
        man.rappel = outfits && !settings.rappel.ability.empty() && outfits->can(who, settings.rappel.ability);
        man.zipline = outfits && !settings.zipline.ability.empty() && outfits->can(who, settings.zipline.ability);
        return core_->allowed(man, kind);
    }

    void register_entries(Registry& registry)
    {
        using Kind = Value::Kind;
        using S = ScriptEntries;
        Problems problems;
        ScriptEntries add(registry, "ropes", &problems);
        const auto permission = [&](const char* name, const char* about, RopeKind kind) {
            add.property(
                name, about, Scope::soldier, Kind::boolean,
                [this, kind](std::uint64_t who, Value& out, std::string&) {
                    out = Value::flag(may(static_cast<Handle>(who), kind));
                    return true;
                },
                [this, kind](std::uint64_t who, const Value& in, std::string&) {
                    core_->allow(static_cast<Handle>(who), kind, in.boolean);
                    return true;
                });
        };
        permission("may_rappel", "Whether he comes down a rope where he cannot jump, above ropes.json",
                   RopeKind::rappel);
        permission("may_zipline", "Whether he shoots a zipline to places hard to reach, above ropes.json",
                   RopeKind::zipline);
        add.command("go", "Sends a soldier to a place by a rope or a zipline of his own if there is a way for one, "
                          "whether he may otherwise or not. The event ropes.none tells that there is none",
                    {S::needs("soldier", Kind::entity), S::needs("position", Kind::vector)}, Kind::none,
                    [this](const Value& args, Value&, std::string& error) {
                        const Value* const at = args.get("position");
                        const auto* const squads = service_of<SquadService>(*host_, "squad");
                        const Handle who = args.entity_or("soldier", kNoHandle);
                        if (!configured_ || !core_->settings().enabled || !at || at->kind != Kind::vector || !squads ||
                            squads->squad_of(who) == kNoSquad)
                        {
                            error = "needs a soldier with a squad and a position, and enabled in ropes.json";
                            return false;
                        }
                        core_->order(who, at->vector);
                        return true;
                    });
        add.query("count", "How many ropes and ziplines of soldiers hang or are on the way", {}, Kind::number,
                  [this](const Value&, Value& out, std::string&) {
                      out = Value::num(static_cast<double>(core_->count()));
                      return true;
                  });
        const Param soldier = S::needs("source", Kind::entity, "the soldier");
        const Param line = S::needs("subject", Kind::entity, "the line");
        const Param place = S::needs("position", Kind::vector);
        add.event("ropes.started", "He goes to where he fixes it", {soldier, place});
        add.event("ropes.rappel", "A rope hangs, the position is its lower end", {soldier, line, place});
        add.event("ropes.zipline", "He shot a zipline, the position is its far end", {soldier, line, place});
        add.event("ropes.landed", "He is off the line",
                  {soldier, line, place, S::needs("why", Kind::text, "arrived or fell")});
        add.event("ropes.dropped", "He gives the rope up before he is down",
                  {soldier, line, place,
                   S::needs("why", Kind::text,
                            "dead, downed, stood_down, led, disabled, cut, no_order, too_slow, busy, no_line, no_ride or "
                            "ride_too_long")});
        add.event("ropes.none", "Told to use a rope, he found no way for one",
                  {soldier, place,
                   S::needs("why", Kind::text,
                            "what kept the best of the ways he looked at from being one: near_by, no_ground, no_edge, "
                            "wall, no_room, too_deep, no_landing, too_long, too_short, no_way_to_rope, rope_too_far, "
                            "no_way_on, unfinished or no_order; or why he cannot: dead, downed, stood_down, led, "
                            "disabled or no_script")});
        add.event("ropes.gone", "The line is gone", {place, S::needs("why", Kind::text, "over or cut")});
        for (const std::string& problem : problems)
            plugin::warn("ropes: %s", problem.c_str());
    }

    void once(const std::string& line)
    {
        if (told_.insert(line).second)
            plugin::log("%s", line.c_str());
    }

    Host* host_ = nullptr;
    std::unique_ptr<RopesCore> core_;
    bool configured_ = false;
    double next_look_ = 0;
    ScriptBridge* script_ = nullptr;
    SquadService* squads_ = nullptr;
    Knowledge* knowledge_ = nullptr;
    Actuation* hands_ = nullptr;
    Members* members_ = nullptr;
    Outfits* outfits_ = nullptr;
    WorldApi* world_ = nullptr;
    std::set<std::string> told_;
};
} // namespace

Module* ropes_module()
{
    static RopesModule module;
    return &module;
}
} // namespace npci
