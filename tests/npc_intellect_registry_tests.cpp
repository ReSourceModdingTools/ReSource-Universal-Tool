// Tests of the registry and the settings store of plugins/npc_intellect: what script reads, writes and calls.
#include "../plugins/npc_intellect/core/bindings.hpp"
#include "../plugins/npc_intellect/data/settings_store.hpp"
#include "../plugins/npc_intellect/kernel/kernel.hpp"
#include "../plugins/npc_intellect/kernel/registry.hpp"
#include "npc_intellect_tests.hpp"

#include <map>
#include <string>

using namespace npci;
using npci_tests::check;

namespace
{
void registry_tests()
{
    Registry registry;
    std::map<std::uint64_t, double> morale{{7, 0.25}};
    std::string error;

    Property property;
    property.name = "squad.morale";
    property.scope = Scope::soldier;
    property.kind = Value::Kind::number;
    property.get = [&](std::uint64_t who, Value& out, std::string& why) {
        const auto found = morale.find(who);
        if (found == morale.end())
        {
            why = "no such soldier";
            return false;
        }
        out = Value::num(found->second);
        return true;
    };
    Property bare = property;
    check(!registry.add("squad", bare, error) && !error.empty(),
          "registry: a property without a setter and without a reason is refused");
    property.set = [&](std::uint64_t who, const Value& in, std::string& why) {
        if (in.number < 0 || in.number > 1)
        {
            why = "morale is a share, 0 to 1";
            return false;
        }
        morale[who] = in.number;
        return true;
    };
    check(registry.add("squad", property, error) && !registry.add("other", property, error),
          "registry: a property is added once, a taken name is refused");

    Value out;
    check(registry.get("squad.morale", 7, out, error) && out == Value::num(0.25), "registry: get");
    check(registry.set("squad.morale", 7, Value::num(0.75), error) && registry.get("squad.morale", 7, out, error) &&
              out.number == 0.75,
          "registry: set and read back");
    check(!registry.set("squad.morale", 7, Value::num(2), error) && error == "morale is a share, 0 to 1" &&
              morale[7] == 0.75,
          "registry: a refused value gives the reason and changes nothing");
    check(!registry.set("squad.morale", 7, Value::str("high"), error) && !registry.get("squad.morale", 9, out, error) &&
              !registry.get("squad.none", 7, out, error),
          "registry: a wrong kind, an unknown soldier and an unknown name are errors");

    Property clock;
    clock.name = "core.time";
    clock.get = [](std::uint64_t, Value& value, std::string&) {
        value = Value::num(12);
        return true;
    };
    clock.read_only = "it is the engine's clock";
    check(registry.add("core", clock, error) && !registry.set("core.time", 0, Value::num(1), error) &&
              error.find("engine's clock") != std::string::npos,
          "registry: a read-only property says why it cannot be set");

    RegistryEntry order;
    order.name = "member.order";
    order.command = true;
    order.params = {Param{"npc", Value::Kind::entity, false, ""}, Param{"kind", Value::Kind::text, false, ""},
                    Param{"delay", Value::Kind::number, true, ""}};
    std::string given;
    order.call = [&](const Value& args, Value& result, std::string&) {
        given = std::string(args.text_or("kind", "")) + "@" + std::to_string(args.entity_or("npc", kNoHandle));
        result = Value::flag(true);
        return true;
    };
    check(registry.add("member", order, error), "registry: a command is added");
    Value args = Value::object();
    args.set("npc", Value::ent(7)).set("kind", Value::str("advance"));
    check(registry.call("member.order", args, out, error) && given == "advance@7" && out == Value::flag(true),
          "registry: a command is called with its parameters");
    Value missing = Value::object();
    missing.set("npc", Value::ent(7));
    Value wrong = args, extra = args;
    wrong.set("kind", Value::num(1));
    extra.set("knid", Value::str("advance"));
    check(!registry.call("member.order", missing, out, error) && !registry.call("member.order", wrong, out, error) &&
              !registry.call("member.order", extra, out, error) && !registry.call("member.none", args, out, error),
          "registry: a missing, mistyped or misnamed parameter and an unknown name are errors");

    const Value snapshot = registry.snapshot(Scope::soldier, 7);
    check(snapshot.table.size() == 1 && snapshot.number_or("squad.morale", -1) == 0.75 &&
              registry.snapshot(Scope::soldier, 9).table.empty() &&
              registry.snapshot(Scope::global, 0).table.size() == 1,
          "registry: a snapshot holds every property of the scope that has a value");
    registry.describe_event("squad", EventDoc{"morale.broken", "a soldier broke", {}});
    const Value described = registry.describe();
    const std::string document = registry.markdown();
    check(described.get("properties")->list.size() == 2 && described.get("commands")->list.size() == 1 &&
              described.get("queries")->list.empty() && described.get("events")->list.size() == 1,
          "registry: describe lists everything");
    check(document.find("| squad.morale | soldier | number |") != std::string::npos &&
              document.find("| core.time | it is the engine's clock |") != std::string::npos &&
              document.find("member.order") != std::string::npos && document.find("morale.broken") != std::string::npos,
          "registry: the reference document lists properties, read-only reasons, commands and events");
    registry.remove("squad");
    check(!registry.property("squad.morale") && registry.entry("member.order") && registry.size() == 2,
          "registry: a module that stands down takes its entries with it");

    Event event;
    event.kind = "order.advance";
    event.time = 3.5;
    event.source = 7;
    event.squad = 2;
    event.at(Vec3{1, 2, 3}).set("range", 40).set("role", "leader");
    Event back;
    check(to_event(to_value(event), back, error) && back.kind == event.kind && back.time == 3.5 && back.source == 7 &&
              back.squad == 2 && back.has_position && back.position.z == 3 && back.number("range") == 40 &&
              back.text("role") == "leader",
          "registry: an event goes to a table and back");
    check(!to_event(Value::object(), back, error) && !to_event(Value::num(1), back, error),
          "registry: a table without a kind is no event");

    Kernel kernel;
    check(!kernel.wanted("npc.decision"), "kernel: an unwatched kind is not wanted");
    kernel.watch("npc.");
    kernel.watch("npc.");
    kernel.unwatch("npc.");
    check(kernel.wanted("npc.decision") && !kernel.wanted("order.advance"), "kernel: a watched prefix is wanted");
    kernel.unwatch("npc.");
    kernel.watch("");
    check(kernel.wanted("order.advance"), "kernel: the empty pattern wants every kind");
    kernel.unwatch("");
    check(!kernel.wanted("npc.decision"), "kernel: watch and unwatch balance");
}

void settings_tests()
{
    const std::string file = "npc-tactics.json";
    // Comments and a trailing comma, as the shipped files have them.
    const std::string original = R"({
 // start values
 "morale": { "break_curve": [[0, 0], [1.4, 1.0]], "rally_share": 0.5, "enabled": true },
 "name": "default",
})";
    SettingsStore store;
    std::string error;
    Value out;
    check(store.apply(file, original) == original && !store.changed(file), "settings: no change, the same text");
    check(SettingsStore::get(original, "/morale/rally_share", out) && out == Value::num(0.5) &&
              SettingsStore::get(original, "/morale/break_curve/1/0", out) && out.number == 1.4 &&
              !SettingsStore::get(original, "/morale/none", out),
          "settings: a value is read by pointer");
    check(store.set(file, original, "/morale/rally_share", Value::num(0.8), error) && store.changed(file) &&
              SettingsStore::get(store.apply(file, original), "/morale/rally_share", out) && out.number == 0.8,
          "settings: a value is changed and read back");
    check(store.set(file, original, "/morale/break_curve/2", Value::array().add(Value::num(2)).add(Value::num(1)),
                    error) &&
              SettingsStore::get(store.apply(file, original), "/morale/break_curve/2/0", out) && out.number == 2,
          "settings: a new point of a curve is added");
    check(!store.set(file, original, "/morale/rally_share", Value::str("high"), error) && !error.empty() &&
              !store.set(file, original, "/none/deep/key", Value::num(1), error) &&
              !store.set(file, original, "morale", Value::num(1), error),
          "settings: another kind, a place without a parent and a text that is no pointer are refused");
    const Value leaves = SettingsStore::leaves(store.apply(file, original));
    check(leaves.number_or("/morale/rally_share", 0) == 0.8 && leaves.text_or("/name", "") == "default" &&
              leaves.flag_or("/morale/enabled", false) && leaves.number_or("/morale/break_curve/0/1", -1) == 0,
          "settings: every value of a file is listed by its pointer");
    check(store.set(file, original, "/morale/rally_share", Value{}, error) &&
              SettingsStore::get(store.apply(file, original), "/morale/rally_share", out) && out.number == 0.5 &&
              !store.set(file, original, "/morale/rally_share", Value{}, error),
          "settings: a change is taken back");
    check(store.reset(file) && !store.changed(file) && store.apply(file, original) == original && !store.reset(file),
          "settings: every change of a file is taken back");
    // A whole number stays whole, so a reader that wants an integer still gets one.
    store.set(file, R"({ "count": 3 })", "/count", Value::num(5), error);
    check(store.apply(file, R"({ "count": 3 })") == R"({"count":5})", "settings: a whole number stays a whole number");
}

