// What the script bridge itself offers: the keys scripts gave entities, the jobs of script-bridge.json and the
// bridge's own registry entries. Engine-free.
#pragma once

#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "../kernel/kernel.hpp"
#include "../kernel/registry.hpp"
#include "bridge_settings.hpp"
#include "dispatch_core.hpp"
#include "script_bridge_api.hpp"

namespace npci
{
// Keys that scripts or modules set on entities. The key values of a map stay with the engine's entity.
class ScriptKeys
{
  public:
    using Keys = std::map<std::string, std::string, std::less<>>;

    // An empty value takes the key away.
    void set(Handle entity, std::string_view name, std::string_view value);
    bool get(Handle entity, std::string_view name, std::string& out) const;
    const Keys* of(Handle entity) const;
    void forget(Handle entity);
    void clear();

  private:
    std::map<Handle, Keys> keys_;
};

const char* status_text(ScriptStatus status);

// Whether 2 function types, written the script way, take and give the same. Spaces do not count, and neither does what a
// parameter is when it is left out ("entity = null"): the bridge passes every one.
bool same_signature(std::string_view one, std::string_view other);

// The first function of a task that the loaded scripts have, with all that follow it. Null when there is none.
const TaskFunction* usable_function(ScriptBridge& bridge, const BridgeSettings& settings, std::string_view task);

// Calls it. When the scripts have none, "script.wanted" is published (the facts, and the text task), so a script
// callback can do the job in its own thread; the status is then no_function. The functions that follow it are called
// while each gives something; `result` is what the last one gave.
ScriptStatus run_task(ScriptBridge& bridge, const BridgeSettings& settings, Kernel& kernel, const Registry& registry,
                      std::string_view task, const Event& facts, ScriptValue* result, std::string* used,
                      std::string& error);

// What the plugin's own script mod has to tell, in order: scripts leave events there because they cannot name a function
// of the plugin. Runs the tasks events.next, events.source and events.subject. `publish` takes each as a table with the
// members a callback gets.
void fetch_events(ScriptBridge& bridge, const std::function<bool(const Value&, std::string&)>& publish,
                  std::vector<std::string>& problems);

struct ScriptBridgeEntries
{
    ScriptBridge* bridge = nullptr;
    const BridgeSettings* settings = nullptr;
    Kernel* kernel = nullptr;
    ScriptKeys* keys = nullptr;
    const Callbacks* callbacks = nullptr;
    const Dispatcher* dispatcher = nullptr;
    std::function<Value()> vms;     // VM name to whether it runs
    std::function<Value()> natives; // the names of all natives
};

// False with the first refused entry in `error`. What `parts` points to must outlive the registry's entries.
bool register_script_bridge(Registry& registry, const ScriptBridgeEntries& parts, std::string& error);
} // namespace npci
