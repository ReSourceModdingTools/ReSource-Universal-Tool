// The registry: every value a module holds, every action it can be told and every event of the bus under 1 name
// each, so the script bridge exposes all of it to the game's script VMs without code per item. A module registers
// its entries in `load`; a new module, value or action is scriptable the moment it is registered.
// 3 kinds of entry: a property (a value with a getter and a setter, global, per soldier or per squad),
// a query (reads something that takes parameters) and a command (does something).
// Engine-free. Nothing here limits how many entries, parameters or listeners there are.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "types.hpp"

namespace npci
{
// A value that crosses the border to script: what a Squirrel variable can hold.
struct Value
{
    enum class Kind
    {
        none, // null
        boolean,
        number,
        text,
        vector,
        entity, // an entity handle here, an entity in script
        list,   // array
        table
    };
    Kind kind = Kind::none;
    bool boolean = false;
    double number = 0;
    std::string text;
    Vec3 vector;
    Handle entity = kNoHandle;
    std::vector<Value> list;
    std::vector<std::pair<std::string, Value>> table;

    static Value flag(bool value);
    static Value num(double value);
    static Value str(std::string_view value);
    static Value vec(const Vec3& value);
    static Value ent(Handle value);
    static Value array();
    static Value object();

    // List: appends. Returns this value.
    Value& add(Value item);
    // Table: sets or replaces a member. Returns this value.
    Value& set(std::string_view name, Value item);
    // Table member, null when there is none.
    const Value* get(std::string_view name) const;
    double number_or(std::string_view name, double fallback) const;
    std::string_view text_or(std::string_view name, std::string_view fallback) const;
    bool flag_or(std::string_view name, bool fallback) const;
    Handle entity_or(std::string_view name, Handle fallback) const;
    Vec3 vector_or(std::string_view name, const Vec3& fallback) const;
    bool operator==(const Value& other) const;
};

const char* kind_name(Value::Kind kind);

// An event as a table (kind, time, source, subject, squad, position, priority, numbers, texts) and back.
Value to_value(const Event& event);
bool to_event(const Value& table, Event& out, std::string& error);

// Whose value a property is.
enum class Scope
{
    global,  // 1 for the plugin; `who` is ignored
    soldier, // per NPC; `who` is its entity handle
    squad    // per squad group; `who` is its SquadId
};

const char* scope_name(Scope scope);

// A value with a getter and a setter. Every state, value and setting of a module is 1 property.
struct Property
{
    // "<module>.<what>", lower case, for example "member.intention", "squad.morale" or "npc.state".
    std::string name;
    std::string about;
    Scope scope = Scope::global;
    Value::Kind kind = Value::Kind::none; // none: the kind depends on the value
    // False with `error` set when `who` is unknown or the value cannot be told.
    std::function<bool(std::uint64_t who, Value& out, std::string& error)> get;
    // The setter goes through the path that keeps the game and the plugin consistent (an order, an engine
    // function, a settings change), never around it. Empty only when no such path exists.
    std::function<bool(std::uint64_t who, const Value& in, std::string& error)> set;
    // Why there is no setter. A property without a setter and without this reason is refused.
    std::string read_only;
};

struct Param
{
    std::string name;
    Value::Kind kind = Value::Kind::none; // none takes any kind
    bool optional = false;
    std::string about;
};

struct RegistryEntry
{
    // "<module>.<what>", lower case, for example "squad.members" or "member.order".
    std::string name;
    std::string about;
    // False: a query, it only reads. True: a command, it changes something.
    bool command = false;
    std::vector<Param> params;
    Value::Kind result = Value::Kind::none;
    // `args` is a table holding the parameters by name. False with `error` set when it cannot be done.
    std::function<bool(const Value& args, Value& out, std::string& error)> call;
};

// An event kind a module publishes, for the documentation and for script authors. Events reach script
// callbacks whether or not they are described here.
struct EventDoc
{
    std::string kind;
    std::string about;
    std::vector<Param> fields; // numbers and texts the event carries
};

class Registry
{
  public:
    // Each is false, with the reason in `error`, when the name is taken or the entry is incomplete.
    // `module` is who offers it.
    bool add(std::string_view module, Property property, std::string& error);
    bool add(std::string_view module, RegistryEntry entry, std::string& error);
    void describe_event(std::string_view module, EventDoc doc);
    // Drops everything a module registered, when it stands down.
    void remove(std::string_view module);

    const Property* property(std::string_view name) const;
    const RegistryEntry* entry(std::string_view name) const;
    bool get(std::string_view name, std::uint64_t who, Value& out, std::string& error) const;
    // Checks the kind of the value against the property, then sets it.
    bool set(std::string_view name, std::uint64_t who, const Value& in, std::string& error) const;
    // Checks the parameters against the entry, then calls it. `args` may be none for an entry without parameters.
    bool call(std::string_view name, const Value& args, Value& out, std::string& error) const;
    // Every property of a scope with its value for `who`, as a table name to value. A getter that fails is left out.
    Value snapshot(Scope scope, std::uint64_t who) const;
    // Everything registered as a table { properties, queries, commands, events }, for script-side discovery.
    Value describe() const;
    // The same as a Markdown document, with the read-only properties and their reasons in their own list.
    std::string markdown() const;
    std::size_t size() const;

  private:
    template <class Item> struct Owned
    {
        std::string module;
        Item item;
    };
    std::map<std::string, Owned<Property>, std::less<>> properties_;
    std::map<std::string, Owned<RegistryEntry>, std::less<>> entries_;
    std::map<std::string, Owned<EventDoc>, std::less<>> events_;
};
} // namespace npci
