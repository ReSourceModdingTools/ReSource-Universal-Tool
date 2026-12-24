// Everything a script can ask of the plugin, as plain functions: a name and values in, a value out. The natives of
// the game's VMs are a thin layer over this. A new module, property or setting needs nothing here. Engine-free.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "../kernel/kernel.hpp"
#include "../kernel/registry.hpp"
#include "bridge_settings.hpp"

namespace npci
{
enum class Operation
{
    get,
    set,
    call,
    snapshot,
    describe,
    get_setting,
    set_setting,
    settings,
    publish,
    listen, // takes a script function, so the glue answers it with Callbacks
    unlisten
};

struct OperationDoc
{
    Operation operation;
    const char* name; // of the native
    const char* returns;
    const char* parameters;
    const char* help;
};

const std::vector<OperationDoc>& operations();

// The data files, reached through the core.
struct SettingsAccess
{
    std::function<bool(const std::string& file, std::string_view pointer, Value& out)> get;
    std::function<bool(const std::string& file, std::string_view pointer, const Value& value, std::string& error)> set;
    std::function<Value()> all;
};

class Dispatcher
{
  public:
    // `entity_of` turns an entity number into a handle, for a VM that has no entities.
    Dispatcher(Registry& registry, Kernel& kernel, SettingsAccess settings, std::function<Handle(double)> entity_of);

    // The arguments in the order of the native. False with the text for the script error.
    bool run(Operation operation, const VmRights& vm, const std::vector<Value>& args, Value& out, std::string& error);

    // What VMs that must wait for the server tick have changed since the last call. Each problem is 1 line.
    void run_waiting(std::vector<std::string>& problems);
    std::size_t waiting() const;
    void clear();

  private:
    struct Waiting
    {
        Operation operation = Operation::set;
        std::string name;
        std::uint64_t who = 0;
        Value value;
    };

    bool who_of(const VmRights& vm, const std::string& name, Scope scope, const Value& given, std::uint64_t& out,
                std::string& error) const;
    void entities_from_numbers(const std::vector<Param>& params, Value& args) const;
    bool change(const Waiting& row, Value& out, std::string& error);
    bool change_or_wait(const VmRights& vm, Waiting row, Value& out, std::string& error);

    Registry& registry_;
    Kernel& kernel_;
    SettingsAccess settings_;
    std::function<Handle(double)> entity_of_;
    std::vector<Waiting> waiting_;
};

// The script functions that want events. `function` is whatever the glue keeps of a script function.
class Callbacks
{
  public:
    struct Row
    {
        int id = 0;
        std::string vm;
        std::string pattern; // empty: every kind
        void* function = nullptr;
    };

    explicit Callbacks(Kernel& kernel);

    // 0 with the reason in `error` when the VM may not hear the kind. The function then stays the caller's.
    int add(std::string_view vm, const VmRights& rights, std::string_view pattern, void* function, std::string& error);
    // The function, to be given back to the VM. Null when the VM has no such callback.
    void* remove(std::string_view vm, int id);
    // The VM is gone, and its functions with it.
    void drop(std::string_view vm);
    bool has(int id) const;
    // In the order they were added. A copy, because a callback may add or remove callbacks.
    std::vector<Row> matching(std::string_view vm, const VmRights& rights, std::string_view kind) const;
    const std::vector<Row>& rows() const;

    // For a VM that runs on another thread than the bus: events wait until that VM's own frame.
    void queue(std::string_view vm, const VmRights& rights, const Event& event);
    std::vector<Event> take(std::string_view vm);
    std::size_t queued() const;

  private:
    Kernel& kernel_;
    std::vector<Row> rows_;
    std::map<std::string, std::vector<Event>, std::less<>> queues_;
    int next_ = 1;
};
} // namespace npci
