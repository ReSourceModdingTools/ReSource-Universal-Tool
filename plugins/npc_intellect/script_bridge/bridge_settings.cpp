#include "bridge_settings.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <utility>

namespace npci
{
namespace
{
constexpr char kFormat[] = "npc-intellect-script-bridge-v1";

bool type_of(std::string_view word, ScriptType& out)
{
    constexpr std::pair<std::string_view, ScriptType> kTypes[] = {
        {"null", ScriptType::none},     {"bool", ScriptType::boolean},  {"int", ScriptType::integer},
        {"float", ScriptType::number},  {"string", ScriptType::text},   {"vector", ScriptType::vector},
        {"entity", ScriptType::entity},
    };
    for (const auto& [name, type] : kTypes)
        if (name == word)
        {
            out = type;
            return true;
        }
    return false;
}

VmRights read_rights(const Json& row, const std::string& where, Problems& problems)
{
    report_unknown_keys(row,
                        {"read", "write", "query", "command", "events", "publish", "settings", "change_settings",
                         "entities", "changes"},
                        where, problems);
    VmRights rights;
    rights.read = texts(row, "read");
    rights.write = texts(row, "write");
    rights.query = texts(row, "query");
    rights.command = texts(row, "command");
    rights.events = texts(row, "events");
    rights.publish = texts(row, "publish");
    rights.settings = texts(row, "settings");
    rights.change_settings = texts(row, "change_settings");
    std::string word = "entity";
    text(row, "entities", word);
    if (word != "entity" && word != "number")
        problems.push_back(where + ": entities is not entity or number");
    rights.entity_numbers = word == "number";
    word = "now";
    text(row, "changes", word);
    if (word != "now" && word != "next_tick")
        problems.push_back(where + ": changes is not now or next_tick");
    rights.changes_wait = word == "next_tick";
    return rights;
}

bool read_argument(const Json& row, TaskArgument& out, const std::string& where, Problems& problems);

// The arguments of a query or a command, by name.
bool read_named_arguments(const Json& row, TaskArgument& out, const std::string& where, Problems& problems)
{
    bool good = true;
    if (const Json* const args = member(row, "args"); args && args->IsObject())
        for (auto at = args->MemberBegin(); at != args->MemberEnd(); ++at)
        {
            TaskArgument argument;
            argument.name = at->name.GetString();
            good = read_argument(at->value, argument, where + " " + out.query + " " + argument.name, problems) && good;
            out.args.push_back(std::move(argument));
        }
    return good;
}

bool read_argument(const Json& row, TaskArgument& out, const std::string& where, Problems& problems)
{
    report_unknown_keys(row, {"type", "from", "value", "optional", "query", "args"}, where, problems);
    std::string word;
    if (!text(row, "type", word) || !type_of(word, out.type))
    {
        problems.push_back(where + ": type is not null, bool, int, float, string, vector or entity");
        return false;
    }
    flag(row, "optional", out.optional);
    text(row, "from", out.from);
    text(row, "query", out.query);
    if (!out.query.empty())
    {
        return read_named_arguments(row, out, where, problems);
    }
    if (!out.from.empty() || out.type == ScriptType::none)
        return true;
    out.value.type = out.type;
    const Json* const value = member(row, "value");
    bool good = value != nullptr;
    if (good && out.type == ScriptType::boolean)
    {
        good = value->IsBool();
        out.value.number = good && value->GetBool() ? 1 : 0;
    }
    else if (good && (out.type == ScriptType::integer || out.type == ScriptType::number))
    {
        good = value->IsNumber();
        out.value.number = good ? value->GetDouble() : 0;
    }
    else if (good && out.type == ScriptType::text)
    {
        good = value->IsString();
        out.value.text = good ? value->GetString() : "";
    }
    else if (good && out.type == ScriptType::vector)
    {
        good = value->IsArray() && value->Size() == 3 && (*value)[0].IsNumber() && (*value)[1].IsNumber() &&
               (*value)[2].IsNumber();
        if (good)
            out.value.vector = {(*value)[0].GetFloat(), (*value)[1].GetFloat(), (*value)[2].GetFloat()};
    }
    else
        good = false;
    if (!good)
        problems.push_back(where + ": needs from, query, or a value of its type");
    return good;
}

TaskFunction read_function(const Json& entry, const std::string& where, Problems& problems)
{
    report_unknown_keys(entry, {"before", "function", "signature", "args", "then"}, where, problems);
    TaskFunction function;
    if (const Json* const before = member(entry, "before"); before && before->IsArray())
        for (const Json& row : before->GetArray())
        {
            const std::string place = where + " before";
            report_unknown_keys(row, {"command", "args"}, place, problems);
            TaskArgument command;
            if (!text(row, "command", command.query) || command.query.empty())
                problems.push_back(place + ": command is missing");
            else
                read_named_arguments(row, command, place, problems);
            // One that cannot be read stays: the task then says what is wrong, and does not go on without it.
            function.before.push_back(std::move(command));
        }
    if (!text(entry, "function", function.function) || !text(entry, "signature", function.signature))
        problems.push_back(where + ": function or signature is missing");
    if (const Json* const args = member(entry, "args"); args && args->IsArray())
        for (const Json& arg : args->GetArray())
        {
            TaskArgument argument;
            if (read_argument(arg, argument, where + " " + function.function, problems))
                function.arguments.push_back(std::move(argument));
        }
    if (const Json* const then = member(entry, "then"))
        function.then.push_back(read_function(*then, where + " " + function.function + " then", problems));
    return function;
}

bool fill_argument(const TaskArgument& argument, const Event& facts, const ScriptValue* before,
                   const Registry& registry, ScriptValue& value, std::string& error);

// The arguments of a query or a command as the registry takes them.
bool fill_named(const TaskArgument& row, const Event& facts, const ScriptValue* before, const Registry& registry,
                Value& args, std::string& error)
{
    args = Value::object();
    for (const TaskArgument& each : row.args)
    {
        ScriptValue given;
        if (!fill_argument(each, facts, before, registry, given, error))
            return false;
        args.set(each.name, to_value(given));
    }
    return true;
}

bool fill_argument(const TaskArgument& argument, const Event& facts, const ScriptValue* before,
                   const Registry& registry, ScriptValue& value, std::string& error)
{
    if (!argument.query.empty() && argument.optional && argument.type == ScriptType::text)
    {
        // Such as the name of a clip that not every model has: without an answer the function gets an empty text.
        TaskArgument asked = argument;
        asked.optional = false;
        if (!fill_argument(asked, facts, before, registry, value, error))
        {
            value = ScriptValue{};
            value.type = ScriptType::text;
            error.clear();
        }
        return true;
    }
    if (!argument.query.empty())
    {
        Value args;
        if (!fill_named(argument, facts, before, registry, args, error))
            return false;
        // Only a question: a task changes nothing through its arguments.
        const RegistryEntry* const entry = registry.entry(argument.query);
        if (!entry || entry->command)
        {
            error = "there is no query " + argument.query;
            return false;
        }
        Value answer;
        if (!registry.call(argument.query, args, answer, error) || !to_script_value(answer, value))
        {
            error = argument.query + ": " + error;
            return false;
        }
        // A number of the registry is whole or not, the function wants 1 of the 2.
        if (value.type == ScriptType::integer && argument.type == ScriptType::number)
            value.type = ScriptType::number;
        if (value.type == argument.type || (value.type == ScriptType::none && argument.optional))
            return true;
        error = argument.query + " answered with another type than the function takes";
        return false;
    }
    if (argument.from.empty())
    {
        value = argument.value;
        return true;
    }
    bool known = false;
    const auto number = [&](double held) {
        known = argument.type == ScriptType::boolean || argument.type == ScriptType::integer ||
                argument.type == ScriptType::number;
        value.number = argument.type == ScriptType::boolean ? (held != 0 ? 1 : 0) : held;
    };
    if (argument.from == "result")
    {
        known = before && before->type == argument.type;
        if (known)
            value = *before;
    }
    else if (argument.from == "source" || argument.from == "subject")
    {
        value.entity = argument.from == "source" ? facts.source : facts.subject;
        known = argument.type == ScriptType::entity && value.entity != kNoHandle;
    }
    else if (argument.from == "position")
    {
        value.vector = facts.position;
        known = argument.type == ScriptType::vector && facts.has_position;
    }
    else if (argument.from == "squad")
        number(facts.squad);
    else if (argument.type == ScriptType::text)
    {
        // An empty text is an answer too, such as a list with nothing in it.
        for (const auto& [name, held] : facts.texts)
            if (name == argument.from)
            {
                value.text = held;
                known = true;
            }
    }
    else if (argument.type == ScriptType::vector)
    {
        // An event carries numbers, so a direction such as "angles" comes as angles_x, angles_y and angles_z.
        const double none = std::numeric_limits<double>::quiet_NaN();
        const double x = facts.number(argument.from + "_x", none), y = facts.number(argument.from + "_y", none),
                     z = facts.number(argument.from + "_z", none);
        known = !std::isnan(x) && !std::isnan(y) && !std::isnan(z);
        value.vector = {static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)};
    }
    else
        for (const auto& [name, held] : facts.numbers)
            if (name == argument.from)
                number(held);
    if (!known && !argument.optional)
    {
        error = "needs " + argument.from + ", which nobody gave";
        return false;
    }
    value.type = known ? argument.type : ScriptType::none;
    return true;
}
} // namespace

