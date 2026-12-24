// Glue of the security module: it reads the squads for the reports and the calls for the alarm, listens for the sound
// sensors, and hands the rows of security.json and every alarm to the scripts, which own the props.
#include <algorithm>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "../actuation/actuation_api.hpp"
#include "../comms/comms_api.hpp"
#include "../core/module.hpp"
#include "../knowledge/knowledge_api.hpp"
#include "../knowledge/script_entries.hpp"
#include "../outfit/outfit_api.hpp"
#include "../plugin.hpp"
#include "../script_bridge/script_bridge_api.hpp"
#include "../senses/senses_api.hpp"
#include "../squad/squad_api.hpp"
#include "../world/world_api.hpp"
#include "security_core.hpp"

namespace npci
{
namespace
{
constexpr const char* kFile = "security.json";
// Rows of script-bridge.json.
constexpr const char* kRuleTask = "security.rule";
constexpr const char* kSirenTask = "security.siren";
constexpr const char* kHeardTask = "security.heard";
// What the scripts publish.
constexpr const char* kTrip = "security.trip";
constexpr const char* kHacked = "security.hacked";
constexpr const char* kMicrophone = "security.microphone";

class SecurityModule final : public Module, public SecurityWorld
{
  public:
    bool load(Host& host) override
    {
        if (!host.entities() || !host.ticks())
        {
            plugin::warn("security: this game build gives no entity handles or no server tick");
            return false;
        }
        host_ = &host;
        core_ = std::make_unique<SecurityCore>(host.kernel());
        register_entries(host.registry());
        return true;
    }

    void configure(Host& host) override
    {
        std::string text_in;
        bool changed = false;
        if (!host.data(kFile, text_in, changed) || !changed)
            return;
        SecuritySettings next;
        Problems problems;
        const bool good = read_security_settings(text_in, next, problems);
        for (const std::string& problem : problems)
            plugin::warn("%s: %s", kFile, problem.c_str());
        if (!good)
        {
            plugin::warn("%s cannot be used%s", kFile, configured_ ? ". The previous settings stay" : "");
            return;
        }
        core_->configure(std::move(next));
        configured_ = true;
        rules_told_ = false; // the scripts get the new rows, and name their sound sensors again
        microphones_.clear();
        told_.clear();
    }

    void level_start(Host&) override
    {
        core_->clear();
        microphones_.clear();
        next_look_ = 0;
        rules_told_ = false; // the scripts forget them with each level
        told_.clear();
    }

    void tick(Host& host, double now) override
    {
        if (!configured_ || !core_->settings().enabled)
            return;
        script_ = service_of<ScriptBridge>(host, "script_bridge");
        tell_rules();
        listen(host, now);
        if (now < next_look_)
            return;
        next_look_ = now + core_->settings().look;
        squads_ = service_of<SquadService>(host, "squad");
        knowledge_ = service_of<Knowledge>(host, "knowledge");
        hands_ = service_of<Actuation>(host, "actuation");
        comms_ = service_of<CommsApi>(host, "comms");
        outfits_ = service_of<Outfits>(host, "outfit");
        if (!squads_ || !knowledge_ || !hands_)
        {
            once("security: needs the modules squad, knowledge and actuation, so there are no reports and no alarms");
            return;
        }
        core_->tick(*this, look_at_squads(now), now);
    }

    void event(Host& host, const Event& said) override
    {
        const double now = host.time();
        if (said.kind == kTrip)
        {
            AlarmCall call;
            call.team = static_cast<int>(said.number("team"));
            call.against = static_cast<int>(said.number("against"));
            call.at = {static_cast<float>(said.number("x")), static_cast<float>(said.number("y")),
                       static_cast<float>(said.number("z"))};
            call.cause = said.position;
            call.radius = said.number("radius");
            call.seconds = said.number("seconds");
            call.error = {said.number("error_low"), said.number("error_high")};
            call.silent = said.number("siren", 1) == 0;
            call.by = said.source;
            if (call.radius > 0)
                core_->raise(call, now);
        }
        else if (said.kind == kHacked)
            core_->hacked(said.position, said.number("reach", -1), said.number("blocked", -1), said.source, now);
        else if (said.kind == kMicrophone)
        {
            if (said.number("on", 1) == 0)
                microphones_.erase(said.source);
            else
                microphones_[said.source] = {said.position, said.number("range"), said.number("keenness", 1), {}};
        }
        else if (said.kind == "alarm.raised" || said.kind == "alarm.over")
        {
            Event facts = said;
            facts.set("on", said.kind == "alarm.raised" ? 1 : 0);
            if (facts.text("why").empty())
                facts.set("why", std::string_view());
            if (!script(kSirenTask, facts))
                once("security: the loaded scripts have no function for security.siren, so alarms make no sound");
        }
    }

