#include "comms_entries.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <utility>
#include <vector>

namespace npci
{
namespace
{
using Kind = Value::Kind;

Value who_value(Handle who)
{
    return who == kNoHandle ? Value{} : Value::ent(who);
}

const char* result_name(CommResult result)
{
    switch (result)
    {
    case CommResult::played:
        return "played";
    case CommResult::generic:
        return "generic";
    case CommResult::gesture:
        return "gesture";
    case CommResult::dropped:
        break;
    }
    return "dropped";
}

Value tap_value(const TapView& tap)
{
    Value row = Value::object();
    row.set("kind", Value::str(tap.kind)).set("player", who_value(tap.player));
    row.set("squad", Value::num(tap.squad)).set("carrier", who_value(tap.carrier));
    row.set("started", Value::num(tap.started)).set("ends", Value::num(tap.ends));
    return row;
}

std::vector<Param> message_params()
{
    return {Param{"kind", Kind::text, false, "a kind of comms.json, such as order.hold"},
            Param{"source", Kind::entity, false, "who says it"},
            Param{"subject", Kind::entity, true, "whom it is about"},
            Param{"squad", Kind::number, true, "left out: the squad of the speaker"},
            Param{"position", Kind::vector, true, "the place it is about"},
            Param{"facts", Kind::table, true, "name to number, bool or string: what the line may claim"}};
}

bool message_of(const Value& args, Event& out, std::string& error)
{
    out.kind = std::string(args.text_or("kind", ""));
    out.source = args.entity_or("source", kNoHandle);
    out.subject = args.entity_or("subject", kNoHandle);
    out.squad = static_cast<SquadId>(args.number_or("squad", 0));
    if (args.get("position"))
        out.at(args.vector_or("position", {}));
    const Value* const facts = args.get("facts");
    if (!facts)
        return true;
    for (const auto& [name, value] : facts->table)
        if (value.kind == Kind::number)
            out.set(name, value.number);
        else if (value.kind == Kind::boolean)
            out.set(name, value.boolean ? 1.0 : 0.0);
        else if (value.kind == Kind::text)
            out.set(name, std::string_view(value.text));
        else
        {
            error = "fact " + name + " is neither a number, a bool nor a string";
            return false;
        }
    return true;
}
} // namespace

bool register_comms(Registry& registry, const CommsEntries& parts, std::string& error)
{
    bool good = true;
    const auto add = [&](auto item) {
        std::string problem;
        if (registry.add("comms", std::move(item), problem))
            return;
        if (good)
            error = problem;
        good = false;
    };
    const auto property = [&add](const char* name, const char* about, Scope scope, Kind kind,
                                 std::function<Value(std::uint64_t)> get,
                                 std::function<bool(std::uint64_t, const Value&, std::string&)> set,
                                 const char* read_only = "") {
        Property item;
        item.name = name;
        item.about = about;
        item.scope = scope;
        item.kind = kind;
        item.get = [get = std::move(get)](std::uint64_t who, Value& out, std::string&) {
            out = get(who);
            return true;
        };
        item.set = std::move(set);
        item.read_only = read_only;
        add(std::move(item));
    };
    const auto entry = [&add](const char* name, const char* about, bool command, std::vector<Param> params, Kind result,
                              std::function<bool(const Value&, Value&, std::string&)> call) {
        RegistryEntry item;
        item.name = name;
        item.about = about;
        item.command = command;
        item.params = std::move(params);
        item.result = result;
        item.call = std::move(call);
        add(std::move(item));
    };
    const CommsEntries p = parts;

    // Soldiers.
    property(
        "comms.voice", "The voice he keeps for life, a name of comms.voices. Empty: he has none", Scope::soldier,
        Kind::text,
        [p](std::uint64_t who) {
            const int voice = p.bus->director.voice_of(static_cast<Handle>(who));
            const std::vector<std::string>& voices = p.bus->director.catalog().voices;
            return Value::str(voice >= 0 && static_cast<std::size_t>(voice) < voices.size()
                                  ? std::string_view(voices[static_cast<std::size_t>(voice)])
                                  : std::string_view());
        },
        [p](std::uint64_t who, const Value& in, std::string& problem) {
            const std::vector<std::string>& voices = p.bus->director.catalog().voices;
            for (std::size_t i = 0; i < voices.size(); ++i)
                if (voices[i] == in.text)
                    return p.bus->director.assign(static_cast<Handle>(who), static_cast<int>(i));
            problem = "the catalog has no voice " + in.text;
            return false;
        });
    property(
        "comms.busy_until", "Game time until which he speaks or keeps silent. Setting it silences him until then",
        Scope::soldier, Kind::number,
        [p](std::uint64_t who) { return Value::num(p.bus->busy_until(static_cast<Handle>(who))); },
        [p](std::uint64_t who, const Value& in, std::string&) {
            p.bus->set_busy_until(static_cast<Handle>(who), in.number);
            return true;
        });
    property(
        "comms.radio", "Whether he carries a radio, which keeps his squad's net open to a tap", Scope::soldier,
        Kind::boolean,
        [p](std::uint64_t who) { return Value::flag(p.bus->taps.carrier(static_cast<Handle>(who))); },
        [p](std::uint64_t who, const Value& in, std::string& problem) {
            const Handle soldier = static_cast<Handle>(who);
            const SquadId squad = p.world->squad_of(soldier);
            if (in.boolean && squad == kNoSquad)
            {
                problem = "he is in no squad, so there is no net for the radio";
                return false;
            }
            p.api->set_radio_carrier(soldier, squad, in.boolean);
            return true;
        });

    property(
        "comms.radio_cut", "Whether his radio is cut, so he only hears and reaches those near him",
        Scope::soldier, Kind::boolean,
        [p](std::uint64_t who) { return Value::flag(p.bus->taps.silent(static_cast<Handle>(who))); },
        [p](std::uint64_t who, const Value& in, std::string& problem) {
            const Handle soldier = static_cast<Handle>(who);
            const bool by_script = p.bus->taps.silenced(soldier);
            if (!in.boolean && !by_script && p.bus->taps.silent(soldier))
            {
                problem = "a tap cuts it, end that with comms.stop_tap or wait";
                return false;
            }
            p.bus->taps.silence(soldier, in.boolean);
            return true;
        });

    // Squads.
    property(
        "comms.net_free_at", "Game time from which the squad's net is free. Setting it keeps the net silent until then",
        Scope::squad, Kind::number,
        [p](std::uint64_t who) { return Value::num(p.bus->net_free_at(static_cast<SquadId>(who))); },
        [p](std::uint64_t who, const Value& in, std::string&) {
            p.bus->set_net_free_at(static_cast<SquadId>(who), in.number);
            return true;
        });
    property(
        "comms.used_lines", "Lines the squad does not repeat for now, a table kind to array. An empty table frees all",
        Scope::squad, Kind::table,
        [p](std::uint64_t who) {
            Value out = Value::object();
            for (const auto& [kind, lines] : p.bus->director.used(static_cast<SquadId>(who)))
            {
                Value list = Value::array();
                for (const std::string& line : lines)
                    list.add(Value::str(line));
                out.set(kind, std::move(list));
            }
            return out;
        },
        [p](std::uint64_t who, const Value& in, std::string& problem) {
            std::map<std::string, Director::Bag> lines;
            for (const auto& [kind, list] : in.table)
            {
                Director::Bag& bag = lines[kind];
                if (list.kind != Kind::list)
                {
                    problem = kind + " is not an array of lines";
                    return false;
                }
                for (const Value& line : list.list)
                {
                    if (line.kind != Kind::text)
                    {
                        problem = kind + " holds something that is no string";
                        return false;
                    }
                    bag.push_back(line.text);
                }
            }
            p.bus->director.set_used(static_cast<SquadId>(who), lines);
            return true;
        });
    property(
        "comms.tapped", "Whether a player listens to the squad's net", Scope::squad, Kind::boolean,
        [p](std::uint64_t who) { return Value::flag(p.bus->taps.tapped(static_cast<SquadId>(who))); }, nullptr,
        "a tap belongs to a player, use comms.start_tap and comms.stop_tap");

    // Everybody.
    property(
        "comms.taps", "The taps that run, a table kind, player, squad, carrier, started, ends for each", Scope::global,
        Kind::list,
        [p](std::uint64_t) {
            Value out = Value::array();
            for (const TapView& tap : p.bus->taps.views())
                out.add(tap_value(tap));
            return out;
        },
        nullptr, "a tap has to pass its checks to start, use comms.start_tap and comms.stop_tap");
    property(
        "comms.messages", "What is being said and what waits for its turn, the oldest first", Scope::global, Kind::list,
        [p](std::uint64_t) {
            Value out = Value::array();
            for (const CommView& view : p.bus->messages())
            {
                Value row = Value::object();
                row.set("id", Value::num(static_cast<double>(view.id))).set("kind", Value::str(view.kind));
                row.set("source", who_value(view.source)).set("subject", who_value(view.subject));
                row.set("squad", Value::num(view.squad)).set("priority", Value::num(view.priority));
                row.set("said", Value::flag(view.said)).set("due", Value::num(view.due));
                row.set("expires", Value::num(view.expires));
                out.add(std::move(row));
            }
            return out;
        },
        nullptr, "messages come and go through comms.say and comms.cancel");
    property(
        "comms.voices", "The names of the voices in the catalog", Scope::global, Kind::list,
        [p](std::uint64_t) {
            Value out = Value::array();
            for (const std::string& voice : p.bus->director.catalog().voices)
                out.add(Value::str(voice));
            return out;
        },
        nullptr, "the recorded lines decide it, change the catalog file and run comms.reload_catalog");
    property(
        "comms.catalog", "The catalog in use: a table file, voices, takes", Scope::global, Kind::table,
        [p](std::uint64_t) {
            const Catalog& catalog = p.bus->director.catalog();
            Value out = Value::object();
            out.set("file", Value::str(p.catalog_file()));
            out.set("voices", Value::num(static_cast<double>(catalog.voices.size())));
            out.set("takes", Value::num(static_cast<double>(catalog.takes.size())));
            return out;
        },
        nullptr, "it is a file, its name is /catalog in comms.json, set that with NpcIntellect_SetSetting");
    property(
        "comms.fallen_radios", "Radios of carriers who fell and can be tapped: a table body, squad, position, time",
        Scope::global, Kind::list,
        [p](std::uint64_t) {
            Value out = Value::array();
            for (const FallenRadio& radio : p.bus->taps.fallen())
            {
                Value row = Value::object();
                row.set("body", who_value(radio.body)).set("squad", Value::num(radio.squad));
                row.set("position", Value::vec(radio.position)).set("time", Value::num(radio.time));
                out.add(std::move(row));
            }
            return out;
        },
        nullptr, "a radio only falls when its carrier dies, set comms.radio on a soldier");

    // Questions.
    entry("comms.query", "What a message would lead to now, without saying it: a table available, duration, result",
          false, message_params(), Kind::table, [p](const Value& args, Value& out, std::string& problem) {
              Event what;
              if (!message_of(args, what, problem))
                  return false;
              const LineQuery answer = p.api->query(what);
              out = Value::object();
              out.set("available", Value::flag(answer.available)).set("duration", Value::num(answer.duration));
              out.set("result", Value::str(result_name(answer.result)));
              return true;
          });
    entry("comms.speaking", "Whether a soldier speaks now", false, {Param{"soldier", Kind::entity, false, ""}},
          Kind::boolean, [p](const Value& args, Value& out, std::string&) {
              out = Value::flag(p.api->speaking(args.entity_or("soldier", kNoHandle)));
              return true;
          });
    entry("comms.lines", "The recorded lines for a kind: a table event, line, voice, duration for each", false,
          {Param{"kind", Kind::text, false, ""}, Param{"voice", Kind::text, true, "left out: of every voice"}},
          Kind::list, [p](const Value& args, Value& out, std::string&) {
              const Catalog& catalog = p.bus->director.catalog();
              const std::string_view kind = args.text_or("kind", ""), voice = args.text_or("voice", "");
              out = Value::array();
              for (const Take& take : catalog.takes)
              {
                  const std::string& name = catalog.voices[static_cast<std::size_t>(take.voice)];
                  if ((!voice.empty() && voice != name) || !matches_any(kind, take.kinds))
                      continue;
                  Value row = Value::object();
                  row.set("event", Value::str(take.event)).set("line", Value::str(take.line));
                  row.set("voice", Value::str(name)).set("duration", Value::num(take.duration));
                  out.add(std::move(row));
              }
              return true;
          });
    entry("comms.kinds", "The kinds of messages comms.json has a row for", false, {}, Kind::list,
          [p](const Value&, Value& out, std::string&) {
              out = Value::array();
              for (const auto& row : p.bus->settings().types)
                  out.add(Value::str(row.first));
              return true;
          });
    entry("comms.tap_kinds", "The kinds of taps comms.json has", false, {}, Kind::list,
          [p](const Value&, Value& out, std::string&) {
              out = Value::array();
              for (const TapKind& kind : p.bus->taps.settings().kinds)
                  out.add(Value::str(kind.id));
              return true;
          });
    entry("comms.tapped_by", "Whether this player listens to a squad's net", false,
          {Param{"player", Kind::entity, false, ""}, Param{"squad", Kind::number, false, ""}}, Kind::boolean,
          [p](const Value& args, Value& out, std::string&) {
              out = Value::flag(p.api->tapped_by(static_cast<SquadId>(args.number_or("squad", 0)),
                                                 args.entity_or("player", kNoHandle)));
              return true;
          });

    // Actions.
    std::vector<Param> say = message_params();
    say.push_back(Param{"to", Kind::list, true, "the soldiers it is meant for, left out: the whole squad"});
    say.push_back(Param{"priority", Kind::number, true, "left out: as in comms.json"});
    say.push_back(Param{"expires_in", Kind::number, true, "seconds it may wait, left out: as in comms.json"});
    entry("comms.say", "Has a soldier say something. Returns the number of the message", true, std::move(say),
          Kind::number, [p](const Value& args, Value& out, std::string& problem) {
              CommRequest request;
              if (!message_of(args, request.what, problem))
                  return false;
              if (const Value* const to = args.get("to"))
                  for (const Value& item : to->list)
                  {
                      if (item.kind != Kind::entity)
                      {
                          problem = "to holds something that is no entity";
                          return false;
                      }
                      request.addressees.push_back(item.entity);
                  }
              request.priority = args.number_or("priority", -1);
              request.expires_in = args.number_or("expires_in", -1);
              const CommId id = p.api->say(request);
              if (id == 0)
              {
                  problem = "comms are off, comms.json has no kind " + request.what.kind + ", or the speaker is dead";
                  return false;
              }
              out = Value::num(static_cast<double>(id));
              return true;
          });
    entry("comms.cancel", "Takes a message back. False when it was already said", true,
          {Param{"id", Kind::number, false, ""}}, Kind::boolean, [p](const Value& args, Value& out, std::string&) {
              out = Value::flag(p.api->cancel(static_cast<CommId>(args.number_or("id", 0))));
              return true;
          });
    entry("comms.start_tap", "Lets a player listen to a squad's net", true,
          {Param{"kind", Kind::text, false, "a kind of comms.tap_kinds"}, Param{"player", Kind::entity, false, ""},
           Param{"squad", Kind::number, false, ""}, Param{"carrier", Kind::entity, true, "what it runs through"},
           Param{"seconds", Kind::number, true, "0: until it is stopped, left out: as in comms.json"}},
          Kind::none, [p](const Value& args, Value&, std::string& problem) {
              TapRequest request;
              request.kind = std::string(args.text_or("kind", ""));
              request.player = args.entity_or("player", kNoHandle);
              request.squad = static_cast<SquadId>(args.number_or("squad", 0));
              request.carrier = args.entity_or("carrier", kNoHandle);
              request.seconds = args.number_or("seconds", -1);
              return p.api->start_tap(request, &problem);
          });
    entry("comms.stop_tap", "Ends taps of a player. False when he had none", true,
          {Param{"player", Kind::entity, false, ""}, Param{"squad", Kind::number, true, "left out: all of them"}},
          Kind::boolean, [p](const Value& args, Value& out, std::string&) {
              out = Value::flag(p.api->stop_tap(args.entity_or("player", kNoHandle),
                                                static_cast<SquadId>(args.number_or("squad", 0))));
              return true;
          });
    entry("comms.radio_works", "Whether anybody of the squad has a radio that works now", false,
          {Param{"squad", Kind::number, false, ""}}, Kind::boolean, [p](const Value& args, Value& out, std::string&) {
              out = Value::flag(p.api->radio_works(static_cast<SquadId>(args.number_or("squad", 0))));
              return true;
          });
    entry("comms.jam", "Cuts off every radio inside a circle for a time. False when there is none", true,
          {Param{"position", Kind::vector, false, "the middle"}, Param{"radius", Kind::number, false, "units"},
           Param{"seconds", Kind::number, false, ""}, Param{"by", Kind::entity, true, "who causes it"}},
          Kind::boolean, [p](const Value& args, Value& out, std::string&) {
              out = Value::flag(p.api->jam(args.vector_or("position", {}),
                                           static_cast<float>(args.number_or("radius", 0)),
                                           args.number_or("seconds", 0), args.entity_or("by", kNoHandle)));
              return true;
          });
    entry("comms.allow_tap", "Lets a player use a tap kind whose row says allowed, or takes that back", true,
          {Param{"player", Kind::entity, false, ""}, Param{"kind", Kind::text, false, ""},
           Param{"allowed", Kind::boolean, false, ""}},
          Kind::none, [p](const Value& args, Value&, std::string& problem) {
              const std::string kind(args.text_or("kind", ""));
              if (!p.bus->taps.kind(kind))
              {
                  problem = "there is no tap kind " + kind;
                  return false;
              }
              p.bus->taps.allow(args.entity_or("player", kNoHandle), kind, args.flag_or("allowed", false));
              return true;
          });
    entry("comms.reload_catalog",
          "Reads the voice catalog again. With another list of voices everybody gets a new one", true, {},
          Kind::none, [p](const Value&, Value&, std::string& problem) { return p.reload(problem); });

    const Param id{"id", Kind::number, false, "the number of the message"};
    const Param of{"of", Kind::text, false, "its kind"};
    const Param reason{"reason", Kind::text, true, "why"};
    const std::vector<EventDoc> events = {
        {"comm.voiced", "a message had its turn: source speaker, subject as said",
         {id, of, Param{"duration", Kind::number, false, "seconds"},
          Param{"result", Kind::text, false, "played, generic, gesture or dropped"}, reason,
          Param{"answers", Kind::number, true, "the number of the message it answers"}}},
        {"comm.obey", "somebody understood an order: subject he, source the speaker",
         {id, of, Param{"about", Kind::number, true, "handle of whom it was about"}}},
        {"comm.heard", "somebody understood a report: subject he, source the speaker, with its facts",
         {id, of, Param{"about", Kind::number, true, "handle of whom it was about"}}},
        {"comm.lost", "a message did not arrive", {id, of, reason}},
        {"comm.gesture", "a soldier shows something: source he",
         {id, of, Param{"gesture", Kind::text, false, "name of an activity"},
          Param{"pause", Kind::number, false, "seconds he shows it before he acts"},
          Param{"until", Kind::number, true, "level time after which it is too old to be shown"}}},
        {"tap.started", "a player listens in: source the player, subject the carrier",
         {Param{"kind", Kind::text, false, "kind of the tap"}}},
        {"tap.stopped", "he no longer does", {Param{"kind", Kind::text, false, "kind of the tap"}, reason}},
        {"tap.noticed", "the squad found out", {Param{"kind", Kind::text, false, "kind of the tap"}}},
        {"tap.refused", "an event asked for a tap that cannot start: source the player, subject the carrier",
         {Param{"kind", Kind::text, false, "kind of the tap"}, reason}},
        {"tap.heard", "a tapped message is played to a player: source speaker, subject the player",
         {id, of, Param{"line", Kind::text, false, "the line"}, Param{"event", Kind::text, false, "the sound"},
          Param{"duration", Kind::number, false, "seconds"}}},
        {"tap.landing", "backup was granted to a squad a player listens to: source the caller, subject the player, "
                        "position where they land",
         {Param{"seconds", Kind::number, true, "until then"}, Param{"count", Kind::number, true, "how many"},
          Param{"entry", Kind::text, true, "how they come"}}},
        {"comms.call_denied", "a player who listens in denied a call for backup: source he, subject the caller",
         {Param{"id", Kind::number, false, "the number of the call"}}},
        {"comms.jammed", "a squad lost its radio: source who caused it",
         {Param{"seconds", Kind::number, false, "for so long, 0: until he stops"}}},
        {"comms.restored", "the radio of a squad works again", {}},
        {"comms.banter", "a relaxed soldier talks to another: source he, subject the other",
         {Param{"part", Kind::text, false, "open or reply"}, Param{"radio", Kind::number, false, "1 over the radio"}}},
        {"scene.friend_appears",
         "a friendly machine, titan or turret came to the squad: source who sees it, subject it",
         {}},
        {"scene.friend_near", "it came near: source who sees it, subject it", {}},
        {"scene.machine_turned", "a machine changed sides: source who sees it, subject it", {}},
        {"scene.decoy", "the decoy of an opponent turned up: source who sees it, subject it", {}},
        {"status.shield", "the shield of source went down", {Param{"left", Kind::number, false, "what is left of it"}}},
        {"comms.steps_given",
         "a soldier got the footsteps of the voice bank in place of those of the game: source him",
         {Param{"type", Kind::text, false, "what his settings call them"},
          Param{"name", Kind::text, false, "what the bank calls them"}}},
        {"comms.machine_taken", "a player took over a machine: source the player, subject the machine", {}},
        {"script.jam", "published by a map script when a player jams a squad's radio: source player, subject object",
         {}},
        {"script.tap", "published by a map script when a player used a comms object: source player, subject object",
         {}},
    };
    for (const EventDoc& doc : events)
        registry.describe_event("comms", doc);
    return good;
}
} // namespace npci