bool pattern_takes(std::string_view pattern, std::string_view name)
{
    return pattern.empty() || pattern == "*" || kind_matches(name, pattern);
}

bool any_takes(const std::vector<std::string>& patterns, std::string_view name)
{
    return std::any_of(patterns.begin(), patterns.end(),
                       [name](const std::string& pattern) { return pattern_takes(pattern, name); });
}

bool read_bridge_settings(std::string_view text_in, BridgeSettings& out, Problems& problems)
{
    const std::size_t before = problems.size();
    rapidjson::Document document;
    std::string error;
    if (!parse_json(text_in, document, error))
    {
        problems.push_back("script-bridge.json: " + error);
        return false;
    }
    report_unknown_keys(document, {"format", "notes", "enabled", "keep_failing_callbacks", "vms", "tasks"},
                        "script-bridge.json", problems);
    std::string format;
    if (!text(document, "format", format) || format != kFormat)
        problems.push_back(std::string("script-bridge.json: format is not ") + kFormat);
    BridgeSettings settings;
    flag(document, "enabled", settings.enabled);
    flag(document, "keep_failing_callbacks", settings.keep_failing_callbacks);
    if (const Json* const vms = member(document, "vms"); vms && vms->IsObject())
    {
        for (auto at = vms->MemberBegin(); at != vms->MemberEnd(); ++at)
        {
            const auto& row = *at;
            const std::string name = row.name.GetString();
            if (name != "server" && name != "client" && name != "ui")
                problems.push_back("script-bridge.json: the game has no script VM " + name);
            else
                settings.vms[name] = read_rights(row.value, "vm " + name, problems);
        }
    }
    else
        problems.push_back("script-bridge.json: vms is missing or not an object");
    if (const Json* const tasks = member(document, "tasks"); tasks && tasks->IsObject())
    {
        for (auto at = tasks->MemberBegin(); at != tasks->MemberEnd(); ++at)
        {
            const auto& row = *at;
            const std::string where = std::string("task ") + row.name.GetString();
            std::vector<TaskFunction>& functions = settings.tasks[row.name.GetString()];
            if (!row.value.IsArray())
            {
                problems.push_back(where + ": is not a list of functions");
                continue;
            }
            for (const Json& entry : row.value.GetArray())
                functions.push_back(read_function(entry, where, problems));
        }
    }
    else
        problems.push_back("script-bridge.json: tasks is missing or not an object");
    if (problems.size() != before)
        return false;
    out = std::move(settings);
    return true;
}

