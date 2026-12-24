// The data of the script bridge: what each script VM may read, change, call and hear, and which functions of the
// game's own scripts can do a job for the plugin. Engine-free.
#pragma once

#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "../data/settings_json.hpp"
#include "../kernel/registry.hpp"
#include "../kernel/types.hpp"
#include "script_bridge_api.hpp"

namespace npci
{
// "*" or nothing is everything, a text that ends in '.' is a prefix, anything else is 1 name.
bool pattern_takes(std::string_view pattern, std::string_view name);
bool any_takes(const std::vector<std::string>& patterns, std::string_view name);

// What 1 script VM is allowed. A list that is missing allows nothing.
struct VmRights
{
    std::vector<std::string> read;     // properties
    std::vector<std::string> write;    // properties
    std::vector<std::string> query;    // queries
    std::vector<std::string> command;  // commands
    std::vector<std::string> events;   // event kinds its callbacks get
    std::vector<std::string> publish;  // event kinds it may put on the bus
    std::vector<std::string> settings; // data files it may read
    std::vector<std::string> change_settings;
    bool entity_numbers = false; // this VM has no entities: they cross as their entity number
    bool changes_wait = false;   // what it changes happens at the next server tick, not inside the call
};

// 1 argument of a script function: a fixed value, or a fact of the event that asked for the job.
struct TaskArgument
{
    ScriptType type = ScriptType::none;
    std::string from; // "source", "subject", "squad", "position", or the name of a number or text of the event
    ScriptValue value;
    bool optional = false; // null when the event does not tell
};

struct TaskFunction
{
    std::string function;
    std::string signature;
    std::vector<TaskArgument> arguments;
};

struct BridgeSettings
{
    bool enabled = true;
    bool keep_failing_callbacks = false;
    std::map<std::string, VmRights, std::less<>> vms; // "server", "client", "ui"
    std::map<std::string, std::vector<TaskFunction>, std::less<>> tasks;
};

bool read_bridge_settings(std::string_view text, BridgeSettings& out, Problems& problems);

// The arguments of a call, in the order of the function. False when the event leaves a needed one out.
bool fill_arguments(const TaskFunction& function, const Event& facts, std::vector<ScriptValue>& out,
                    std::string& error);

Value to_value(const ScriptValue& value);
// A whole number becomes an integer, every other number a float. Lists and tables cannot be passed.
bool to_script_value(const Value& value, ScriptValue& out);
} // namespace npci
