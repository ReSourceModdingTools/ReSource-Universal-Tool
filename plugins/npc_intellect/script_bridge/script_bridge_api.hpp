// Service "script_bridge": the plugin's way into the game's server scripts and back. It calls functions the scripts
// already have, offers the scripts and the map a few functions of its own, and hands map keys and use events on.
// It never adds a script and never replaces one. Engine-free. Entries are added, never renamed.
// Events it publishes:
//   "script.event"  a script called the plugin with an event of its own. Text name, the rest as given.
//   "script.key"    a key was set on an entity. Subject the entity. Texts key, value.
//   "script.use"    a player used an entity. Source the player, subject the entity. Text name when it was given.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "../kernel/types.hpp"

namespace npci
{
enum class ScriptType : std::uint8_t
{
    none,
    boolean,
    integer,
    number,
    text,
    vector,
    entity
};

struct ScriptValue
{
    ScriptType type = ScriptType::none; // as an argument: null
    double number = 0;                  // boolean, integer and number
    std::string text;
    Vec3 vector;
    Handle entity = kNoHandle;

    static ScriptValue of(bool value)
    {
        ScriptValue out;
        out.type = ScriptType::boolean;
        out.number = value ? 1 : 0;
        return out;
    }
    static ScriptValue of(int value)
    {
        ScriptValue out;
        out.type = ScriptType::integer;
        out.number = value;
        return out;
    }
    static ScriptValue of(double value)
    {
        ScriptValue out;
        out.type = ScriptType::number;
        out.number = value;
        return out;
    }
    static ScriptValue of(std::string_view value)
    {
        ScriptValue out;
        out.type = ScriptType::text;
        out.text = std::string(value);
        return out;
    }
    // Without this a literal would be taken as a bool.
    static ScriptValue of(const char* value)
    {
        return of(std::string_view(value));
    }
    static ScriptValue of(const Vec3& value)
    {
        ScriptValue out;
        out.type = ScriptType::vector;
        out.vector = value;
        return out;
    }
    static ScriptValue of_entity(Handle value)
    {
        ScriptValue out;
        out.type = ScriptType::entity;
        out.entity = value;
        return out;
    }
};

enum class ScriptStatus : std::uint8_t
{
    done,
    not_ready,    // no server script runs, or the bridge stood down
    no_function,  // the scripts loaded now have no such function
    bad_argument, // an entity is gone or a value cannot be passed
    failed        // the script stopped with an error, which the game logged
};

// 1 running call from a script into the plugin. Arguments count from 0.
class ScriptCall
{
  public:
    virtual int count() const = 0;
    virtual bool boolean(int index, bool& out) const = 0;
    virtual bool number(int index, double& out) const = 0;
    virtual bool text(int index, std::string& out) const = 0;
    virtual bool vector(int index, Vec3& out) const = 0;
    virtual bool entity(int index, Handle& out) const = 0;
    virtual void result(const ScriptValue& value) = 0;
    // Stops the calling script with this message.
    virtual void fail(std::string_view message) = 0;

  protected:
    ~ScriptCall() = default;
};

struct NativeSpec
{
    std::string name;
    std::string help;
    std::string returns;    // "void", "bool", "int", "float", "string", "vector" or "entity"
    std::string parameters; // as in a script: "entity player, float seconds"
};

class ScriptBridge
{
  public:
    // True while server scripts run and can be called.
    virtual bool ready() const = 0;

    // `signature` is written the script way: "entity functionref( int, vector, vector )".
    virtual bool has_function(std::string_view name, std::string_view signature) = 0;
    virtual ScriptStatus call(std::string_view name, std::string_view signature, const std::vector<ScriptValue>& args,
                              ScriptValue* result) = 0;

    // A task is a row of script-bridge.json: a job with the script functions that can do it, the best first. The
    // first one the loaded scripts have is used. `facts` fills its arguments. `used` receives its name.
    virtual bool can_run(std::string_view task) = 0;
    virtual ScriptStatus run(std::string_view task, const Event& facts, ScriptValue* result, std::string* used) = 0;

    // A function of the plugin for scripts and maps. Call it in Module::load or Module::configure: natives reach the
    // scripts when the server's script functions are registered, at the start of a level. False when the name is
    // taken or cannot be used, then the reason is logged.
    virtual bool add_native(const NativeSpec& spec, std::function<void(ScriptCall&)> run) = 0;

    // A key a map or script gave an entity. First what NpcIntellect_SetKey set, then the entity's own key values.
    virtual bool key(Handle entity, std::string_view name, std::string& out) = 0;

    // Runs `run` once per picture on the thread that draws, while the server may be at work on another: outside the
    // plugin's lock and before the client's bodies are drawn again. Call it in Module::load. False: there are no frames.
    virtual bool each_frame(std::function<void()>)
    {
        return false;
    }

  protected:
    ~ScriptBridge() = default;
};
} // namespace npci
