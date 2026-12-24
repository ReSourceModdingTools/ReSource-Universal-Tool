// Shortens the registration of what the senses and knowledge modules offer to script. Engine-free.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../data/settings_json.hpp"
#include "../kernel/registry.hpp"

namespace npci
{
class ScriptEntries
{
  public:
    using Get = std::function<bool(std::uint64_t who, Value& out, std::string& error)>;
    using Set = std::function<bool(std::uint64_t who, const Value& in, std::string& error)>;
    using Call = std::function<bool(const Value& args, Value& out, std::string& error)>;

    // `module` also is the first part of every name. What the registry refuses lands in `problems`, if given.
    ScriptEntries(Registry& registry, std::string module, Problems* problems)
        : registry_(registry), module_(std::move(module)), problems_(problems)
    {
    }

    void property(std::string_view name, std::string_view about, Scope scope, Value::Kind kind, Get get, Set set)
    {
        add_property(name, about, scope, kind, std::move(get), std::move(set), {});
    }
    void read_only(std::string_view name, std::string_view about, Scope scope, Value::Kind kind, Get get,
                   std::string_view reason)
    {
        add_property(name, about, scope, kind, std::move(get), {}, reason);
    }
    void query(std::string_view name, std::string_view about, std::vector<Param> params, Value::Kind result, Call call)
    {
        add_entry(name, about, false, std::move(params), result, std::move(call));
    }
    void command(std::string_view name, std::string_view about, std::vector<Param> params, Value::Kind result,
                 Call call)
    {
        add_entry(name, about, true, std::move(params), result, std::move(call));
    }
    void event(std::string_view kind, std::string_view about, std::vector<Param> fields)
    {
        EventDoc doc;
        doc.kind = std::string(kind);
        doc.about = std::string(about);
        doc.fields = std::move(fields);
        registry_.describe_event(module_, std::move(doc));
    }

    static Param needs(std::string_view name, Value::Kind kind, std::string_view about = {})
    {
        return param(name, kind, false, about);
    }
    static Param takes(std::string_view name, Value::Kind kind, std::string_view about = {})
    {
        return param(name, kind, true, about);
    }

  private:
    static Param param(std::string_view name, Value::Kind kind, bool optional, std::string_view about)
    {
        Param result;
        result.name = std::string(name);
        result.kind = kind;
        result.optional = optional;
        result.about = std::string(about);
        return result;
    }
    void add_property(std::string_view name, std::string_view about, Scope scope, Value::Kind kind, Get get, Set set,
                      std::string_view reason)
    {
        Property item;
        item.name = module_ + "." + std::string(name);
        item.about = std::string(about);
        item.scope = scope;
        item.kind = kind;
        item.get = std::move(get);
        item.set = std::move(set);
        item.read_only = std::string(reason);
        std::string error;
        if (!registry_.add(module_, std::move(item), error))
            refused(name, error);
    }
    void add_entry(std::string_view name, std::string_view about, bool command, std::vector<Param> params,
                   Value::Kind result, Call call)
    {
        RegistryEntry item;
        item.name = module_ + "." + std::string(name);
        item.about = std::string(about);
        item.command = command;
        item.params = std::move(params);
        item.result = result;
        item.call = std::move(call);
        std::string error;
        if (!registry_.add(module_, std::move(item), error))
            refused(name, error);
    }
    void refused(std::string_view name, const std::string& error)
    {
        if (problems_)
            problems_->push_back(module_ + "." + std::string(name) + ": " + error);
    }

    Registry& registry_;
    std::string module_;
    Problems* problems_;
};

// Script hands over tables whose members may be missing or of another kind.
inline bool vector_of(const Value& table, std::string_view name, Vec3& out)
{
    const Value* const held = table.get(name);
    if (!held || held->kind != Value::Kind::vector)
        return false;
    out = held->vector;
    return true;
}
} // namespace npci
