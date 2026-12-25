// Glue of the guard posts and patrol paths: it reads them from the map through the script bridge, says who is calm and
// free, and lets the actuation walk and turn them.
#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "../core/module.hpp"
#include "../knowledge/knowledge_api.hpp"
#include "../knowledge/script_entries.hpp"
#include "../plugin.hpp"
#include "../script_bridge/script_bridge_api.hpp"
#include "../squad/squad_api.hpp"
#include "../world/world_api.hpp"
#include "duty_api.hpp"
#include "duty_core.hpp"

namespace npci
{
namespace
{
constexpr const char* kFile = "duty.json";
constexpr const char* kTask = "duty.read";
constexpr const char* kPlaced = "duty.placed"; // the row of script-bridge.json gives the same name
constexpr double kDegrees = 57.295779513082321;
constexpr double kAhead = 4096; // so far that a step beside the post does not turn him

class DutyModule final : public Module, public DutyWorld, public Duties
{
  public:
    bool load(Host& host) override
    {
        if (!host.entities() || !host.ticks())
        {
            plugin::warn("duty: this game build gives no entity handles or no server tick");
            return false;
        }
        host_ = &host;
        host.provide("duty", static_cast<Duties*>(this));
        register_entries(host.registry());
        return true;
    }

    void configure(Host& host) override
    {
        std::string text_in;
        bool changed = false;
        if (!host.data(kFile, text_in, changed) || !changed)
            return;
        DutySettings next;
        Problems problems;
        const bool good = read_duty_settings(text_in, next, problems);
        for (const std::string& problem : problems)
            plugin::warn("%s: %s", kFile, problem.c_str());
        if (!good)
        {
            plugin::warn("%s cannot be used%s", kFile, configured_ ? ". The previous settings stay" : "");
            return;
        }
        core_.configure(std::move(next));
        configured_ = true;
        read_ = false;
        keys_.clear();
        told_.clear();
    }

    void level_start(Host&) override
    {
        core_.clear();
        keys_.clear();
        posts_.clear();
        points_.clear();
        told_.clear();
        next_look_ = read_at_ = 0;
        read_ = false;
    }

    void event(Host&, const Event& said) override
    {
        if (said.kind == "script.key")
            keys_.erase(said.subject);
        if (said.kind != kPlaced || !configured_)
            return;
        const DutySettings& set = core_.settings();
        if (!said.has_position)
        {
            // The last one: all of them are here.
            if (static_cast<std::size_t>(said.number("count")) != posts_.size() + points_.size())
                plugin::warn("duty: the map has %d posts and points, %d arrived", static_cast<int>(said.number("count")),
                             static_cast<int>(posts_.size() + points_.size()));
            services();
            core_.placed(*this, std::exchange(posts_, {}), std::exchange(points_, {}));
            plugin::log("duty: %d guard posts and %d patrol paths", static_cast<int>(core_.posts()),
                        static_cast<int>(core_.ways()));
            return;
        }
        DutyNode node;
        node.name = std::string(said.text(set.name_key));
        node.next = std::string(said.text(set.next_key));
        node.owner = std::string(said.text(set.owner_key));
        node.at = said.position;
        node.yaw = said.number("yaw");
        const std::string placed_as(said.text("class"));
        const auto one_of = [&](const std::vector<std::string>& classes) {
            return std::find(classes.begin(), classes.end(), placed_as) != classes.end();
        };
        if (one_of(set.posts.classes))
            posts_.push_back(std::move(node));
        else if (one_of(set.points.classes))
            points_.push_back(std::move(node));
    }

    void tick(Host&, double now) override
    {
        if (!configured_ || now < next_look_)
            return;
        next_look_ = now + core_.settings().look;
        if (!services())
        {
            once("services", "duty: no squad, knowledge or actuation, so nobody takes a post or a path");
            return;
        }
        if (core_.settings().enabled && (!read_ || (core_.settings().read_again > 0 && now >= read_at_)))
            read_map(now);
        core_.tick(*this, look(), now);
    }

    bool holds(Handle who) const override
    {
        return configured_ && core_.settings().enabled && core_.holds(who);
    }