    Vec3 settle(const Vec3& place) override
    {
        const WorldApi* const world = service_of<WorldApi>(*host_, "world");
        spatial::Place on;
        return world && world->ready() && world->ground(place, on) ? on.position : place;
    }

    void tell(Handle who, const SecurityNews& news, const Vec3& where) override
    {
        knowledge_->note_stimulus(who, news.stimulus, where, news.strength);
    }

  private:
    struct Microphone
    {
        Vec3 at;
        double range = 0;
        double keenness = 1;
        std::vector<LiveNoise> known; // told already, and still going on
    };

    bool script(const char* task, const Event& facts)
    {
        return script_ && script_->ready() && script_->can_run(task) &&
               script_->run(task, facts, nullptr, nullptr) == ScriptStatus::done;
    }

    void tell_rules()
    {
        if (rules_told_ || !script_ || !script_->ready())
            return;
        const std::vector<std::string>& rows = core_->settings().script_rules;
        for (std::size_t i = 0; i < rows.size(); ++i)
        {
            Event facts;
            facts.kind = kRuleTask;
            facts.set("rule", rows[i]).set("index", static_cast<double>(i));
            facts.set("last", i + 1 == rows.size() ? 1 : 0);
            if (!script(kRuleTask, facts))
            {
                once("security: the loaded scripts have no function for security.rule, so sensors, cameras and "
                     "devices do nothing");
                return; // the whole list is told again
            }
        }
        rules_told_ = true;
    }

    // Noises last a fraction of a second, so this is done in every tick. Nothing is read without a sound sensor.
    void listen(Host& host, double now)
    {
        if (microphones_.empty())
            return;
        const Senses* const senses = service_of<Senses>(host, "senses");
        if (!senses)
            return;
        for (auto at = microphones_.begin(); at != microphones_.end();)
        {
            if (!host.entity(at->first))
            {
                at = microphones_.erase(at);
                continue;
            }
            Microphone& ear = at->second;
            std::erase_if(ear.known, [&](const LiveNoise& one) { return one.until <= now; });
            for (const LiveNoise& noise : senses->noises_at(ear.at, ear.keenness))
            {
                if (ear.range > 0 && static_cast<double>(distance(ear.at, noise.at)) > ear.range)
                    continue;
                if (std::any_of(ear.known.begin(), ear.known.end(), [&](const LiveNoise& one) {
                        return one.owner == noise.owner && one.until == noise.until &&
                               distance(one.at, noise.at) == 0;
                    }))
                    continue;
                ear.known.push_back(noise);
                Event facts;
                facts.kind = kHeardTask;
                facts.time = now;
                facts.source = at->first;
                facts.subject = noise.owner;
                facts.at(noise.at);
                script(kHeardTask, facts);
            }
            ++at;
        }
    }

    std::vector<SecuritySquad> look_at_squads(double now) const
    {
        const std::string& prefers = core_->settings().prefers;
        std::vector<SecuritySquad> out;
        for (const SquadId id : squads_->squads())
        {
            SecuritySquad squad;
            squad.id = id;
            squad.team = squads_->team_of(id);
            squad.level = knowledge_->alert_of_squad(id).level;
            squad.radio = !comms_ || comms_->radio_works(id);
            for (const Handle who : squads_->members(id))
            {
                BodyFacts body;
                if (!hands_->body(who, body) || !body.alive)
                    continue;
                double until = 0, strength = 0;
                SecurityMan man;
                man.who = who;
                man.at = body.origin;
                man.fit = !hands_->downed(who) && !hands_->stood_down(who) &&
                          !knowledge_->disoriented(who, until, strength);
                man.prefers = outfits_ && !prefers.empty() && outfits_->can(who, prefers);
                squad.men.push_back(man);
            }
            if (squad.men.empty())
                continue;
            double latest = -1;
            for (const Contact& contact : knowledge_->contacts_of_squad(id))
            {
                const double known = contact.visible ? now : contact.perceived;
                if (known <= latest)
                    continue;
                latest = known;
                squad.enemy = contact.who;
                squad.enemy_at = contact.position;
                squad.enemy_age = std::max(0.0, now - known);
            }
            out.push_back(std::move(squad));
        }
        return out;
    }

