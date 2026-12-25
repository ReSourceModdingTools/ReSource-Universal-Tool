// What squads of a side do for each other, under 1 name each for script. Engine-free: called by the glue and the
// tests.
#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

#include "../knowledge/script_entries.hpp"
#include "team_core.hpp"

namespace npci
{
namespace
{
using Kind = Value::Kind;
using S = ScriptEntries;

constexpr const char* kUnknownPlayer = "not a player the director knows";

SquadId squad_number(double given)
{
    return given >= 1 && given <= static_cast<double>(static_cast<SquadId>(-1)) ? static_cast<SquadId>(given)
                                                                                : kNoSquad;
}

std::uint32_t request_number(const Value& args)
{
    const double given = args.number_or("request", 0);
    return given >= 1 && given <= static_cast<double>(static_cast<std::uint32_t>(-1))
               ? static_cast<std::uint32_t>(given)
               : 0;
}

Value request_value(const BackupRequest& item)
{
    Value out = Value::object();
    out.set("request", Value::num(item.id)).set("squad", Value::num(item.squad)).set("team", Value::num(item.team));
    out.set("caller", Value::ent(item.caller)).set("type", Value::str(item.type)).set("where", Value::vec(item.where));
    out.set("state", Value::str(backup_state_name(item.state))).set("asked", Value::num(item.asked));
    out.set("provider", Value::ent(item.provider)).set("provider_squad", Value::num(item.provider_squad));
    if (item.has_entry)
        out.set("entry", Value::vec(item.entry));
    if (!item.entry_by.empty())
        out.set("entry_by", Value::str(item.entry_by));
    if (item.count > 0)
        out.set("count", Value::num(item.count));
    out.set("ends", Value::num(item.ends)).set("authority", Value::str(item.authority));
    out.set("due", Value::num(item.due));
    return out;
}

Value link_value(const LinkUp& link)
{
    Value out = Value::object();
    out.set("squad", Value::num(link.squad)).set("with", Value::num(link.with));
    out.set("state", Value::str(link.state == LinkState::going ? "going" : "called"));
    out.set("called", Value::num(link.called)).set("until", Value::num(link.until));
    out.set("position", Value::vec(link.point.position));
    return out;
}

S::Get pace_get(const TeamCore& core, Value (*pick)(const PlayerPace&))
{
    return [&core, pick](std::uint64_t who, Value& out, std::string& error) {
        const PlayerPace* const pace = core.pace_of(static_cast<Handle>(who));
        if (!pace)
        {
            error = kUnknownPlayer;
            return false;
        }
        out = pick(*pace);
        return true;
    };
}
} // namespace

void register_team(Registry& registry, TeamCore& core, Problems* problems)
{
    S entries(registry, "team", problems);

    // Per squad.
    entries.property("next_call", "Game time from which the squad may ask for help again.", Scope::squad, Kind::number,
                     [&core](std::uint64_t who, Value& out, std::string&) {
                         out = Value::num(core.next_call(static_cast<SquadId>(who)));
                         return true;
                     },
                     [&core](std::uint64_t who, const Value& in, std::string&) {
                         core.set_next_call(static_cast<SquadId>(who), in.number);
                         return true;
                     });
    entries.property(
        "backup",
        "The open request for help as a table, null when there is none. Set a type name to ask, null to end it.",
        Scope::squad, Kind::none,
        [&core](std::uint64_t who, Value& out, std::string&) {
            const BackupRequest* const item = core.request(core.open_request(static_cast<SquadId>(who)));
            out = item ? request_value(*item) : Value();
            return true;
        },
        [&core](std::uint64_t who, const Value& in, std::string& error) {
            const SquadId squad = static_cast<SquadId>(who);
            if (in.kind == Kind::none)
            {
                core.backup_failed(core.open_request(squad), "cancelled");
                return true;
            }
            if (in.kind != Kind::text)
            {
                error = "give the name of a backup type, or null";
                return false;
            }
            Vec3 where;
            return core.where_is(squad, where, error) && core.ask(squad, kNoHandle, in.text, where, error) != 0;
        });
    entries.property(
        "link_up", "The link-up of the squad as a table, null when there is none. Set a squad number to start 1, 0 for "
                   "the nearest squad, null to end it.",
        Scope::squad, Kind::none,
        [&core](std::uint64_t who, Value& out, std::string&) {
            const LinkUp* const link = core.link_of(static_cast<SquadId>(who));
            out = link ? link_value(*link) : Value();
            return true;
        },
        [&core](std::uint64_t who, const Value& in, std::string& error) {
            const SquadId squad = static_cast<SquadId>(who);
            if (in.kind == Kind::none)
            {
                core.cancel_link(squad, "cancelled");
                return true;
            }
            if (in.kind != Kind::number)
            {
                error = "give the number of a squad, 0 for the nearest, or null";
                return false;
            }
            return core.link_up(squad, squad_number(in.number), error);
        });

    // Per player. The scope is that of a single entity.
    entries.property("stress", "How hard the fight is for a player.", Scope::soldier, Kind::number,
                     pace_get(core, [](const PlayerPace& pace) { return Value::num(pace.stress); }),
                     [&core](std::uint64_t who, const Value& in, std::string& error) {
                         return core.set_stress(static_cast<Handle>(who), in.number, error);
                     });
    entries.property("phase", "build_up, peak or lull.", Scope::soldier, Kind::text,
                     pace_get(core, [](const PlayerPace& pace) { return Value::str(phase_name(pace.phase)); }),
                     [&core](std::uint64_t who, const Value& in, std::string& error) {
                         return core.set_phase(static_cast<Handle>(who), in.text, error);
                     });
    entries.property("pressure",
                     "Share of attackers and pace allowed against a player, 0 to 1. Below 0 gives it back to the "
                     "director.",
                     Scope::soldier, Kind::number,
                     [&core](std::uint64_t who, Value& out, std::string& error) {
                         if (!core.pace_of(static_cast<Handle>(who)))
                         {
                             error = kUnknownPlayer;
                             return false;
                         }
                         out = Value::num(core.pressure_on(static_cast<Handle>(who)));
                         return true;
                     },
                     [&core](std::uint64_t who, const Value& in, std::string& error) {
                         return core.set_pressure(static_cast<Handle>(who), in.number, error);
                     });

    // For the whole side.
    entries.property("director_on", "Whether the director changes the pace of the fight.", Scope::global,
                     Kind::boolean,
                     [&core](std::uint64_t, Value& out, std::string&) {
                         out = Value::flag(core.settings().director.on > 0);
                         return true;
                     },
                     [&core](std::uint64_t, const Value& in, std::string&) {
                         TeamSettings next = core.settings();
                         next.director.on = in.boolean ? 1 : 0;
                         core.configure(std::move(next));
                         return true;
                     });

    entries.query("requests", "Every request for help that is open or was closed a short time ago.", {}, Kind::list,
                  [&core](const Value&, Value& out, std::string&) {
                      out = Value::array();
                      for (const BackupRequest& item : core.requests())
                          out.add(request_value(item));
                      return true;
                  });
    entries.query("need", "How much a squad needs a type of help, 0 to 1.",
                  {S::needs("squad", Kind::number), S::needs("type", Kind::text)}, Kind::number,
                  [&core](const Value& args, Value& out, std::string& error) {
                      if (!core.settings().backup.type(args.text_or("type", {})))
                      {
                          error = "team.json has no backup type of that name";
                          return false;
                      }
                      out = Value::num(
                          core.need_of(squad_number(args.number_or("squad", 0)), args.text_or("type", {})));
                      return true;
                  });
    entries.query("cooldown", "Game time until which a side may not ask for a type of help, -1 when it may.",
                  {S::needs("team", Kind::number), S::needs("type", Kind::text)}, Kind::number,
                  [&core](const Value& args, Value& out, std::string&) {
                      out = Value::num(core.cooldown_until(static_cast<int>(args.number_or("team", 0)),
                                                           args.text_or("type", {})));
                      return true;
                  });

    entries.command("set_cooldown", "Changes until when a side may not ask for a type of help.",
                    {S::needs("team", Kind::number), S::needs("type", Kind::text), S::needs("until", Kind::number)},
                    Kind::none, [&core](const Value& args, Value&, std::string& error) {
                        if (!core.settings().backup.type(args.text_or("type", {})))
                        {
                            error = "team.json has no backup type of that name";
                            return false;
                        }
                        core.set_cooldown(static_cast<int>(args.number_or("team", 0)), args.text_or("type", {}),
                                          args.number_or("until", 0));
                        return true;
                    });
    entries.command("request_backup",
                    "Somebody of a squad begins to ask for help on the radio. Returns the number of the request. The "
                    "call takes its time and can be cut or refused, see the events backup.call_started and later.",
                    {S::needs("squad", Kind::number), S::needs("type", Kind::text), S::takes("caller", Kind::entity),
                     S::takes("position", Kind::vector)},
                    Kind::number, [&core](const Value& args, Value& out, std::string& error) {
                        const SquadId squad = squad_number(args.number_or("squad", 0));
                        Vec3 where;
                        if (!vector_of(args, "position", where) && !core.where_is(squad, where, error))
                            return false;
                        const std::uint32_t made = core.ask(squad, args.entity_or("caller", kNoHandle),
                                                            args.text_or("type", {}), where, error);
                        out = Value::num(made);
                        return made != 0;
                    });
    entries.command("cut_call",
                    "Ends a call for help before it is over. Nothing comes of it, but another man may retry.",
                    {S::needs("request", Kind::number), S::takes("reason", Kind::text)}, Kind::none,
                    [&core](const Value& args, Value&, std::string& error) {
                        if (core.cut_call(request_number(args), args.text_or("reason", "script")))
                            return true;
                        error = "nobody is calling under that number";
                        return false;
                    });
    entries.command("commit_backup",
                    "Promises help. Call it only when the help really is on its way: the squad is told so.",
                    {S::needs("request", Kind::number), S::takes("provider", Kind::entity),
                     S::needs("eta", Kind::number, "seconds")},
                    Kind::none, [&core](const Value& args, Value&, std::string& error) {
                        if (core.commit_backup(request_number(args), args.entity_or("provider", kNoHandle),
                                               args.number_or("eta", 0)))
                            return true;
                        error = "no request of that number waits for an answer, or eta is below 0";
                        return false;
                    });
    entries.command("backup_arrived", "The promised help is there.", {S::needs("request", Kind::number)}, Kind::none,
                    [&core](const Value& args, Value&, std::string& error) {
                        const BackupRequest* const item = core.request(request_number(args));
                        if (!item || item->state != BackupState::committed)
                        {
                            error = "nobody promised help for a request of that number";
                            return false;
                        }
                        core.backup_arrived(item->id);
                        return true;
                    });
    entries.command("backup_failed", "The help cannot come.",
                    {S::needs("request", Kind::number), S::takes("reason", Kind::text)}, Kind::none,
                    [&core](const Value& args, Value&, std::string& error) {
                        const BackupRequest* const item = core.request(request_number(args));
                        if (!item || (item->state != BackupState::calling && item->state != BackupState::asked &&
                                      item->state != BackupState::committed))
                        {
                            error = "no open request has that number";
                            return false;
                        }
                        core.backup_failed(item->id, args.text_or("reason", "script"));
                        return true;
                    });
    entries.command("changed_side", "Tells that a soldier fights for another team now. His old squad has to notice it.",
                    {S::needs("soldier", Kind::entity), S::needs("old_team", Kind::number),
                     S::needs("new_team", Kind::number)},
                    Kind::none, [&core](const Value& args, Value&, std::string&) {
                        core.changed_side(args.entity_or("soldier", kNoHandle),
                                          static_cast<int>(args.number_or("old_team", 0)),
                                          static_cast<int>(args.number_or("new_team", 0)));
                        return true;
                    });

    const std::vector<Param> backup = {S::needs("request", Kind::number), S::needs("type", Kind::text)};
    entries.event("backup.call_started", "The source begins to ask for help on the radio.",
                  {S::needs("id", Kind::number), S::needs("seconds", Kind::number), S::needs("type", Kind::text)});
    entries.event("backup.call_cut", "The call of the source was ended before it was over, so nothing comes.",
                  {S::needs("id", Kind::number), S::needs("why", Kind::text), S::needs("type", Kind::text)});
    entries.event("backup.refused", "The call was made to its end, and the answer is no.", backup);
    entries.event("backup.granted", "Help is on its way. The position is where it comes in.",
                  {S::needs("id", Kind::number), S::needs("seconds", Kind::number), S::needs("type", Kind::text),
                   S::takes("count", Kind::number), S::takes("entry", Kind::text)});
    entries.event("backup.entry_refused",
                  "Help cannot come this way: no_place when no spot for it was found, not_possible when the game's "
                  "script said no. The next way is tried.",
                  {S::needs("id", Kind::number), S::needs("type", Kind::text), S::needs("entry", Kind::text),
                   S::needs("why", Kind::text)});
    entries.event("backup.request", "The call was made. Whoever can come may promise it now.", backup);
    entries.event("backup.committed", "Somebody who really comes says so.",
                  {S::needs("request", Kind::number), S::needs("type", Kind::text), S::takes("eta", Kind::number)});
    entries.event("backup.arriving", "The help is about to be there.", backup);
    entries.event("backup.arrived", "The help is there.", backup);
    entries.event("backup.no_answer", "Nobody can come.", backup);
    entries.event("backup.commitment_failed", "The promised help does not come.",
                  {S::needs("request", Kind::number), S::needs("type", Kind::text), S::takes("reason", Kind::text)});
    entries.event("regroup.link_up_call", "A weak squad looks for another one.", {S::needs("with", Kind::number)});
    entries.event("regroup.link_up_answer", "The other squad agrees on a meeting point.",
                  {S::needs("with", Kind::number)});
    entries.event("regroup.merged", "2 squads are 1 from now on.", {S::needs("from", Kind::number)});
    entries.event("regroup.failed", "The link-up came to nothing.",
                  {S::needs("with", Kind::number), S::needs("reason", Kind::text)});
    entries.event("warning.machine_turned", "Somebody noticed that a machine of the squad fights for the enemy.",
                  {S::takes("threat_class", Kind::text)});
    entries.event("team.phase", "The director changed the pace against a player.",
                  {S::needs("phase", Kind::text), S::needs("stress", Kind::number)});
}
} // namespace npci
