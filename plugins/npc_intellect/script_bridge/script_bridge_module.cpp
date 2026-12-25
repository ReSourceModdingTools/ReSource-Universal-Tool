// Module `script_bridge`: the plugin in the game's server, client and UI scripts. It gives each VM the few functions
// of dispatch_core.hpp, which reach everything any module registers, hands events to script functions that asked for
// them, and lets the other modules call functions the server's scripts already have. It adds no script.
// The server's scripts run on the thread of the bus, so their callbacks are called right away. The client's and the
// UI's scripts run on the game's main thread: their events wait for the frame of the UI VM, and what they change
// waits for the server tick when script-bridge.json says so.
#include "../core/module.hpp"
#include "../plugin.hpp"
#include "dispatch_core.hpp"
#include "game_vm.hpp"
#include "script_bridge_api.hpp"
#include "script_entries.hpp"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <exception>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace npci
{
namespace
{
constexpr char kSettingsFile[] = "script-bridge.json";
constexpr char kFrameSite[] = "ui_vm_frame";

using FrameFn = void (*)(void*, void*, void*, void*);
FrameFn g_frame = nullptr;

struct Native
{
    std::optional<Operation> operation; // else a function another module offers
    std::function<void(ScriptCall&)> run;
    std::string name, help, returns, parameters;
    void* entry = nullptr;                // what the VM calls
    std::map<VmKind, NativeBinding> held; // the VM keeps a pointer to it
};

long run_native(void* v, Native* native);

// A native gets nothing but the script stack, so each one has its own few bytes of code that add which native it is.
// That way there can be any number of them.
void* make_entry(Native* native)
{
    unsigned char code[22] = {0x48, 0xba, 0, 0, 0, 0, 0, 0, 0, 0,  // mov rdx, native
                              0x48, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0,  // mov rax, run_native
                              0xff, 0xe0};                         // jmp rax
    long (*const target)(void*, Native*) = &run_native;
    std::memcpy(code + 2, &native, sizeof(native));
    std::memcpy(code + 12, &target, sizeof(target));
    void* const memory = VirtualAlloc(nullptr, sizeof(code), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!memory)
        return nullptr;
    std::memcpy(memory, code, sizeof(code));
    DWORD before = 0;
    if (!VirtualProtect(memory, sizeof(code), PAGE_EXECUTE_READ, &before))
    {
        VirtualFree(memory, 0, MEM_RELEASE);
        return nullptr;
    }
    FlushInstructionCache(GetCurrentProcess(), memory, sizeof(code));
    return memory;
}

bool is_name(std::string_view name)
{
    const auto letter = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; };
    return !name.empty() && letter(name.front()) &&
           std::all_of(name.begin(), name.end(), [&](char c) { return letter(c) || (c >= '0' && c <= '9'); });
}

// The arguments of a native another module offers. Place 1 of a script stack is the caller's own scope.
class StackCall final : public ScriptCall
{
  public:
    explicit StackCall(GameStack& stack) : stack_(stack), count_(stack.top() - 1)
    {
    }
    int count() const override
    {
        return count_;
    }
    bool boolean(int index, bool& out) const override
    {
        if (type(index) != StackType::boolean)
            return false;
        out = stack_.boolean(index + 2);
        return true;
    }
    bool number(int index, double& out) const override
    {
        if (type(index) == StackType::integer)
            out = stack_.integer(index + 2);
        else if (type(index) == StackType::number)
            out = static_cast<double>(stack_.number(index + 2));
        else
            return false;
        return true;
    }
    bool text(int index, std::string& out) const override
    {
        if (type(index) != StackType::text)
            return false;
        out = stack_.text(index + 2);
        return true;
    }
    bool vector(int index, Vec3& out) const override
    {
        if (type(index) != StackType::vector)
            return false;
        out = stack_.vector(index + 2);
        return true;
    }
    bool entity(int index, Handle& out) const override
    {
        return type(index) == StackType::entity && stack_.entity(index + 2, out);
    }
    void result(const ScriptValue& value) override
    {
        answer = to_value(value);
        answered = true;
    }
    void fail(std::string_view message) override
    {
        error = message.empty() ? std::string("the plugin refused the call") : std::string(message);
    }

    Value answer;
    bool answered = false;
    std::string error;

  private:
    StackType type(int index) const
    {
        return index >= 0 && index < count_ ? stack_.type(index + 2) : StackType::other;
    }
    GameStack& stack_;
    int count_;
};

class ScriptBridgeModule final : public Module, public ScriptBridge
{
  public:
    bool load(Host& host) override
    {
        host_ = &host;
        std::string problem;
        if (!vms_.load(host, problem))
        {
            plugin::warn("script_bridge: scripts cannot use the plugin: %s", problem.c_str());
            return false;
        }
        callbacks_ = std::make_unique<Callbacks>(host.kernel());
        SettingsAccess settings;
        settings.get = [&host](const std::string& file, std::string_view pointer, Value& out) {
            return host.setting(file, pointer, out);
        };
        settings.set = [&host](const std::string& file, std::string_view pointer, const Value& value,
                               std::string& error) { return host.set_setting(file, pointer, value, error); };
        settings.all = [&host] { return host.settings(); };
        dispatcher_ = std::make_unique<Dispatcher>(host.registry(), host.kernel(), std::move(settings),
                                                   [this](double number) { return vms_.entity_of(number); });
        ScriptBridgeEntries parts;
        parts.bridge = this;
        parts.settings = &settings_;
        parts.kernel = &host.kernel();
        parts.keys = &keys_;
        parts.callbacks = callbacks_.get();
        parts.dispatcher = dispatcher_.get();
        parts.vms = [this] {
            Value out = Value::object();
            for (const VmKind kind : kVmKinds)
                out.set(vm_name(kind), Value::flag(vms_.running(kind) != nullptr));
            return out;
        };
        parts.natives = [this] {
            Value out = Value::array();
            for (const std::unique_ptr<Native>& native : natives_)
                out.add(Value::str(native->name));
            return out;
        };
        if (!register_script_bridge(host.registry(), parts, problem))
            plugin::warn("registry: %s", problem.c_str());

        for (const OperationDoc& row : operations())
        {
            auto native = std::make_unique<Native>();
            native->operation = row.operation;
            native->name = row.name;
            native->help = row.help;
            native->returns = row.returns;
            native->parameters = row.parameters;
            add(std::move(native));
        }
        frames_ = host.subscribe(kFrameSite, reinterpret_cast<void*>(&on_frame), reinterpret_cast<void**>(&g_frame));
        if (!frames_)
            plugin::warn("script_bridge: client and UI scripts cannot listen to events in this game build");
        host.provide("script_bridge", static_cast<ScriptBridge*>(this));
        // Script VMs keep pointers to the natives and offer no way to take them back.
        plugin::keep_loaded();
        plugin::add_callback(plugin::Callback::server_script_functions, "NpcIntellect server", &on_server_vm);
        plugin::add_callback(plugin::Callback::client_script_functions, "NpcIntellect client", &on_client_vm);
        plugin::add_callback(plugin::Callback::ui_script_functions, "NpcIntellect ui", &on_ui_vm);
        loaded_ = true;
        return true;
    }

    void unload() override
    {
        // Only the lists: a script function belongs to its VM, which may be gone by now.
        for (const VmKind kind : kVmKinds)
            callbacks_->drop(vm_name(kind));
        dispatcher_->clear();
        functions_.clear();
        keys_.clear();
        loaded_ = false;
    }

    void configure(Host& host) override
    {
        std::string text_in;
        bool changed = false;
        if (!host.data(kSettingsFile, text_in, changed))
        {
            if (!missing_logged_)
                plugin::warn("script_bridge: %s is missing, scripts may do nothing", kSettingsFile);
            missing_logged_ = true;
            return;
        }
        if (!changed)
            return;
        Problems problems;
        BridgeSettings settings;
        if (read_bridge_settings(text_in, settings, problems))
            settings_ = std::move(settings);
        for (const std::string& problem : problems)
            plugin::warn("%s", problem.c_str());
    }

    void removed(void* npc) override
    {
        const Field* const handle = host_->build().field("entity.handle");
        if (npc && handle && handle->size == 4)
            keys_.forget(read<std::uint32_t>(npc, handle->at));
    }

    void tick(Host&, double) override
    {
        server_runs_ = vms_.running(VmKind::server) != nullptr;
        std::vector<std::string> problems;
        dispatcher_->run_waiting(problems);
        for (const std::string& problem : problems)
            plugin::warn("script_bridge: a change a script asked for failed: %s", problem.c_str());
    }

    void intake(Host&, double) override
    {
        server_runs_ = vms_.running(VmKind::server) != nullptr;
        std::vector<std::string> problems;
        fetch_events(
            *this,
            [this](const Value& event, std::string& error) {
                Value ignored;
                return dispatcher_->run(Operation::publish, rights(VmKind::server), {event}, ignored, error);
            },
            problems);
        for (const std::string& problem : problems)
            plugin::warn("script_bridge: %s", problem.c_str());
    }

    void event(Host&, const Event& event) override
    {
        if (!settings_.enabled)
            return;
        for (const VmKind kind : {VmKind::client, VmKind::ui})
        {
            bool& ran = ran_[static_cast<std::size_t>(kind)];
            const bool runs = vms_.running(kind) != nullptr;
            // A VM that is still starting may listen already. One that ended would never take what waits for it.
            if (ran && !runs)
                callbacks_->drop(vm_name(kind));
            else
                callbacks_->queue(vm_name(kind), rights(kind), event);
            ran = ran || runs;
        }
        if (vms_.running(VmKind::server))
            hand_to(VmKind::server, event);
    }

    // ScriptBridge
    bool ready() const override
    {
        return loaded_ && settings_.enabled && vms_.can_call_server();
    }

    bool has_function(std::string_view name, std::string_view signature) override
    {
        return function(name, signature) != nullptr;
    }

    ScriptStatus call(std::string_view name, std::string_view signature, const std::vector<ScriptValue>& args,
                      ScriptValue* result) override
    {
        if (!ready())
            return ScriptStatus::not_ready;
        void* const found = function(name, signature);
        return found ? vms_.call(found, args, result) : ScriptStatus::no_function;
    }

    bool can_run(std::string_view task) override
    {
        return ready() && usable_function(*this, settings_, task) != nullptr;
    }

    ScriptStatus run(std::string_view task, const Event& facts, ScriptValue* result, std::string* used) override
    {
        std::string error;
        const ScriptStatus status =
            run_task(*this, settings_, host_->kernel(), host_->registry(), task, facts, result, used, error);
        if (status == ScriptStatus::bad_argument || status == ScriptStatus::failed)
            plugin::warn("script_bridge: task %s: %s", std::string(task).c_str(), error.c_str());
        return status;
    }

    bool add_native(const NativeSpec& spec, std::function<void(ScriptCall&)> run) override
    {
        if (!run)
        {
            plugin::warn("script_bridge: native %s does nothing", spec.name.c_str());
            return false;
        }
        auto native = std::make_unique<Native>();
        native->run = std::move(run);
        native->name = spec.name;
        native->help = spec.help;
        native->returns = spec.returns;
        native->parameters = spec.parameters;
        return add(std::move(native));
    }

    bool key(Handle entity, std::string_view name, std::string& out) override
    {
        return keys_.get(entity, name, out) || vms_.map_key(host_->entity(entity), std::string(name), out);
    }

    // What a script called. The value for it is pushed, or the text of a script error is returned.
    std::string answer(void* v, Native& native, bool& pushed)
    {
        pushed = false;
        VmKind kind = VmKind::server;
        if (!plugin::active() || !loaded_ || !vms_.kind_of(v, kind))
            return "the plugin is not running";
        bool numbers = false;
        {
            const auto lock = host_->guard();
            if (!settings_.enabled)
                return "the script bridge is switched off in script-bridge.json";
            numbers = rights(kind).entity_numbers;
        }
        GameStack stack(vms_, kind, v);
        Value out;
        std::string error;
        if (!native.operation)
        {
            StackCall call(stack);
            {
                const auto lock = host_->guard();
                native.run(call);
            }
            if (!call.error.empty())
                return call.error;
            out = std::move(call.answer);
            pushed = call.answered || native.returns != "void";
        }
        else
        {
            std::vector<Value> args;
            const bool listens = *native.operation == Operation::listen;
            for (int at = 2; at <= (listens ? std::min(2, stack.top()) : stack.top()); ++at)
            {
                Value value;
                if (!read_value(stack, at, value, error))
                    return error;
                args.push_back(std::move(value));
            }
            const auto lock = host_->guard();
            if (listens)
                listen(kind, v, args, out, error);
            else if (*native.operation == Operation::unlisten)
                unlisten(kind, args, out, error);
            else
                dispatcher_->run(*native.operation, rights(kind), args, out, error);
            if (!error.empty())
                return error;
            pushed = native.returns != "void";
        }
        if (pushed)
            push_value(stack, out, numbers, vms_.number_mask());
        return {};
    }

    void raise(void* v, const std::string& error)
    {
        VmKind kind = VmKind::server;
        vms_.api().RaiseError(v, "%s", error.c_str());
        if (vms_.kind_of(v, kind))
            vms_.api().ThrowError(vm_of_[static_cast<std::size_t>(kind)], v);
    }

    void vm_started(VmKind kind, void* vm)
    {
        if (!plugin::active() || !loaded_ || !vm)
            return;
        const auto lock = host_->guard();
        // The functions the last VM of this kind lent went with it.
        callbacks_->drop(vm_name(kind));
        vms_.started(kind, vm);
        vm_of_[static_cast<std::size_t>(kind)] = vm;
        ran_[static_cast<std::size_t>(kind)] = false;
        if (kind == VmKind::server)
        {
            functions_.clear();
            missing_functions_.clear();
            keys_.clear();
            dispatcher_->clear();
            server_runs_ = false;
        }
        std::string hidden;
        for (const std::unique_ptr<Native>& native : natives_)
        {
            // What other modules offer touches the server's game, so only the server's scripts get it.
            if (!native->operation && kind != VmKind::server)
                continue;
            NativeBinding& binding = native->held[kind];
            binding = NativeBinding{};
            binding.script_name = native->name.c_str();
            binding.native_name = native->name.c_str();
            binding.help = native->help.c_str();
            binding.returns = native->returns.c_str();
            binding.parameters = native->parameters.c_str();
            binding.function = native->entry;
            if (vms_.api().RegisterFunction(vm, &binding, true) < 0)
                plugin::warn("script_bridge: the %s scripts did not take %s", vm_name(kind), native->name.c_str());
            else if (vms_.can_publish() && !vms_.publish_native(vm, native->name))
                hidden += (hidden.empty() ? "" : ", ") + native->name;
        }
        if (!hidden.empty())
            plugin::warn("script_bridge: a test for these functions fails in the %s scripts: %s", vm_name(kind),
                         hidden.c_str());
    }

    // The frame of the UI VM, on the thread of the client's and the UI's scripts. The plugin's lock is not held while
    // a script runs here: the server's thread may be waiting for this one with the lock in its hand.
    bool each_frame(std::function<void()> run) override
    {
        if (frames_)
            each_frame_.push_back(std::move(run));
        return frames_;
    }

    void frame()
    {
        if (!plugin::active() || !loaded_)
            return;
        for (const std::function<void()>& run : each_frame_)
            run();
        for (const VmKind kind : {VmKind::client, VmKind::ui})
        {
            if (!vms_.running(kind))
                continue;
            std::vector<Event> events;
            {
                const auto lock = host_->guard();
                events = callbacks_->take(vm_name(kind));
            }
            for (const Event& event : events)
                hand_to(kind, event);
        }
    }

  private:
    static void on_server_vm(void* vm);
    static void on_client_vm(void* vm);
    static void on_ui_vm(void* vm);
    static void on_frame(void* a, void* b, void* c, void* d);

    const VmRights& rights(VmKind kind) const
    {
        static const VmRights none;
        const auto held = settings_.vms.find(std::string_view(vm_name(kind)));
        return held == settings_.vms.end() ? none : held->second;
    }

    bool add(std::unique_ptr<Native> native)
    {
        const bool taken = std::any_of(natives_.begin(), natives_.end(), [&](const std::unique_ptr<Native>& held) {
            return held->name == native->name;
        });
        if (taken || !is_name(native->name))
        {
            plugin::warn("script_bridge: a native cannot be called %s: %s", native->name.c_str(),
                         taken ? "the name is taken" : "that is not a name in a script");
            return false;
        }
        native->entry = make_entry(native.get());
        if (!native->entry)
        {
            plugin::warn("script_bridge: there is no memory for the native %s", native->name.c_str());
            return false;
        }
        natives_.push_back(std::move(native));
        return true;
    }

    void* function(std::string_view name, std::string_view signature)
    {
        if (!vms_.can_call_server())
            return nullptr;
        std::string id = std::string(name) + "\n" + std::string(signature);
        if (const auto known = functions_.find(id); known != functions_.end())
            return known->second;
        if (missing_functions_.count(id))
            return nullptr;
        std::string other;
        void* const found = vms_.find_function(name, signature, other);
        if (found)
            functions_.emplace(std::move(id), found);
        else if (server_runs_)
        {
            // Once the server ticks its scripts are complete, so a function that is not there stays missing.
            if (!other.empty())
                plugin::warn("script_bridge: %s is \"%s\" in the loaded scripts and is not called, wanted \"%s\"",
                             std::string(name).c_str(), other.c_str(), std::string(signature).c_str());
            missing_functions_.insert(std::move(id));
        }
        return found;
    }

    void listen(VmKind kind, void* v, const std::vector<Value>& args, Value& out, std::string& error)
    {
        if (args.empty() || args[0].kind != Value::Kind::text)
        {
            error = "pattern is a string";
            return;
        }
        if (kind != VmKind::server && !frames_)
        {
            error = "this game build cannot hand events to client and UI scripts";
            return;
        }
        void* const kept = vms_.keep_function(kind, v, 3);
        if (!kept)
        {
            error = "callback is a function that takes 1 table";
            return;
        }
        const int id = callbacks_->add(vm_name(kind), rights(kind), args[0].text, kept, error);
        if (id == 0)
            vms_.release(kind, kept);
        out = Value::num(id);
    }

    void unlisten(VmKind kind, const std::vector<Value>& args, Value& out, std::string& error)
    {
        if (args.empty() || args[0].kind != Value::Kind::number)
        {
            error = "id is what NpcIntellect_Listen returned";
            return;
        }
        void* const kept = callbacks_->remove(vm_name(kind), static_cast<int>(args[0].number));
        vms_.release(kind, kept);
        out = Value::flag(kept != nullptr);
    }

    void hand_to(VmKind kind, const Event& event)
    {
        std::vector<Callbacks::Row> rows;
        bool numbers = false, keep_failing = false;
        {
            const auto lock = host_->guard();
            rows = callbacks_->matching(vm_name(kind), rights(kind), event.kind);
            numbers = rights(kind).entity_numbers;
            keep_failing = settings_.keep_failing_callbacks;
        }
        if (rows.empty())
            return;
        const Value value = to_value(event);
        for (const Callbacks::Row& row : rows)
        {
            {
                // A callback before this one may have taken it off the list.
                const auto lock = host_->guard();
                if (!callbacks_->has(row.id))
                    continue;
            }
            if (vms_.call_back(kind, row.function, value, numbers) || keep_failing)
                continue;
            const auto lock = host_->guard();
            // The script itself may have ended it before it failed; then it was given back already.
            if (void* const kept = callbacks_->remove(vm_name(kind), row.id))
            {
                vms_.release(kind, kept);
                plugin::warn("script_bridge: a %s script failed on %s and is not called for %s any more",
                             vm_name(kind), event.kind.c_str(), row.pattern.empty() ? "*" : row.pattern.c_str());
            }
        }
    }

    Host* host_ = nullptr;
    GameVms vms_;
    void* vm_of_[kVmKinds.size()] = {};
    bool ran_[kVmKinds.size()] = {}; // the game was seen running the VM that started last
    BridgeSettings settings_;
    ScriptKeys keys_;
    std::unique_ptr<Callbacks> callbacks_;
    std::unique_ptr<Dispatcher> dispatcher_;
    std::vector<std::unique_ptr<Native>> natives_; // never shrinks: script VMs point into it
    std::map<std::string, void*, std::less<>> functions_;
    std::set<std::string, std::less<>> missing_functions_;
    bool frames_ = false;
    std::vector<std::function<void()>> each_frame_;
    bool server_runs_ = false;
    bool loaded_ = false;
    bool missing_logged_ = false;
};

ScriptBridgeModule& bridge()
{
    static ScriptBridgeModule module;
    return module;
}

void ScriptBridgeModule::on_server_vm(void* vm)
{
    bridge().vm_started(VmKind::server, vm);
}

void ScriptBridgeModule::on_client_vm(void* vm)
{
    bridge().vm_started(VmKind::client, vm);
}

void ScriptBridgeModule::on_ui_vm(void* vm)
{
    bridge().vm_started(VmKind::ui, vm);
}

void ScriptBridgeModule::on_frame(void* a, void* b, void* c, void* d)
{
    g_frame(a, b, c, d);
    bridge().frame();
}

long run_native(void* v, Native* native)
{
    bool pushed = false;
    std::string error;
    try
    {
        error = bridge().answer(v, *native, pushed);
    }
    catch (const std::exception& problem)
    {
        error = problem.what();
        if (error.empty())
            error = "the plugin failed";
    }
    if (error.empty())
        return pushed ? 1 : 0;
    bridge().raise(v, error);
    return -1;
}
} // namespace

Module* script_bridge_module()
{
    return &bridge();
}
} // namespace npci
