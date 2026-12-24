#include "dispatch_core.hpp"

#include <algorithm>
#include <limits>
#include <utility>

namespace npci
{
namespace
{
bool text_argument(const std::vector<Value>& args, std::size_t at, const char* what, std::string& out,
                   std::string& error)
{
    if (at < args.size() && args[at].kind == Value::Kind::text)
    {
        out = args[at].text;
        return true;
    }
    error = std::string(what) + " is a string";
    return false;
}

Value argument(const std::vector<Value>& args, std::size_t at)
{
    return at < args.size() ? args[at] : Value{};
}

bool id_of(double number, std::uint64_t& out)
{
    if (!(number >= 0) || number > static_cast<double>(std::numeric_limits<std::uint32_t>::max()))
        return false;
    out = static_cast<std::uint64_t>(number);
    return true;
}

// The rows of a list whose member `key` is allowed.
Value allowed_rows(const Value* list, const char* key, const std::vector<std::string>& patterns)
{
    Value out = Value::array();
    if (list)
        for (const Value& row : list->list)
            if (any_takes(patterns, row.text_or(key, "")))
                out.add(row);
    return out;
}

bool scope_of(std::string_view word, Scope& out)
{
    for (const Scope scope : {Scope::global, Scope::soldier, Scope::squad})
        if (word == scope_name(scope))
        {
            out = scope;
            return true;
        }
    return false;
}
} // namespace

const std::vector<OperationDoc>& operations()
{
    static const std::vector<OperationDoc> all = {
        {Operation::get, "NpcIntellect_Get", "var", "string name, var who",
         "A property. who is the soldier, the squad id, or null for a global one."},
        {Operation::set, "NpcIntellect_Set", "void", "string name, var who, var value", "Sets a property."},
        {Operation::call, "NpcIntellect_Call", "var", "string name, var args",
         "Runs a query or a command with a table of its parameters, or null."},
        {Operation::snapshot, "NpcIntellect_Snapshot", "var", "string scope, var who",
         "Every property of 1 soldier, 1 squad or of the plugin, as a table name to value."},
        {Operation::describe, "NpcIntellect_Describe", "var", "",
         "Everything this VM can reach: properties, queries, commands and events."},
        {Operation::get_setting, "NpcIntellect_GetSetting", "var", "string file, string pointer",
         "1 value of a data file by JSON pointer."},
        {Operation::set_setting, "NpcIntellect_SetSetting", "void", "string file, string pointer, var value",
         "Changes a value of a data file until the game closes. null takes the change back."},
        {Operation::settings, "NpcIntellect_Settings", "var", "", "Every data file with every value in it."},
        {Operation::publish, "NpcIntellect_Publish", "void", "var event",
         "Puts an event on the plugin's bus, as a table with the same members a callback gets."},
        {Operation::listen, "NpcIntellect_Listen", "int", "string pattern, var callback",
         "Calls a function with every event of a kind, of a prefix that ends in a dot, or with every event for *."},
        {Operation::unlisten, "NpcIntellect_Unlisten", "bool", "int id", "Ends what NpcIntellect_Listen started."},
    };
    return all;
}

Dispatcher::Dispatcher(Registry& registry, Kernel& kernel, SettingsAccess settings,
                       std::function<Handle(double)> entity_of)
    : registry_(registry), kernel_(kernel), settings_(std::move(settings)), entity_of_(std::move(entity_of))
{
}

bool Dispatcher::who_of(const VmRights& vm, const std::string& name, Scope scope, const Value& given,
                        std::uint64_t& out, std::string& error) const
{
    out = 0;
    if (scope == Scope::global)
    {
        if (given.kind == Value::Kind::none)
            return true;
        error = name + " belongs to nobody, pass null";
        return false;
    }
    if (scope == Scope::squad)
    {
        if (given.kind == Value::Kind::number && id_of(given.number, out))
            return true;
        error = name + " needs a squad id";
        return false;
    }
    if (given.kind == Value::Kind::entity)
        out = given.entity;
    else if (vm.entity_numbers && given.kind == Value::Kind::number)
        out = entity_of_(given.number);
    else
    {
        error = name + (vm.entity_numbers ? " needs an entity number" : " needs an entity");
        return false;
    }
    if (out != kNoHandle)
        return true;
    error = "there is no such entity";
    return false;
}

void Dispatcher::entities_from_numbers(const std::vector<Param>& params, Value& args) const
{
    for (auto& [name, value] : args.table)
        for (const Param& param : params)
            if (param.name == name && param.kind == Value::Kind::entity && value.kind == Value::Kind::number)
                value = Value::ent(entity_of_(value.number));
}

bool Dispatcher::change(const Waiting& row, Value& out, std::string& error)
{
    if (row.operation == Operation::set)
        return registry_.set(row.name, row.who, row.value, error);
    if (row.operation == Operation::call)
        return registry_.call(row.name, row.value, out, error);
    Event event;
    if (!to_event(row.value, event, error))
        return false;
    // The bus stamps the time itself; a time given by a script would put the event in the past or the future.
    event.time = 0;
    kernel_.publish(std::move(event));
    return true;
}

bool Dispatcher::change_or_wait(const VmRights& vm, Waiting row, Value& out, std::string& error)
{
    if (!vm.changes_wait)
        return change(row, out, error);
    waiting_.push_back(std::move(row));
    return true;
}

bool Dispatcher::run(Operation operation, const VmRights& vm, const std::vector<Value>& args, Value& out,
                     std::string& error)
{
    out = Value{};
    const auto refuse = [&error](const std::string& what, const char* verb) {
        error = std::string("this script VM may not ") + verb + " " + what + ", see vms in script-bridge.json";
        return false;
    };
    std::string name;
    switch (operation)
    {
    case Operation::get:
    case Operation::set:
    {
        if (!text_argument(args, 0, "name", name, error))
            return false;
        const bool set = operation == Operation::set;
        const Property* const property = registry_.property(name);
        if (!property)
        {
            error = registry_.entry(name) ? name + " is called, not read or set" : "there is no property " + name;
            return false;
        }
        if (!any_takes(set ? vm.write : vm.read, name))
            return refuse(name, set ? "set" : "read");
        std::uint64_t who = 0;
        if (!who_of(vm, name, property->scope, argument(args, 1), who, error))
            return false;
        if (!set)
            return registry_.get(name, who, out, error);
        Value value = argument(args, 2);
        if (vm.entity_numbers && property->kind == Value::Kind::entity && value.kind == Value::Kind::number)
            value = Value::ent(entity_of_(value.number));
        return change_or_wait(vm, {operation, name, who, std::move(value)}, out, error);
    }
    case Operation::call:
    {
        if (!text_argument(args, 0, "name", name, error))
            return false;
        const RegistryEntry* const entry = registry_.entry(name);
        if (!entry)
        {
            error = "there is no query or command " + name;
            return false;
        }
        if (!any_takes(entry->command ? vm.command : vm.query, name))
            return refuse(name, "call");
        Value given = argument(args, 1);
        if (vm.entity_numbers)
            entities_from_numbers(entry->params, given);
        if (!entry->command)
            return registry_.call(name, given, out, error);
        return change_or_wait(vm, {operation, name, 0, std::move(given)}, out, error);
    }
    case Operation::snapshot:
    {
        Scope scope = Scope::global;
        if (!text_argument(args, 0, "scope", name, error))
            return false;
        if (!scope_of(name, scope))
        {
            error = "scope is global, soldier or squad";
            return false;
        }
        std::uint64_t who = 0;
        if (!who_of(vm, "a snapshot of scope " + name, scope, argument(args, 1), who, error))
            return false;
        const Value all = registry_.snapshot(scope, who);
        out = Value::object();
        for (const auto& [key, value] : all.table)
            if (any_takes(vm.read, key))
                out.set(key, value);
        return true;
    }
    case Operation::describe:
    {
        const Value all = registry_.describe();
        Value properties = allowed_rows(all.get("properties"), "name", vm.read);
        for (Value& row : properties.list)
            if (row.flag_or("settable", false) && !any_takes(vm.write, row.text_or("name", "")))
                row.set("settable", Value::flag(false))
                    .set("read_only", Value::str("this script VM may not set it, see vms in script-bridge.json"));
        out = Value::object();
        out.set("properties", std::move(properties))
            .set("queries", allowed_rows(all.get("queries"), "name", vm.query))
            .set("commands", allowed_rows(all.get("commands"), "name", vm.command))
            .set("events", allowed_rows(all.get("events"), "kind", vm.events));
        return true;
    }
    case Operation::get_setting:
    case Operation::set_setting:
    {
        std::string pointer;
        if (!text_argument(args, 0, "file", name, error) || !text_argument(args, 1, "pointer", pointer, error))
            return false;
        const bool set = operation == Operation::set_setting;
        if (!any_takes(set ? vm.change_settings : vm.settings, name))
            return refuse(name, set ? "change" : "read");
        if (set)
            return settings_.set(name, pointer, argument(args, 2), error);
        if (settings_.get(name, pointer, out))
            return true;
        error = "there is no setting " + pointer + " in " + name;
        return false;
    }
    case Operation::settings:
    {
        const Value all = settings_.all();
        out = Value::object();
        for (const auto& [file, values] : all.table)
            if (any_takes(vm.settings, file))
                out.set(file, values);
        return true;
    }
    case Operation::publish:
    {
        Value given = argument(args, 0);
        if (vm.entity_numbers)
            entities_from_numbers({Param{"source", Value::Kind::entity, true, ""},
                                   Param{"subject", Value::Kind::entity, true, ""}},
                                  given);
        // Checked here, so a mistake is an error in the script that made it even when the event has to wait.
        Event event;
        if (!to_event(given, event, error))
            return false;
        if (!any_takes(vm.publish, event.kind))
            return refuse(event.kind, "publish");
        return change_or_wait(vm, {operation, event.kind, 0, std::move(given)}, out, error);
    }
    case Operation::listen:
    case Operation::unlisten:
        break;
    }
    error = "callbacks are not kept here";
    return false;
}

void Dispatcher::run_waiting(std::vector<std::string>& problems)
{
    std::vector<Waiting> rows;
    rows.swap(waiting_);
    for (const Waiting& row : rows)
    {
        Value ignored;
        std::string error;
        if (!change(row, ignored, error))
            problems.push_back(row.name + ": " + error);
    }
}

std::size_t Dispatcher::waiting() const
{
    return waiting_.size();
}

void Dispatcher::clear()
{
    waiting_.clear();
}

Callbacks::Callbacks(Kernel& kernel) : kernel_(kernel)
{
}

int Callbacks::add(std::string_view vm, const VmRights& rights, std::string_view pattern, void* function,
                   std::string& error)
{
    if (pattern == "*")
        pattern = {};
    // A prefix may be wider than what the VM may hear; it then gets the part it may.
    if (!pattern.empty() && pattern.back() != '.' && !any_takes(rights.events, pattern))
    {
        error = "this script VM may not hear " + std::string(pattern) + ", see vms in script-bridge.json";
        return 0;
    }
    Row row;
    row.id = next_++;
    row.vm = std::string(vm);
    row.pattern = std::string(pattern);
    row.function = function;
    kernel_.watch(row.pattern);
    rows_.push_back(std::move(row));
    return rows_.back().id;
}

void* Callbacks::remove(std::string_view vm, int id)
{
    const auto at =
        std::find_if(rows_.begin(), rows_.end(), [&](const Row& row) { return row.id == id && row.vm == vm; });
    if (at == rows_.end())
        return nullptr;
    void* const function = at->function;
    kernel_.unwatch(at->pattern);
    rows_.erase(at);
    return function;
}

void Callbacks::drop(std::string_view vm)
{
    for (std::size_t i = 0; i < rows_.size();)
    {
        if (rows_[i].vm != vm)
        {
            ++i;
            continue;
        }
        kernel_.unwatch(rows_[i].pattern);
        rows_.erase(rows_.begin() + static_cast<std::ptrdiff_t>(i));
    }
    if (const auto held = queues_.find(vm); held != queues_.end())
        queues_.erase(held);
}

bool Callbacks::has(int id) const
{
    return std::any_of(rows_.begin(), rows_.end(), [id](const Row& row) { return row.id == id; });
}

std::vector<Callbacks::Row> Callbacks::matching(std::string_view vm, const VmRights& rights,
                                                std::string_view kind) const
{
    std::vector<Row> out;
    if (rows_.empty() || !any_takes(rights.events, kind))
        return out;
    for (const Row& row : rows_)
        if (row.vm == vm && pattern_takes(row.pattern, kind))
            out.push_back(row);
    return out;
}

const std::vector<Callbacks::Row>& Callbacks::rows() const
{
    return rows_;
}

void Callbacks::queue(std::string_view vm, const VmRights& rights, const Event& event)
{
    if (!matching(vm, rights, event.kind).empty())
        queues_[std::string(vm)].push_back(event);
}

std::vector<Event> Callbacks::take(std::string_view vm)
{
    std::vector<Event> out;
    if (const auto held = queues_.find(vm); held != queues_.end())
        out.swap(held->second);
    return out;
}

std::size_t Callbacks::queued() const
{
    std::size_t all = 0;
    for (const auto& [vm, events] : queues_)
        all += events.size();
    return all;
}
} // namespace npci