    double travel(const DutyMan& man, const Vec3& to) override
    {
        // Without the map's ways the engine finds out when he goes.
        if (!ground_ || !ground_->ready())
            return 0;
        Walker walker;
        walker.who = man.who;
        walker.position = man.at;
        return ground_->travel_seconds(walker, to);
    }

    bool go(Handle who, const Vec3& to, double arrive) override
    {
        LegRequest leg;
        leg.point = to;
        leg.arrive_radius = static_cast<float>(arrive);
        return hands_->move_to(who, leg);
    }

    void stop(Handle who) override
    {
        if (hands_)
            hands_->stop_leg(who);
    }

    LegState leg(Handle who) const override
    {
        return hands_->leg(who);
    }

    void face(Handle who, const Vec3& post, double yaw, double seconds) override
    {
        BodyFacts body;
        if (!hands_->body(who, body))
            return;
        Vec3 at = post + Vec3{static_cast<float>(std::cos(yaw / kDegrees) * kAhead),
                              static_cast<float>(std::sin(yaw / kDegrees) * kAhead), 0};
        at.z += body.eye.z - body.origin.z;
        hands_->look_at(who, &at, seconds, true);
    }

    void guard(Handle who, bool on) override
    {
        if (hands_)
            hands_->guard_post(who, on);
    }

  private:
    struct Keys
    {
        std::vector<std::string> names, squads, engine_ways;
    };

    bool services()
    {
        squads_ = service_of<SquadService>(*host_, "squad");
        knowledge_ = service_of<Knowledge>(*host_, "knowledge");
        hands_ = service_of<Actuation>(*host_, "actuation");
        ground_ = service_of<WorldApi>(*host_, "world");
        script_ = service_of<ScriptBridge>(*host_, "script_bridge");
        return squads_ && knowledge_ && hands_;
    }

    static std::string joined(const std::vector<std::string>& one, const std::vector<std::string>& other)
    {
        std::string out;
        for (const auto* const list : {&one, &other})
            for (const std::string& word : *list)
                out += (out.empty() ? "" : " ") + word;
        return out;
    }

    // What it finds comes back as events in the next tick.
    void read_map(double now)
    {
        if (!script_ || !script_->ready())
            return;
        read_ = true;
        read_at_ = now + core_.settings().read_again;
        if (!script_->can_run(kTask))
        {
            once(kTask, "duty: the loaded scripts have nothing for duty.read, so posts and paths of the map are unknown");
            return;
        }
        const DutySettings& set = core_.settings();
        posts_.clear();
        points_.clear();
        keys_.clear();
        Event facts;
        facts.kind = kTask;
        facts.set("classes", joined(set.posts.classes, set.points.classes));
        facts.set("found_as", joined(set.posts.found_as, set.points.found_as));
        facts.set("keys", joined({set.name_key, set.next_key}, {set.owner_key}));
        if (script_->run(kTask, facts, nullptr, nullptr) != ScriptStatus::done)
            once("failed", "duty: the script could not read the posts and paths of the map");
    }

    const Keys& keys_of(Handle who)
    {
        const auto known = keys_.find(who);
        if (known != keys_.end())
            return known->second;
        Keys& his = keys_[who];
        const DutySettings& set = core_.settings();
        const std::pair<const std::vector<std::string>*, std::vector<std::string>*> lists[] = {
            {&set.soldier_names, &his.names}, {&set.squad_names, &his.squads}, {&set.engine_ways, &his.engine_ways}};
        std::string value;
        if (script_)
            for (const auto& [names, values] : lists)
                for (const std::string& name : *names)
                    if (script_->key(who, name, value) && !value.empty())
                        values->push_back(value);
        return his;
    }

    std::vector<DutyMan> look()
    {
        std::vector<DutyMan> men;
        if (core_.posts() + core_.ways() == 0)
            return men;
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
                const Keys& keys = keys_of(who);
                DutyMan man;
                man.who = who;
                man.squad = squad;
                man.at = body.origin;
                man.yaw = std::atan2(static_cast<double>(body.aim.y), static_cast<double>(body.aim.x)) * kDegrees;
                man.calm = quiet && body.enemy == kNoHandle &&
                           knowledge_->alert_of_member(who).level == AlertLevel::relaxed;
                man.free = !body.traversing && !hands_->stood_down(who) && !hands_->led(who) && !hands_->riding(who);
                man.moving = body.moving;
                man.scripted = body.scripted;
                man.armed = !hands_->unarmed(who);
                man.names = keys.names;
                man.squads = keys.squads;
                man.engine_ways = keys.engine_ways;
                men.push_back(std::move(man));
            }
        }
        return men;
    }

