// Glue of the security module: it reads the squads for the reports and the calls for the alarm, listens for the sound
// sensors, and hands the rows of security.json and every alarm to the scripts, which own the props.
#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <numbers>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "../actuation/actuation_api.hpp"
#include "../comms/comms_api.hpp"
#include "../core/module.hpp"
#include "../knowledge/knowledge_api.hpp"
#include "../knowledge/script_entries.hpp"
#include "../member/member_api.hpp"
#include "../ordnance/ordnance_api.hpp"
#include "../outfit/outfit_api.hpp"
#include "../plugin.hpp"
#include "../script_bridge/script_bridge_api.hpp"
#include "../senses/senses_api.hpp"
#include "../squad/squad_api.hpp"
#include "../world/world_api.hpp"
#include "breach_core.hpp"
#include "passage_core.hpp"
#include "repair_core.hpp"
#include "security_core.hpp"

namespace npci
{
namespace
{
constexpr const char* kFile = "security.json";
constexpr const char* kAction = "breach"; // of "priorities" in actuation.json
constexpr const char* kBreachFile = "breach.json";
// Rows of script-bridge.json.
constexpr const char* kRuleTask = "security.rule";
constexpr const char* kSirenTask = "security.siren";
constexpr const char* kHeardTask = "security.heard";
constexpr const char* kRepairedTask = "security.repaired";
constexpr const char* kSayTask = "security.say";
constexpr const char* kClosedTask = "breach.closed";
constexpr const char* kLockedTask = "breach.locked";
constexpr const char* kTryTask = "breach.try";
constexpr const char* kPrepareTask = "breach.prepare";
constexpr const char* kOpenTask = "breach.open";
constexpr const char* kOverTask = "breach.over";
// A kind of order of member.json.
constexpr const char* kGoTo = "go_to";
// What the scripts publish.
constexpr const char* kTrip = "security.trip";
constexpr const char* kHacked = "security.hacked";
constexpr const char* kRestored = "security.restored";
constexpr const char* kBroken = "security.broken";
constexpr const char* kMicrophone = "security.microphone";

class SecurityModule final : public Module,
                             public SecurityWorld,
                             public RepairWorld,
                             public BreachWorld,
                             public PassageWorld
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
        repairs_ = std::make_unique<RepairCore>(host.kernel());
        breach_ = std::make_unique<BreachCore>(host.kernel());
        passage_ = std::make_unique<PassageCore>(host.kernel());
        register_entries(host.registry());
        return true;
    }

    void configure(Host& host) override
    {
        configure_security(host);
        configure_breach(host);
    }

    void configure_breach(Host& host)
    {
        std::string text_in;
        bool changed = false;
        if (!host.data(kBreachFile, text_in, changed) || !changed)
            return;
        BreachSettings breach;
        PassageSettings passage;
        Problems problems;
        const bool good =
            read_breach_settings(text_in, breach, problems) && read_passage_settings(text_in, passage, problems);
        for (const std::string& problem : problems)
            plugin::warn("%s: %s", kBreachFile, problem.c_str());
        if (!good)
        {
            plugin::warn("%s cannot be used", kBreachFile);
            return;
        }
        breach_->configure(std::move(breach));
        passage_->configure(std::move(passage));
    }