void access_tests()
{
    BuildTable table;
    Problems problems;
    read_builds(R"({ "builds": [ { "id": "a", "time_date_stamp": 1, "size_of_image": "0x1000", "sizes": { "npc": 64 },
      "sites": { "set_state": { "rva": 16, "bytes": "40 53" } },
      "fields": { "npc": { "state": [8, 4], "health": [12, 4], "flags": [16, 4], "loose": [20, 4] } },
      "access": {
        "npc.state": { "type": "int", "set": { "site": "set_state", "call": "this_int" } },
        "npc.health": { "type": "int", "set": "direct" },
        "npc.flags": { "type": "int", "read_only": "other fields depend on it" },
        "npc.loose": { "type": "int" },
        "npc.absent": { "type": "int", "set": "direct" }
      } } ] })",
                table, problems);
    const Build* const build = table.find(1, 0x1000);
    check(!build && problems.size() == 2, "bindings: an access row without a setter or reason, or without a field, "
                                          "is a mistake");
    BuildTable good;
    Problems none;
    read_builds(R"({ "builds": [ { "id": "a", "time_date_stamp": 1, "size_of_image": "0x1000", "sizes": { "npc": 64 },
      "sites": { "set_state": { "rva": 16, "bytes": "40 53" } },
      "fields": { "npc": { "state": [8, 4], "health": [12, 4], "flags": [16, 4] } },
      "access": {
        "npc.state": { "type": "int", "set": { "site": "set_state", "call": "this_int" } },
        "npc.health": { "type": "int", "set": "direct" },
        "npc.flags": { "type": "int", "read_only": "other fields depend on it" }
      } } ] })",
                good, none);
    const Build* const read = good.find(1, 0x1000);
    check(read && none.empty() && read->access.size() == 3 && read->access.at("npc.state").site == "set_state" &&
              read->access.at("npc.health").direct && !read->access.at("npc.flags").read_only.empty(),
          "bindings: access rows are read");
}

const npci_tests::Suite suite("registry", [] {
    registry_tests();
    settings_tests();
    access_tests();
});
} // namespace