    void register_entries(Registry& registry)
    {
        using Kind = Value::Kind;
        using S = ScriptEntries;
        Problems problems;
        ScriptEntries add(registry, "duty", &problems);
        add.command("add_post", "A guard post. Its number",
                    {S::needs("position", Kind::vector), S::takes("yaw", Kind::number, "where he looks"),
                     S::takes("owner", Kind::text, "name of a soldier or of a squad, else anyone")},
                    Kind::number, [this](const Value& args, Value& out, std::string& error) {
                        DutyPost post;
                        if (!vector_of(args, "position", post.at))
                        {
                            error = "needs a position";
                            return false;
                        }
                        post.yaw = args.number_or("yaw", 0);
                        post.owner = std::string(args.text_or("owner", ""));
                        out = Value::num(core_.add_post(std::move(post)));
                        return true;
                    });
        add.command("add_path", "A patrol path. Its number",
                    {S::needs("points", Kind::list, "places, in the order they are walked"),
                     S::takes("closed", Kind::boolean, "from the last one straight to the first one, else back again"),
                     S::takes("owner", Kind::text, "name of a soldier or of a squad, else anyone")},
                    Kind::number, [this](const Value& args, Value& out, std::string& error) {
                        DutyWay way;
                        if (const Value* const points = args.get("points"); points && points->kind == Kind::list)
                            for (const Value& point : points->list)
                                if (point.kind == Kind::vector)
                                    way.points.push_back(point.vector);
                        if (way.points.empty())
                        {
                            error = "needs points";
                            return false;
                        }
                        if (args.flag_or("closed", false) && way.points.size() > 1)
                            way.loop = 0;
                        way.owner = std::string(args.text_or("owner", ""));
                        out = Value::num(core_.add_way(std::move(way)));
                        return true;
                    });
        add.command("remove", "Takes a post or path away, whoever has it is free", {S::needs("id", Kind::number)},
                    Kind::boolean, [this](const Value& args, Value& out, std::string&) {
                        services();
                        out = Value::flag(core_.remove(*this, static_cast<int>(args.number_or("id", 0))));
                        return true;
                    });
        add.command("read", "Reads the posts, paths and names of the map again, after a script added or changed some", {},
                    Kind::boolean, [this](const Value&, Value& out, std::string&) {
                        // At the next look: a script that asks is still running now.
                        read_ = false;
                        out = Value::flag(configured_);
                        return true;
                    });
        add.query("of", "The number of the post or path a soldier has, 0: none", {S::needs("who", Kind::entity)},
                  Kind::number, [this](const Value& args, Value& out, std::string&) {
                      out = Value::num(core_.duty_of(args.entity_or("who", kNoHandle)));
                      return true;
                  });
        add.query("men", "Who has a post or path", {S::needs("id", Kind::number)}, Kind::list,
                  [this](const Value& args, Value& out, std::string&) {
                      out = Value::array();
                      for (const Handle who : core_.men_of(static_cast<int>(args.number_or("id", 0))))
                          out.add(Value::ent(who));
                      return true;
                  });
        for (const std::string& problem : problems)
            plugin::warn("duty: %s", problem.c_str());
    }

    void once(const std::string& key, const std::string& line)
    {
        if (told_.insert(key).second)
            plugin::log("%s", line.c_str());
    }

    Host* host_ = nullptr;
    DutyCore core_;
    bool configured_ = false, read_ = false;
    double next_look_ = 0, read_at_ = 0;
    std::map<Handle, Keys> keys_;
    std::vector<DutyNode> posts_, points_; // told so far
    SquadService* squads_ = nullptr;
    Knowledge* knowledge_ = nullptr;
    Actuation* hands_ = nullptr;
    WorldApi* ground_ = nullptr;
    ScriptBridge* script_ = nullptr;
    std::set<std::string> told_;
};
} // namespace

Module* duty_module()
{
    static DutyModule module;
    return &module;
}
} // namespace npci