    void configure_security(Host& host)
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
        repairs_->configure(next.repair);
        core_->configure(std::move(next));
        configured_ = true;
        rules_told_ = false; // the scripts get the new rows, and name their sound sensors again
        microphones_.clear();
        told_.clear();
    }

    void level_start(Host&) override
    {
        core_->clear();
        repairs_->clear();
        breach_->clear(*this);
        passage_->clear();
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
        const std::vector<SecuritySquad> squads = look_at_squads(now);
        core_->tick(*this, squads, now);
        members_ = service_of<Members>(host, "member");
        world_ = service_of<WorldApi>(host, "world");
        ordnance_ = service_of<Ordnance>(host, "ordnance");
        if (!members_)
        {
            once("security: the module member is missing, so nobody mends hacked equipment or breaches a door");
            return;
        }
        repairs_->tick(*this, squads, now);
        if (!world_ || !world_->ready())
            return;
        if (script_ && script_->ready() && script_->can_run(kClosedTask) && script_->can_run(kOpenTask))
            breach_->tick(*this, squads, now);
        else
            once("security: the loaded scripts have no functions for breach.closed and breach.open, so nobody breaches "
                 "a door");
        std::vector<SquadId> busy;
        for (const SecuritySquad& squad : squads)
            if (BreachCore::Phase phase{}; breach_->phase_of(squad.id, phase))
                busy.push_back(squad.id);
        passage_->tick(*this, squads, busy, now);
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
        else if (said.kind == kRestored)
            core_->restored(said.position);
        else if (said.kind == kBroken)
        {
            if (said.number("on", 1) == 0)
                repairs_->forget(*this, said.source);
            else
            {
                // Below 0: as long as alarms stay away from a hacked console.
                const double seconds = said.number("for") < 0 ? core_->settings().alarm.blocked : said.number("for");
                repairs_->broken({said.source, said.position, static_cast<int>(said.number("against")),
                                  seconds > 0 ? now + seconds : 0});
            }
        }
        else if (said.kind == kMicrophone)
        {
            if (said.number("on", 1) == 0)
                microphones_.erase(said.source);
            else
                microphones_[said.source] = {said.position, said.number("range"), said.number("keenness", 1), {}};
        }
        else if (said.kind == "ordnance.burst")
            breach_->burst(said.source, said.number("seconds"), now);
        else if (said.kind == "ordnance.held_back")
            breach_->held_back(said.source);
        else if (said.kind == "breach.stopped" || said.kind == "breach.done")
            script(kOverTask, said);
        else if (said.kind == "repair.noticed")
            say(said.source, "breach", said.position);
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

    bool sees(Handle who, const Vec3& at) override
    {
        BodyFacts body;
        if (!hands_->body(who, body))
            return false;
        // The thing itself, or what it hangs on, ends the line: its near side is looked for.
        const Vec3 way = body.eye - at;
        const Vec3 this_side = at + normalized(way) * std::min(static_cast<float>(core_->settings().repair.reach),
                                                          distance(body.eye, at));
        return !world_ || world_->sees(body.eye, this_side);
    }

    bool go(Handle who, const Vec3& at, double seconds) override
    {
        MemberOrder order;
        order.by = "security";
        order.kind = kGoTo;
        order.goal = settle(at);
        order.has_goal = true;
        order.priority = static_cast<int>(core_->settings().repair.priority);
        order.issued = host_->time();
        order.expires = order.issued + seconds;
        return members_ && members_->order(who, order);
    }

    void stop_going(Handle who) override
    {
        if (members_)
            members_->cancel_order(who, "security");
    }

    void own(Handle who, double until) override
    {
        if (members_)
            members_->take_body(who, until);
    }

    double clip_seconds(Handle who, const std::string& clip) const override
    {
        return hands_ ? hands_->sequence_seconds(who, clip) : 0;
    }

    bool play(Handle who, const std::string& clip, const Vec3& facing) override
    {
        BodyFacts body;
        if (!hands_ || !hands_->body(who, body))
            return false;
        if (!hands_->soldiers_clips(who, clip))
            return false;
        const double yaw = std::atan2(static_cast<double>(facing.y - body.origin.y),
                                      static_cast<double>(facing.x - body.origin.x)) *
                           180 / std::numbers::pi;
        return hands_->play_sequence(who, clip, &yaw, true, kAction);
    }

    void clear_clip(Handle who) override
    {
        if (hands_)
            hands_->clear_clip(who, kAction);
    }

    bool shut(Handle door, const Vec3& at, const Vec3& inward) override
    {
        Event facts;
        facts.source = door;
        facts.at(at);
        return ask(kClosedTask, towards(facts, inward));
    }

    bool locked(Handle door) override
    {
        Event facts;
        facts.source = door;
        return ask(kLockedTask, facts);
    }

    std::vector<spatial::Threshold> passages(const Vec3& at, double radius) override
    {
        return world_ ? world_->thresholds(at, static_cast<float>(radius)) : std::vector<spatial::Threshold>{};
    }

    spatial::ClearingPlan plan(const Vec3& from, const Vec3& through, std::size_t people) override
    {
        return world_ ? world_->clearing(from, through, people) : spatial::ClearingPlan{};
    }

    bool can(Handle who, const std::string& ability) const override
    {
        return outfits_ && outfits_->can(who, ability);
    }

    bool in_view(Handle who, const Vec3& at, double cone) override
    {
        BodyFacts body;
        if (!hands_->body(who, body) || length(body.aim) <= 0)
            return false;
        const Vec3 way = normalized(at - body.eye), aim = normalized(body.aim);
        const double dot = static_cast<double>(way.x * aim.x + way.y * aim.y + way.z * aim.z);
        return dot >= std::cos(cone * std::numbers::pi / 180) && world_ && world_->sees(body.eye, at);
    }

    bool send(Handle who, const std::string& kind, const Vec3& at, double seconds, double priority) override
    {
        MemberOrder order;
        order.by = "security";
        order.kind = kind;
        order.goal = settle(at);
        order.has_goal = true;
        order.priority = static_cast<int>(priority);
        order.issued = host_->time();
        order.expires = order.issued + seconds;
        return members_ && members_->order(who, order);
    }

    bool stay(Handle who, const std::string& kind, double seconds, double priority) override
    {
        MemberOrder order;
        order.by = "security";
        order.kind = kind;
        order.priority = static_cast<int>(priority);
        order.issued = host_->time();
        order.expires = order.issued + seconds;
        return members_ && members_->order(who, order);
    }

    void look(Handle who, const Vec3& at, double seconds, bool turn) override
    {
        if (hands_)
            hands_->look_at(who, &at, seconds, turn);
    }

    void try_door(Handle who, Handle door, const std::string& row) override
    {
        script(kTryTask, work_on(who, door, row));
    }

    void prepare(Handle who, Handle door, const std::string& row, double seconds, const Vec3& inward) override
    {
        Event facts = work_on(who, door, row);
        facts.set("seconds", seconds);
        script(kPrepareTask, towards(facts, inward));
    }

    void open(Handle who, Handle door, const std::string& row, const Vec3& at, const Vec3& inward) override
    {
        Event facts = work_on(who, door, row);
        facts.at(at);
        script(kOpenTask, towards(facts, inward));
    }

    bool can_throw(Handle who, const std::string& purpose, const Vec3& at) override
    {
        std::string kind;
        return ordnance_ && ordnance_->can({who, purpose, at, kNoHandle}, kind);
    }

    bool may_throw(Handle who, const std::string& purpose) override
    {
        std::string why;
        return ordnance_ && ordnance_->ready(who, purpose, why);
    }

    bool throwing(Handle who) override
    {
        double burst = 0;
        return ordnance_ && ordnance_->throwing(who, burst);
    }

    bool throw_in(Handle who, const std::string& purpose, const Vec3& at) override
    {
        std::string error;
        return ordnance_ && ordnance_->use({who, purpose, at, kNoHandle}, error);
    }

    void say(Handle who, const std::string& occasion, const Vec3& at) override
    {
        Event facts;
        facts.source = who;
        facts.at(at);
        facts.set("occasion", std::string_view(occasion));
        facts.set("radio", squads_ && comms_ && !comms_->radio_works(squads_->squad_of(who)) ? 0 : 1);
        if (!script(kSayTask, facts))
            once("security: the loaded scripts have no function for security.say, so nobody speaks of a breach");
    }

    void mended(Handle prop, Handle by) override
    {
        Event facts;
        facts.kind = kRepairedTask;
        facts.time = host_->time();
        facts.source = prop;
        facts.subject = by;
        if (!script(kRepairedTask, facts))
            once("security: the loaded scripts have no function for security.repaired, so what is mended stays off");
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

    // What a function answers. No answer counts as no.
    bool ask(const char* task, const Event& facts)
    {
        ScriptValue answer;
        return script_ && script_->ready() && script_->run(task, facts, &answer, nullptr) == ScriptStatus::done &&
               answer.type == ScriptType::boolean && answer.number != 0;
    }

    static Event work_on(Handle who, Handle door, const std::string& row)
    {
        Event facts;
        facts.source = who;
        facts.subject = door;
        facts.set("row", std::string_view(row));
        return facts;
    }

    static Event towards(Event facts, const Vec3& inward)
    {
        facts.set("inward_x", static_cast<double>(inward.x)).set("inward_y", static_cast<double>(inward.y));
        facts.set("inward_z", static_cast<double>(inward.z));
        return facts;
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
        const std::string& mends = core_->settings().repair.prefers;
        std::vector<SecuritySquad> out;
        for (const SquadId id : squads_->squads())
        {
            SecuritySquad squad;
            squad.id = id;
            squad.team = squads_->team_of(id);
            const AlertState alert = knowledge_->alert_of_squad(id);
            squad.level = alert.level;
            squad.cause = alert.cause;
            squad.has_cause = alert.has_cause;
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
                man.velocity = body.velocity;
                man.fit = !hands_->downed(who) && !hands_->stood_down(who) && !hands_->led(who) &&
                          !knowledge_->disoriented(who, until, strength);
                man.prefers = outfits_ && !prefers.empty() && outfits_->can(who, prefers);
                man.mends = outfits_ && !mends.empty() && outfits_->can(who, mends);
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
        add.query("broken", "How many hacked things soldiers can still mend", {}, Kind::number,
                  [this](const Value&, Value& out, std::string&) {
                      out = Value::num(static_cast<double>(repairs_->count()));
                      return true;
                  });
        add.command("repair", "Sends a soldier to mend a hacked thing now",
                    {S::needs("soldier", Kind::entity), S::needs("thing", Kind::entity)}, Kind::none,
                    [this](const Value& args, Value&, std::string& error) {
                        if (hands_ && members_ &&
                            repairs_->order(*this, args.entity_or("thing", kNoHandle),
                                            args.entity_or("soldier", kNoHandle), host_->time()))
                            return true;
                        error = "the thing is not hacked, or he is busy or cannot get there";
                        return false;
                    });
        add.command("breach", "The soldier's squad goes in through a doorway as a team now, whatever the chances say",
                    {S::needs("soldier", Kind::entity), S::takes("door", Kind::entity),
                     S::takes("position", Kind::vector, "beyond the doorway, or where the door is")},
                    Kind::none, [this](const Value& args, Value&, std::string& error) {
                        const Handle who = args.entity_or("soldier", kNoHandle);
                        const Handle door = args.entity_or("door", kNoHandle);
                        Vec3 at;
                        if (!vector_of(args, "position", at) && !behind_door(who, door, at))
                        {
                            error = "needs a door near the soldier, or a position";
                            return false;
                        }
                        breach_->order(who, door, at);
                        return true;
                    });
        add.query("breaches", "How many squads are at a doorway", {}, Kind::number,
                  [this](const Value&, Value& out, std::string&) {
                      out = Value::num(static_cast<double>(breach_->count()));
                      return true;
                  });
        add.query("breach_phase", "What the soldier's squad does at a doorway: probe, try, planning, gather, ready, "
                                  "approach, work, back, count, strike, opens, grenades, enter, corners, hold, "
                                  "or nothing",
                  {S::needs("soldier", Kind::entity)}, Kind::text,
                  [this](const Value& args, Value& out, std::string&) {
                      BreachCore::Phase phase{};
                      const auto* const squads = service_of<SquadService>(*host_, "squad");
                      const Handle who = args.entity_or("soldier", kNoHandle);
                      const bool there = squads && breach_->phase_of(squads->squad_of(who), phase);
                      out = Value::str(there ? BreachCore::name(phase) : "");
                      return true;
                  });
        const Param place = S::needs("position", Kind::vector);
        const Param soldier = S::needs("source", Kind::entity, "the soldier");
        add.event("alarm.report", "A soldier tells other squads over the radio roughly where an enemy is",
                  {soldier, place});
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
        const Param thing = S::needs("subject", Kind::entity, "the hacked thing");
        add.event("repair.noticed", "A soldier found something hacked", {soldier, thing, place});
        add.event("repair.started", "He goes to mend it. Stopping him stops the repair", {soldier, thing, place});
        add.event("repair.stopped", "He did not get to the end of it", {soldier, thing, place});
        add.event("repair.done", "It works again", {soldier, thing, place});
        const Param door = S::takes("subject", Kind::entity, "the door, none for an open doorway");
        add.event("breach.trying", "A soldier goes to a door that is locked, which he does not know",
                  {soldier, door, place});
        add.event("breach.locked", "He found out", {soldier, door, place});
        add.event("breach.started", "The squad lines up at a doorway", {soldier, door, place});
        add.event("breach.ready", "All are there", {soldier, door, place});
        add.event("breach.count", "The countdown", {soldier, door, place, S::needs("number", Kind::number)});
        add.event("breach.opened", "The door was kicked in or blown up",
                  {soldier, door, place, S::needs("why", Kind::text, "id of the method in breach.json")});
        add.event("breach.grenade", "Somebody threw something in there, or it went off",
                  {soldier, door, place, S::needs("why", Kind::text, "thrown or burst")});
        add.event("breach.role", "What a soldier does in the entry",
                  {soldier, door, place, S::needs("why", Kind::text, "point, clear or rear")});
        add.event("breach.entered", "He goes in", {soldier, door, place});
        add.event("breach.stopped", "They gave up before they went in",
                  {soldier, door, place,
                   S::needs("why", Kind::text, "men, stack, method, jammed, open, contact or impossible")});
        add.event("breach.done", "The room is theirs, or they met an enemy",
                  {soldier, door, place, S::needs("why", Kind::text, "clear or contact")});
        add.event(kBroken, "Something was hacked and soldiers can mend it, or with on 0 it works again by itself",
                  {S::needs("source", Kind::entity, "the thing"), place,
                   S::takes("against", Kind::number, "the side that does not mend it"),
                   S::takes("for", Kind::number, "seconds until it works by itself, 0: never")});
        add.event(kRestored, "The console at the position no longer keeps alarms away", {place});
        add.event(kHacked, "Somebody hacked the alarms near the position", {place});
        add.event(kMicrophone, "A sound sensor listens at the position, or stops with on 0",
                  {S::needs("source", Kind::entity, "the sensor"), place});
        for (const std::string& problem : problems)
            plugin::warn("security: %s", problem.c_str());
    }

    // A point behind that door, as the soldier sees it.
    bool behind_door(Handle soldier, Handle door, Vec3& out) const
    {
        BodyFacts body;
        if (door == kNoHandle || !world_ || !world_->ready() || !hands_ || !hands_->body(soldier, body))
            return false;
        const BreachSettings& settings = breach_->settings();
        for (const spatial::Threshold& one : world_->thresholds(body.origin, static_cast<float>(settings.gather)))
            if (one.door == door)
            {
                Vec3 way = one.centre - body.origin;
                way.z = 0;
                out = one.centre + normalized(way) * static_cast<float>(settings.reach);
                return true;
            }
        return false;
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
    std::unique_ptr<RepairCore> repairs_;
    std::unique_ptr<BreachCore> breach_;
    std::unique_ptr<PassageCore> passage_;
    Ordnance* ordnance_ = nullptr;
    Members* members_ = nullptr;
    WorldApi* world_ = nullptr;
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
