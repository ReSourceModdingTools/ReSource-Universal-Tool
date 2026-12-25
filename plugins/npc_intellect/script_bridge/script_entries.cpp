#include "script_entries.hpp"

#include <cstdint>
#include <sstream>
#include <utility>

namespace npci
{
void ScriptKeys::set(Handle entity, std::string_view name, std::string_view value)
{
    if (!value.empty())
    {
        keys_[entity][std::string(name)] = std::string(value);
        return;
    }
    const auto held = keys_.find(entity);
    if (held == keys_.end())
        return;
    if (const auto key = held->second.find(name); key != held->second.end())
        held->second.erase(key);
    if (held->second.empty())
        keys_.erase(held);
}

bool ScriptKeys::get(Handle entity, std::string_view name, std::string& out) const
{
    const Keys* const keys = of(entity);
    if (!keys)
        return false;
    const auto key = keys->find(name);
    if (key == keys->end())
        return false;
    out = key->second;
    return true;
}

const ScriptKeys::Keys* ScriptKeys::of(Handle entity) const
{
    const auto held = keys_.find(entity);
    return held == keys_.end() ? nullptr : &held->second;
}

void ScriptKeys::forget(Handle entity)
{
    keys_.erase(entity);
}

void ScriptKeys::clear()
{
    keys_.clear();
}

const char* status_text(ScriptStatus status)
{
    switch (status)
    {
    case ScriptStatus::done:
        return "done";
    case ScriptStatus::not_ready:
        return "no server script runs";
    case ScriptStatus::no_function:
        return "the loaded scripts have no such function";
    case ScriptStatus::bad_argument:
        return "an argument is gone or cannot be passed";
    case ScriptStatus::failed:
        break;
    }
    return "the script stopped with an error, see the game's log";
}

bool same_signature(std::string_view one, std::string_view other)
{
    const auto plain = [](std::string_view text) {
        std::string out;
        int depth = 0, left_out = 0; // the depth of brackets a left out value began at
        for (const char letter : text)
        {
            if (letter == ' ' || letter == '\t')
                continue;
            const bool closes = letter == ')' || letter == '>' || letter == ']' || letter == '}';
            if (left_out > 0 && depth == left_out && (letter == ',' || closes))
                left_out = 0;
            if (letter == '=' && left_out == 0)
                left_out = depth;
            if (left_out == 0)
                out += letter;
            if (letter == '(' || letter == '<' || letter == '[' || letter == '{')
                ++depth;
            else if (closes)
                --depth;
        }
        return out;
    };
    return plain(one) == plain(other);
}

const TaskFunction* usable_function(ScriptBridge& bridge, const BridgeSettings& settings, std::string_view task)
{
    const auto row = settings.tasks.find(task);
    if (row == settings.tasks.end())
        return nullptr;
    for (const TaskFunction& function : row->second)
    {
        const TaskFunction* step = &function;
        while (step && bridge.has_function(step->function, step->signature))
            step = step->then.empty() ? nullptr : &step->then.front();
        if (!step)
            return &function;
    }
    return nullptr;
}

ScriptStatus run_task(ScriptBridge& bridge, const BridgeSettings& settings, Kernel& kernel, const Registry& registry,
                      std::string_view task, const Event& facts, ScriptValue* result, std::string* used,
                      std::string& error)
{
    if (!bridge.ready())
    {
        error = status_text(ScriptStatus::not_ready);
        return ScriptStatus::not_ready;
    }
    const TaskFunction* const function = usable_function(bridge, settings, task);
    if (!function)
    {
        Event wanted = facts;
        wanted.kind = "script.wanted";
        wanted.time = 0;
        wanted.priority = 0;
        wanted.set("task", task);
        kernel.publish(std::move(wanted));
        error = "no loaded script function does " + std::string(task) + ", script.wanted was published";
        return ScriptStatus::no_function;
    }
    if (used)
        *used = function->function;
    ScriptValue given;
    for (const TaskFunction* step = function; step; step = step->then.empty() ? nullptr : &step->then.front())
    {
        std::vector<ScriptValue> args;
        const ScriptValue* const before = step == function ? nullptr : &given;
        if (!run_before(*step, facts, before, registry, error) ||
            !fill_arguments(*step, facts, before, registry, args, error))
            return ScriptStatus::bad_argument;
        ScriptValue answer;
        const ScriptStatus status = bridge.call(step->function, step->signature, args, &answer);
        if (status != ScriptStatus::done)
        {
            error = step->function + ": " + status_text(status);
            return status;
        }
        // A function without an answer ends a task with what the step before it gave.
        if (!step->signature.starts_with("void"))
            given = std::move(answer);
        // Nothing to go on with.
        if (given.type == ScriptType::none || (given.type == ScriptType::entity && given.entity == kNoHandle))
            break;
    }
    if (result)
        *result = std::move(given);
    return ScriptStatus::done;
}

void fetch_events(ScriptBridge& bridge, const std::function<bool(const Value&, std::string&)>& publish,
                  std::vector<std::string>& problems)
{
    Event ask;
    ask.kind = "script.fetch";
    ScriptValue told;
    while (bridge.can_run("events.next") && bridge.run("events.next", ask, &told, nullptr) == ScriptStatus::done &&
           told.type == ScriptType::text && !told.text.empty())
    {
        std::istringstream lines(told.text);
        std::string line;
        std::getline(lines, line);
        Value event = Value::object(), numbers = Value::object(), texts = Value::object();
        event.set("kind", Value::str(line));
        event.set("priority", Value::num(1)); // it happened already, nobody hears of it a tick later
        const std::string kind = line;
        for (const char* const who : {"source", "subject"})
            if (ScriptValue found; bridge.run(std::string("events.") + who, ask, &found, nullptr) == ScriptStatus::done &&
                                   found.type == ScriptType::entity && found.entity != kNoHandle)
                event.set(who, Value::ent(found.entity));
        while (std::getline(lines, line))
        {
            std::istringstream words(line);
            std::string what, name;
            words >> what;
            bool good = false;
            if (Vec3 place; what == "place")
            {
                good = static_cast<bool>(words >> place.x >> place.y >> place.z);
                event.set("position", Value::vec(place));
            }
            else if (double number = 0; what == "number")
            {
                good = static_cast<bool>(words >> name >> number);
                numbers.set(name, Value::num(number));
            }
            else if (what == "text")
            {
                good = static_cast<bool>(words >> name);
                std::string rest;
                std::getline(words, rest);
                texts.set(name, Value::str(rest.empty() ? rest : rest.substr(1)));
            }
            if (!good)
                problems.push_back(kind + ": a script told \"" + line + "\", which is no fact");
        }
        event.set("numbers", std::move(numbers)).set("texts", std::move(texts));
        if (std::string error; !publish(event, error))
            problems.push_back(kind + ": " + error);
        told = ScriptValue();
    }
}

bool register_script_bridge(Registry& registry, const ScriptBridgeEntries& parts, std::string& error)
{
    bool good = true;
    const auto add = [&](auto item) {
        std::string problem;
        if (registry.add("script_bridge", std::move(item), problem))
            return;
        if (good)
            error = problem;
        good = false;
    };
    const ScriptBridgeEntries p = parts;

    Property vms;
    vms.name = "script.vms";
    vms.about = "the script VMs of the game, name to whether the plugin can be used from it now";
    vms.kind = Value::Kind::table;
    vms.get = [p](std::uint64_t, Value& out, std::string&) {
        out = p.vms();
        return true;
    };
    vms.read_only = "the game starts and ends its script VMs with the level";
    add(std::move(vms));

    Property natives;
    natives.name = "script.natives";
    natives.about = "the functions the plugin gives scripts";
    natives.kind = Value::Kind::list;
    natives.get = [p](std::uint64_t, Value& out, std::string&) {
        out = p.natives();
        return true;
    };
    natives.read_only = "a script VM takes native functions only while it starts";
    add(std::move(natives));

    Property callbacks;
    callbacks.name = "script.callbacks";
    callbacks.about = "the script functions that get events: a table id, vm, pattern for each";
    callbacks.kind = Value::Kind::list;
    callbacks.get = [p](std::uint64_t, Value& out, std::string&) {
        out = Value::array();
        for (const Callbacks::Row& row : p.callbacks->rows())
        {
            Value item = Value::object();
            item.set("id", Value::num(row.id)).set("vm", Value::str(row.vm));
            item.set("pattern", Value::str(row.pattern.empty() ? "*" : row.pattern));
            out.add(std::move(item));
        }
        return true;
    };
    callbacks.read_only =
        "a callback holds a function of its own VM, use NpcIntellect_Listen and NpcIntellect_Unlisten";
    add(std::move(callbacks));

    Property waiting;
    waiting.name = "script.waiting";
    waiting.about = "how many changes and events wait for the server tick or for the frame of another VM";
    waiting.kind = Value::Kind::table;
    waiting.get = [p](std::uint64_t, Value& out, std::string&) {
        out = Value::object();
        out.set("changes", Value::num(static_cast<double>(p.dispatcher->waiting())));
        out.set("events", Value::num(static_cast<double>(p.callbacks->queued())));
        return true;
    };
    waiting.read_only = "it counts what is on its way, and every item leaves within 1 tick or frame";
    add(std::move(waiting));

    Property keys;
    keys.name = "script.keys";
    keys.about = "the keys scripts gave this NPC, name to text. Setting it replaces them all";
    keys.scope = Scope::soldier;
    keys.kind = Value::Kind::table;
    keys.get = [p](std::uint64_t who, Value& out, std::string&) {
        out = Value::object();
        if (const ScriptKeys::Keys* const held = p.keys->of(static_cast<Handle>(who)))
            for (const auto& [name, value] : *held)
                out.set(name, Value::str(value));
        return true;
    };
    keys.set = [p](std::uint64_t who, const Value& in, std::string& problem) {
        for (const auto& [name, value] : in.table)
            if (value.kind != Value::Kind::text)
            {
                problem = "key " + name + " is a string";
                return false;
            }
        const Handle entity = static_cast<Handle>(who);
        p.keys->forget(entity);
        for (const auto& [name, value] : in.table)
        {
            p.keys->set(entity, name, value.text);
            Event event;
            event.kind = "script.key";
            event.subject = entity;
            event.set("key", name).set("value", value.text);
            p.kernel->publish(std::move(event));
        }
        return true;
    };
    add(std::move(keys));

    const Param entity{"entity", Value::Kind::entity, false, "any entity of the server"};

    RegistryEntry key;
    key.name = "script.key";
    key.about = "a key of an entity: the one a script set, or else the one of the map. null when there is none";
    key.params = {entity, Param{"name", Value::Kind::text, false, ""}};
    key.call = [p](const Value& args, Value& out, std::string&) {
        std::string held;
        out = p.bridge->key(args.entity_or("entity", kNoHandle), args.text_or("name", ""), held) ? Value::str(held)
                                                                                                : Value{};
        return true;
    };
    add(std::move(key));

    RegistryEntry has;
    has.name = "script.has_function";
    has.about = "whether the server scripts loaded now have a function";
    has.params = {Param{"function", Value::Kind::text, false, ""},
                  Param{"signature", Value::Kind::text, false, "such as entity functionref( int, vector )"}};
    has.result = Value::Kind::boolean;
    has.call = [p](const Value& args, Value& out, std::string&) {
        out = Value::flag(p.bridge->has_function(args.text_or("function", ""), args.text_or("signature", "")));
        return true;
    };
    add(std::move(has));

    RegistryEntry can;
    can.name = "script.can_run";
    can.about = "whether the loaded server scripts have a function for a task of script-bridge.json";
    can.params = {Param{"task", Value::Kind::text, false, ""}};
    can.result = Value::Kind::boolean;
    can.call = [p](const Value& args, Value& out, std::string&) {
        out = Value::flag(p.bridge->can_run(args.text_or("task", "")));
        return true;
    };
    add(std::move(can));

    RegistryEntry tasks;
    tasks.name = "script.tasks";
    tasks.about = "the tasks of script-bridge.json, each with the functions that can do it, the best first";
    tasks.result = Value::Kind::table;
    tasks.call = [p](const Value&, Value& out, std::string&) {
        out = Value::object();
        for (const auto& [name, functions] : p.settings->tasks)
        {
            Value names = Value::array();
            for (const TaskFunction& function : functions)
                names.add(Value::str(function.function));
            out.set(name, std::move(names));
        }
        return true;
    };
    add(std::move(tasks));

    RegistryEntry set_key;
    set_key.name = "script.set_key";
    set_key.about = "gives an entity a key, for the modules that read keys. An empty value takes it away";
    set_key.command = true;
    set_key.params = {entity, Param{"name", Value::Kind::text, false, ""},
                      Param{"value", Value::Kind::text, false, ""}};
    set_key.call = [p](const Value& args, Value&, std::string& problem) {
        const std::string_view name = args.text_or("name", ""), value = args.text_or("value", "");
        if (name.empty())
        {
            problem = "a key needs a name";
            return false;
        }
        const Handle who = args.entity_or("entity", kNoHandle);
        p.keys->set(who, name, value);
        Event event;
        event.kind = "script.key";
        event.subject = who;
        event.set("key", name).set("value", value);
        p.kernel->publish(std::move(event));
        return true;
    };
    add(std::move(set_key));

    RegistryEntry call;
    call.name = "script.call";
    call.about = "calls a function of the server scripts. It must not wait";
    call.command = true;
    call.params = {Param{"function", Value::Kind::text, false, ""},
                   Param{"signature", Value::Kind::text, false, "such as entity functionref( int, vector )"},
                   Param{"args", Value::Kind::list, true, "the arguments in their order"}};
    call.call = [p](const Value& args, Value& out, std::string& problem) {
        std::vector<ScriptValue> given;
        if (const Value* const list = args.get("args"))
            for (const Value& item : list->list)
            {
                ScriptValue value;
                if (!to_script_value(item, value))
                {
                    problem = "an array or a table cannot be passed on to a script function";
                    return false;
                }
                given.push_back(std::move(value));
            }
        ScriptValue result;
        const std::string_view function = args.text_or("function", "");
        const ScriptStatus status = p.bridge->call(function, args.text_or("signature", ""), given, &result);
        if (status != ScriptStatus::done)
        {
            problem = std::string(function) + ": " + status_text(status);
            return false;
        }
        out = to_value(result);
        return true;
    };
    add(std::move(call));

    RegistryEntry run;
    run.name = "script.run_task";
    run.about = "does a task of script-bridge.json with the first function the loaded scripts have";
    run.command = true;
    run.params = {Param{"task", Value::Kind::text, false, ""},
                  Param{"facts", Value::Kind::table, true, "members as in an event, kind may be left out"}};
    run.call = [p, &registry](const Value& args, Value& out, std::string& problem) {
        Event facts;
        if (const Value* const given = args.get("facts"))
        {
            Value table = *given;
            if (!table.get("kind"))
                table.set("kind", Value::str("script.wanted"));
            if (!to_event(table, facts, problem))
                return false;
        }
        ScriptValue result;
        if (run_task(*p.bridge, *p.settings, *p.kernel, registry, args.text_or("task", ""), facts, &result, nullptr,
                     problem) != ScriptStatus::done)
            return false;
        out = to_value(result);
        return true;
    };
    add(std::move(run));

    registry.describe_event("script_bridge",
                            {"script.key",
                             "a key was set on an entity, subject is the entity",
                             {Param{"key", Value::Kind::text, false, ""},
                              Param{"value", Value::Kind::text, false, "empty when the key was taken away"}}});
    registry.describe_event("script_bridge",
                            {"script.wanted",
                             "a job no loaded script function can do; a script callback may do it",
                             {Param{"task", Value::Kind::text, false, "name of the task in script-bridge.json"}}});
    registry.describe_event("script_bridge",
                            {"script.use",
                             "published by a map script when a player used an entity: source player, subject entity",
                             {Param{"name", Value::Kind::text, true, "what the map calls the use"}}});
    registry.describe_event("script_bridge",
                            {"script.event",
                             "published by scripts for what no other kind fits",
                             {Param{"name", Value::Kind::text, false, "what happened"}}});
    return good;
}
} // namespace npci