    void register_entries(Registry& registry)
    {
        using Kind = Value::Kind;
        using S = ScriptEntries;
        Problems problems;
        ScriptEntries add(registry, "security", &problems);
        add.command("alarm", "Sets off an alarm. 0: alarms there were hacked a while ago",
                    {S::needs("position", Kind::vector, "it is heard round here"),
                     S::takes("cause", Kind::vector, "where the soldiers go, else the same place"),
                     S::takes("team", Kind::number, "whose soldiers come, 0: all who are not of the team against"),
                     S::takes("against", Kind::number), S::takes("radius", Kind::number),
                     S::takes("seconds", Kind::number)},
                    Kind::number, [this](const Value& args, Value& out, std::string& error) {
                        AlarmCall call;
                        if (!vector_of(args, "position", call.at))
                        {
                            error = "needs a position";
                            return false;
                        }
                        if (!vector_of(args, "cause", call.cause))
                            call.cause = call.at;
                        call.team = static_cast<int>(args.number_or("team", 0));
                        call.against = static_cast<int>(args.number_or("against", 0));
                        call.radius = args.number_or("radius", core_->settings().alarm.radius);
                        call.seconds = args.number_or("seconds", 0);
                        out = Value::num(static_cast<double>(core_->raise(call, host_->time())));
                        return true;
                    });
        add.command("stop_alarms", "Ends the alarms that are heard at a place and keeps new ones away. How many ended",
                    {S::needs("position", Kind::vector), S::takes("reach", Kind::number, "units, else security.json"),
                     S::takes("blocked", Kind::number, "seconds without a new one, else security.json")},
                    Kind::number, [this](const Value& args, Value& out, std::string& error) {
                        Vec3 at;
                        if (!vector_of(args, "position", at))
                        {
                            error = "needs a position";
                            return false;
                        }
                        out = Value::num(core_->hacked(at, args.number_or("reach", -1), args.number_or("blocked", -1),
                                                       kNoHandle, host_->time()));
                        return true;
                    });
        add.query("alarms", "How many alarms blare now", {}, Kind::number,
                  [this](const Value&, Value& out, std::string&) {
                      out = Value::num(static_cast<double>(core_->alarms().size()));
                      return true;
                  });
        const Param place = S::needs("position", Kind::vector);
        const Param soldier = S::needs("source", Kind::entity, "the soldier");
        add.event("alarm.report", "A soldier tells other squads over the radio roughly where an enemy is", {soldier, place});
        add.event("alarm.call_started", "A soldier calls for the alarm. Stopping him stops it", {soldier, place});
        add.event("alarm.call_cut", "He did not get through",
                  {soldier, place, S::needs("why", Kind::text, "caller, or no_signal when the radio is dead")});
        add.event("alarm.raised", "An alarm blares round the position",
                  {place, S::needs("id", Kind::number), S::needs("team", Kind::number),
                   S::needs("radius", Kind::number), S::needs("seconds", Kind::number)});
        add.event("alarm.over", "It ended",
                  {place, S::needs("id", Kind::number), S::needs("radius", Kind::number),
                   S::needs("why", Kind::text, "time or hacked")});
        add.event(kTrip, "A sensor caught somebody. The position is where he is, x y z is the sensor",
                  {S::needs("source", Kind::entity, "the sensor"), S::takes("subject", Kind::entity, "whom"), place,
                   S::needs("radius", Kind::number, "units the alarm carries, 0: no alarm"),
                   S::takes("siren", Kind::number, "0: soldiers are told, nothing blares")});
        add.event(kHacked, "Somebody hacked the alarms near the position", {place});
        add.event(kMicrophone, "A sound sensor listens at the position, or stops with on 0",
                  {S::needs("source", Kind::entity, "the sensor"), place});
        for (const std::string& problem : problems)
            plugin::warn("security: %s", problem.c_str());
    }

    static bool vector_of(const Value& args, const char* name, Vec3& out)
    {
        const Value* const found = args.get(name);
        if (!found || found->kind != Value::Kind::vector)
            return false;
        out = found->vector;
        return true;
    }

    void once(const std::string& line)
    {
        if (told_.insert(line).second)
            plugin::log("%s", line.c_str());
    }

    Host* host_ = nullptr;
    std::unique_ptr<SecurityCore> core_;
    bool configured_ = false;
    bool rules_told_ = false;
    double next_look_ = 0;
    std::map<Handle, Microphone> microphones_;
    SquadService* squads_ = nullptr;
    Knowledge* knowledge_ = nullptr;
    Actuation* hands_ = nullptr;
    CommsApi* comms_ = nullptr;
    Outfits* outfits_ = nullptr;
    ScriptBridge* script_ = nullptr;
    std::set<std::string> told_;
};
} // namespace

Module* security_module()
{
    static SecurityModule module;
    return &module;
}
} // namespace npci
