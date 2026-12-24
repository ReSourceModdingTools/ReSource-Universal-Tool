#include "registry.hpp"
#include "trace.hpp"

#include <algorithm>

namespace npci
{
Value Value::flag(bool value)
{
    Value out;
    out.kind = Kind::boolean;
    out.boolean = value;
    return out;
}

Value Value::num(double value)
{
    Value out;
    out.kind = Kind::number;
    out.number = value;
    return out;
}

Value Value::str(std::string_view value)
{
    Value out;
    out.kind = Kind::text;
    out.text = std::string(value);
    return out;
}

Value Value::vec(const Vec3& value)
{
    Value out;
    out.kind = Kind::vector;
    out.vector = value;
    return out;
}

Value Value::ent(Handle value)
{
    Value out;
    out.kind = Kind::entity;
    out.entity = value;
    return out;
}

Value Value::array()
{
    Value out;
    out.kind = Kind::list;
    return out;
}

Value Value::object()
{
    Value out;
    out.kind = Kind::table;
    return out;
}

Value& Value::add(Value item)
{
    kind = Kind::list;
    list.push_back(std::move(item));
    return *this;
}

Value& Value::set(std::string_view name, Value item)
{
    kind = Kind::table;
    for (auto& [known, held] : table)
        if (known == name)
        {
            held = std::move(item);
            return *this;
        }
    table.emplace_back(std::string(name), std::move(item));
    return *this;
}

const Value* Value::get(std::string_view name) const
{
    if (kind != Kind::table)
        return nullptr;
    for (const auto& [known, held] : table)
        if (known == name)
            return &held;
    return nullptr;
}

double Value::number_or(std::string_view name, double fallback) const
{
    const Value* const found = get(name);
    return found && found->kind == Kind::number ? found->number : fallback;
}

std::string_view Value::text_or(std::string_view name, std::string_view fallback) const
{
    const Value* const found = get(name);
    return found && found->kind == Kind::text ? std::string_view(found->text) : fallback;
}

bool Value::flag_or(std::string_view name, bool fallback) const
{
    const Value* const found = get(name);
    return found && found->kind == Kind::boolean ? found->boolean : fallback;
}

Vec3 Value::vector_or(std::string_view name, const Vec3& fallback) const
{
    const Value* const found = get(name);
    return found && found->kind == Kind::vector ? found->vector : fallback;
}

Handle Value::entity_or(std::string_view name, Handle fallback) const
{
    const Value* const found = get(name);
    return found && found->kind == Kind::entity ? found->entity : fallback;
}

bool Value::operator==(const Value& other) const
{
    if (kind != other.kind)
        return false;
    switch (kind)
    {
    case Kind::none:
        return true;
    case Kind::boolean:
        return boolean == other.boolean;
    case Kind::number:
        return number == other.number;
    case Kind::text:
        return text == other.text;
    case Kind::vector:
        return vector.x == other.vector.x && vector.y == other.vector.y && vector.z == other.vector.z;
    case Kind::entity:
        return entity == other.entity;
    case Kind::list:
        return list == other.list;
    case Kind::table:
        return table == other.table;
    }
    return false;
}

const char* kind_name(Value::Kind kind)
{
    switch (kind)
    {
    case Value::Kind::none:
        return "any";
    case Value::Kind::boolean:
        return "bool";
    case Value::Kind::number:
        return "number";
    case Value::Kind::text:
        return "string";
    case Value::Kind::vector:
        return "vector";
    case Value::Kind::entity:
        return "entity";
    case Value::Kind::list:
        return "array";
    case Value::Kind::table:
        return "table";
    }
    return "any";
}

const char* scope_name(Scope scope)
{
    switch (scope)
    {
    case Scope::global:
        return "global";
    case Scope::soldier:
        return "soldier";
    case Scope::squad:
        return "squad";
    }
    return "global";
}

Value to_value(const Event& event)
{
    Value out = Value::object();
    out.set("kind", Value::str(event.kind)).set("time", Value::num(event.time));
    if (event.source != kNoHandle)
        out.set("source", Value::ent(event.source));
    if (event.subject != kNoHandle)
        out.set("subject", Value::ent(event.subject));
    if (event.squad != kNoSquad)
        out.set("squad", Value::num(event.squad));
    if (event.has_position)
        out.set("position", Value::vec(event.position));
    if (event.priority != 0)
        out.set("priority", Value::num(event.priority));
    Value numbers = Value::object(), texts = Value::object();
    for (const auto& [name, value] : event.numbers)
        numbers.set(name, Value::num(value));
    for (const auto& [name, value] : event.texts)
        texts.set(name, Value::str(value));
    out.set("numbers", std::move(numbers)).set("texts", std::move(texts));
    return out;
}

bool to_event(const Value& table, Event& out, std::string& error)
{
    out = Event{};
    if (table.kind != Value::Kind::table)
    {
        error = "an event is a table";
        return false;
    }
    for (const auto& [name, value] : table.table)
    {
        const Value::Kind kind = value.kind;
        if (name == "kind" && kind == Value::Kind::text)
            out.kind = value.text;
        else if (name == "time" && kind == Value::Kind::number)
            out.time = value.number;
        else if (name == "source" && kind == Value::Kind::entity)
            out.source = value.entity;
        else if (name == "subject" && kind == Value::Kind::entity)
            out.subject = value.entity;
        else if (name == "squad" && kind == Value::Kind::number)
            out.squad = static_cast<SquadId>(value.number);
        else if (name == "position" && kind == Value::Kind::vector)
            out.at(value.vector);
        else if (name == "priority" && kind == Value::Kind::number)
            out.priority = static_cast<int>(value.number);
        else if (name == "numbers" && kind == Value::Kind::table)
        {
            for (const auto& [key, number] : value.table)
            {
                if (number.kind != Value::Kind::number)
                {
                    error = "numbers." + key + " is not a number";
                    return false;
                }
                out.set(key, number.number);
            }
        }
        else if (name == "texts" && kind == Value::Kind::table)
        {
            for (const auto& [key, text] : value.table)
            {
                if (text.kind != Value::Kind::text)
                {
                    error = "texts." + key + " is not a string";
                    return false;
                }
                out.set(key, std::string_view(text.text));
            }
        }
        else if (kind != Value::Kind::none)
        {
            error = "an event has no member " + name + " of kind " + kind_name(kind);
            return false;
        }
    }
    if (out.kind.empty())
    {
        error = "an event needs a kind";
        return false;
    }
    return true;
}

bool Registry::add(std::string_view module, Property property, std::string& error)
{
    if (property.name.empty() || !property.get)
        error = "a property needs a name and a getter";
    else if (!property.set && property.read_only.empty())
        error = "property " + property.name + " has no setter and does not say why";
    else if (properties_.count(property.name) || entries_.count(property.name))
        error = "the name " + property.name + " is taken";
    else
    {
        std::string name = property.name;
        properties_.emplace(std::move(name), Owned<Property>{std::string(module), std::move(property)});
        return true;
    }
    return false;
}

bool Registry::add(std::string_view module, RegistryEntry entry, std::string& error)
{
    if (entry.name.empty() || !entry.call)
        error = "a query or command needs a name and a function";
    else if (properties_.count(entry.name) || entries_.count(entry.name))
        error = "the name " + entry.name + " is taken";
    else
    {
        std::string name = entry.name;
        entries_.emplace(std::move(name), Owned<RegistryEntry>{std::string(module), std::move(entry)});
        return true;
    }
    return false;
}

void Registry::describe_event(std::string_view module, EventDoc doc)
{
    if (doc.kind.empty())
        return;
    std::string kind = doc.kind;
    events_.insert_or_assign(std::move(kind), Owned<EventDoc>{std::string(module), std::move(doc)});
}

void Registry::remove(std::string_view module)
{
    const auto drop = [&](auto& map) {
        for (auto item = map.begin(); item != map.end();)
            item = item->second.module == module ? map.erase(item) : std::next(item);
    };
    drop(properties_);
    drop(entries_);
    drop(events_);
}

const Property* Registry::property(std::string_view name) const
{
    const auto found = properties_.find(name);
    return found == properties_.end() ? nullptr : &found->second.item;
}

const RegistryEntry* Registry::entry(std::string_view name) const
{
    const auto found = entries_.find(name);
    return found == entries_.end() ? nullptr : &found->second.item;
}

bool Registry::get(std::string_view name, std::uint64_t who, Value& out, std::string& error) const
{
    const Property* const found = property(name);
    if (!found)
    {
        error = "there is no property " + std::string(name);
        return false;
    }
    out = Value{};
    return found->get(who, out, error);
}

bool Registry::set(std::string_view name, std::uint64_t who, const Value& in, std::string& error) const
{
    const Property* const found = property(name);
    if (!found)
    {
        error = "there is no property " + std::string(name);
        return false;
    }
    if (!found->set)
    {
        error = found->name + " cannot be set: " + found->read_only;
        return false;
    }
    if (found->kind != Value::Kind::none && in.kind != found->kind)
    {
        error = found->name + " takes a " + kind_name(found->kind) + ", not a " + kind_name(in.kind);
        return false;
    }
    return found->set(who, in, error);
}

bool Registry::call(std::string_view name, const Value& args, Value& out, std::string& error) const
{
    const RegistryEntry* const found = entry(name);
    if (!found)
    {
        error = "there is no query or command " + std::string(name);
        return false;
    }
    if (args.kind != Value::Kind::table && args.kind != Value::Kind::none)
    {
        error = found->name + " takes its parameters as a table";
        return false;
    }
    for (const Param& param : found->params)
    {
        const Value* const given = args.get(param.name);
        if (!given || given->kind == Value::Kind::none)
        {
            if (param.optional)
                continue;
            error = found->name + " needs the parameter " + param.name;
            return false;
        }
        if (param.kind != Value::Kind::none && given->kind != param.kind)
        {
            error = found->name + ": " + param.name + " is a " + kind_name(param.kind) + ", not a " +
                    kind_name(given->kind);
            return false;
        }
    }
    // A mistyped parameter name must not pass as "left out".
    for (const auto& [given, value] : args.table)
        if (std::none_of(found->params.begin(), found->params.end(),
                         [&](const Param& param) { return param.name == given; }))
        {
            error = found->name + " has no parameter " + given;
            return false;
        }
    out = Value{};
    const Value empty = Value::object();
    const Acting at_work(found->name);
    return found->call(args.kind == Value::Kind::table ? args : empty, out, error);
}

Value Registry::snapshot(Scope scope, std::uint64_t who) const
{
    Value out = Value::object();
    for (const auto& [name, owned] : properties_)
    {
        if (owned.item.scope != scope)
            continue;
        Value value;
        std::string error;
        if (owned.item.get(who, value, error))
            out.set(name, std::move(value));
    }
    return out;
}

namespace
{
Value params_value(const std::vector<Param>& params)
{
    Value out = Value::array();
    for (const Param& param : params)
        out.add(Value::object()
                    .set("name", Value::str(param.name))
                    .set("kind", Value::str(kind_name(param.kind)))
                    .set("optional", Value::flag(param.optional))
                    .set("about", Value::str(param.about)));
    return out;
}

std::string params_text(const std::vector<Param>& params)
{
    std::string out;
    for (const Param& param : params)
    {
        if (!out.empty())
            out += ", ";
        out += std::string(kind_name(param.kind)) + " " + param.name + (param.optional ? " (optional)" : "");
    }
    return out;
}
} // namespace

Value Registry::describe() const
{
    Value properties = Value::array(), queries = Value::array(), commands = Value::array(), events = Value::array();
    for (const auto& [name, owned] : properties_)
        properties.add(Value::object()
                           .set("name", Value::str(name))
                           .set("module", Value::str(owned.module))
                           .set("scope", Value::str(scope_name(owned.item.scope)))
                           .set("kind", Value::str(kind_name(owned.item.kind)))
                           .set("about", Value::str(owned.item.about))
                           .set("settable", Value::flag(static_cast<bool>(owned.item.set)))
                           .set("read_only", Value::str(owned.item.read_only)));
    for (const auto& [name, owned] : entries_)
        (owned.item.command ? commands : queries)
            .add(Value::object()
                     .set("name", Value::str(name))
                     .set("module", Value::str(owned.module))
                     .set("about", Value::str(owned.item.about))
                     .set("params", params_value(owned.item.params))
                     .set("result", Value::str(kind_name(owned.item.result))));
    for (const auto& [kind, owned] : events_)
        events.add(Value::object()
                       .set("kind", Value::str(kind))
                       .set("module", Value::str(owned.module))
                       .set("about", Value::str(owned.item.about))
                       .set("fields", params_value(owned.item.fields)));
    return Value::object()
        .set("properties", std::move(properties))
        .set("queries", std::move(queries))
        .set("commands", std::move(commands))
        .set("events", std::move(events));
}

std::string Registry::markdown() const
{
    std::string out = "# npc_intellect script reference\n\nWritten by the plugin from what its modules registered.\n";
    out += "\n## Properties\n\nEach has a getter. Each has a setter unless it is in the read-only list below.\n\n";
    out += "| Name | Scope | Kind | About |\n|---|---|---|---|\n";
    for (const auto& [name, owned] : properties_)
        out += "| " + name + " | " + scope_name(owned.item.scope) + " | " + kind_name(owned.item.kind) + " | " +
               owned.item.about + " |\n";
    out += "\n## Read-only properties\n\n| Name | Why it has no setter |\n|---|---|\n";
    for (const auto& [name, owned] : properties_)
        if (!owned.item.set)
            out += "| " + name + " | " + owned.item.read_only + " |\n";
    for (const bool command : {false, true})
    {
        out += command ? "\n## Commands\n\n" : "\n## Queries\n\n";
        out += "| Name | Parameters | Result | About |\n|---|---|---|---|\n";
        for (const auto& [name, owned] : entries_)
            if (owned.item.command == command)
                out += "| " + name + " | " + params_text(owned.item.params) + " | " + kind_name(owned.item.result) +
                       " | " + owned.item.about + " |\n";
    }
    out += "\n## Events\n\n| Kind | Numbers and texts | About |\n|---|---|---|\n";
    for (const auto& [kind, owned] : events_)
        out += "| " + kind + " | " + params_text(owned.item.fields) + " | " + owned.item.about + " |\n";
    return out;
}

std::size_t Registry::size() const
{
    return properties_.size() + entries_.size();
}
} // namespace npci