bool run_before(const TaskFunction& function, const Event& facts, const ScriptValue* before, const Registry& registry,
                std::string& error)
{
    for (const TaskArgument& row : function.before)
    {
        std::string why;
        Value args, answer;
        const RegistryEntry* const entry = registry.entry(row.query);
        if (!entry || !entry->command)
            why = "there is no such command";
        else if (fill_named(row, facts, before, registry, args, why) && registry.call(row.query, args, answer, why))
            continue;
        error = function.function + ": before it, " + row.query + ": " + why;
        return false;
    }
    return true;
}

bool fill_arguments(const TaskFunction& function, const Event& facts, const ScriptValue* before,
                    const Registry& registry, std::vector<ScriptValue>& out, std::string& error)
{
    out.clear();
    for (const TaskArgument& argument : function.arguments)
    {
        ScriptValue value;
        if (!fill_argument(argument, facts, before, registry, value, error))
        {
            error = function.function + ": " + error;
            return false;
        }
        out.push_back(std::move(value));
    }
    return true;
}

Value to_value(const ScriptValue& value)
{
    switch (value.type)
    {
    case ScriptType::boolean:
        return Value::flag(value.number != 0);
    case ScriptType::integer:
    case ScriptType::number:
        return Value::num(value.number);
    case ScriptType::text:
        return Value::str(value.text);
    case ScriptType::vector:
        return Value::vec(value.vector);
    case ScriptType::entity:
        return Value::ent(value.entity);
    case ScriptType::none:
        break;
    }
    return {};
}

bool to_script_value(const Value& value, ScriptValue& out)
{
    out = ScriptValue{};
    switch (value.kind)
    {
    case Value::Kind::none:
        return true;
    case Value::Kind::boolean:
        out = ScriptValue::of(value.boolean);
        return true;
    case Value::Kind::number:
        out.type = value.number == std::floor(value.number) &&
                           std::abs(value.number) <= static_cast<double>(std::numeric_limits<std::int32_t>::max())
                       ? ScriptType::integer
                       : ScriptType::number;
        out.number = value.number;
        return true;
    case Value::Kind::text:
        out = ScriptValue::of(std::string_view(value.text));
        return true;
    case Value::Kind::vector:
        out = ScriptValue::of(value.vector);
        return true;
    case Value::Kind::entity:
        out = ScriptValue::of_entity(value.entity);
        return true;
    case Value::Kind::list:
    case Value::Kind::table:
        break;
    }
    return false;
}
} // namespace npci
