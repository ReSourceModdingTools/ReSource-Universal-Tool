#include "pluginsystem/ipluginsystem.h"
#include "vscript/languages/squirrel_re/vsquirrel.h"
#include "vscript/languages/squirrel_re/vsquirrel_bridge.h"
#include "registry.h"
#include "events.h"
#include "replication.h"
#include "native_channel.h"
#include "sdk_adapter.h"
#include "foundation/plugin_output.hpp"
#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <thread>
#include <chrono>
class CServer;
class CClient;
struct user_creds_s;

namespace resource::net::sdk {
namespace {
IPluginSystem* plugins{};
ISquirrelVMBridge* bridge{};
std::atomic_bool active{false};
std::atomic_uint pendingConnections{0};
std::recursive_mutex stateMutex;
EventQueue eventQueues[2];
bool installedOnce = false;
struct NativePeer { std::uint64_t connection, nonce; std::unique_ptr<replication::Peer> state; };
struct Changed { std::string name; std::uint32_t entity{}, oldBits{}, newBits{}; };
struct State {
    CSquirrelVM* owner{}; std::thread::id thread; Registry registry; bool defining = false; Event lastEvent;
    std::unique_ptr<replication::Schema> schema;
    std::unique_ptr<replication::Server> server;
    std::unique_ptr<replication::Client> client;
    std::map<std::uint32_t, NativePeer> peers;
    std::map<replication::Key, Changed> changes;
    Changed lastChange;
    std::uint64_t fingerprint{}, epoch{}, connection{}, nonce{};
    std::chrono::steady_clock::time_point lastHello{};
    std::string status;
};
std::atomic_uint64_t epochCounter{GetTickCount64()};
std::map<int, std::unique_ptr<State>> states;
State& Current(HSQUIRRELVM vm) {
    if (!active || !vm || !vm->_sharedstate) throw std::runtime_error("plugin unavailable");
    auto* script = vm->_sharedstate->GetScriptVM();
    if (!script || (script->GetContext() != SQCONTEXT::SERVER && script->GetContext() != SQCONTEXT::CLIENT))
        throw std::runtime_error("server/client gameplay VM required");
    auto it = states.find(int(script->GetContext()));
    if (it == states.end()) throw std::runtime_error("no state registered for this VM context");
    if (it->second->owner != script) throw std::runtime_error("VM generation mismatch (stale VM)");
    // The engine registers script functions during level load and later runs the same VM on its frame thread,
    // so OS-thread pinning rejected normal calls (observed 2026-12-11). Calls are serialized by stateMutex
    // (held by Guard) and the engine never runs one VM on two threads at once; record the latest thread only.
    it->second->thread = std::this_thread::get_id();
    return *it->second;
}
std::string Text(HSQUIRRELVM vm, int n) {
    const SQChar* s{};
    if (SQ_FAILED(bridge->StackGetString(vm, n, &s)) || !s) throw std::invalid_argument("string required");
    const auto len = strnlen_s(s, 49);
    if (len > 48 || !len) throw std::invalid_argument("name length must be 1..48");
    return std::string(s, len);
}
SQInteger Integer(HSQUIRRELVM vm, int n) {
    SQInteger v{};
    if (SQ_FAILED(bridge->StackGetInteger(vm, n, &v))) throw std::invalid_argument("integer required");
    return v;
}
SQFloat Float(HSQUIRRELVM vm, int n) {
    SQFloat v{};
    if (SQ_FAILED(bridge->StackGetFloat(vm, n, &v))) throw std::invalid_argument("float required");
    return v;
}
SQRESULT Error(HSQUIRRELVM vm, const char* message) {
    bridge->RaiseError(vm, "ResourceRuntime: %s", message);
    bridge->ThrowError(vm->_sharedstate->GetScriptVM(), vm);
    return SQ_ERROR;
}
template<class Fn> SQRESULT Guard(HSQUIRRELVM vm, Fn fn) {
    std::lock_guard lock(stateMutex);
    try { auto& state = Current(vm); return fn(state); }
    catch (const std::exception& e) { return Error(vm, e.what()); }
}
SQRESULT Begin(HSQUIRRELVM vm) { return Guard(vm, [&](State& s) { s.registry.Begin(); return SQ_OK; }); }
SQRESULT End(HSQUIRRELVM vm) { return Guard(vm, [&](State& s) {
    s.registry.End(); s.fingerprint = std::stoull(s.registry.Fingerprint(), nullptr, 16);
    s.schema = std::make_unique<replication::Schema>(s.registry.Definitions());
    if (s.owner->GetContext() == SQCONTEXT::SERVER) {
        s.epoch = ++epochCounter; s.server = std::make_unique<replication::Server>(*s.schema);
    } else { s.nonce = ++epochCounter; s.client = std::make_unique<replication::Client>(*s.schema, s.fingerprint, s.nonce); }
    return SQ_OK;
}); }
template<bool Int> SQRESULT Define(HSQUIRRELVM vm) {
    return Guard(vm, [&](State& s) {
        if (s.defining) throw std::runtime_error("recursive schema registration");
        const auto name = Text(vm, 2);
        const auto scope = Integer(vm, 3);
        const auto variant = Integer(vm, 7);
        if (scope < 0 || scope > 2 || variant < 0 || variant > 1) throw std::invalid_argument("invalid scope/type");
        Definition d{name, Int ? (variant ? Kind::BigInt : Kind::Int) : (variant ? Kind::Time : Kind::Float),
            Scope(scope), Int ? double(Integer(vm, 4)) : double(Float(vm, 4)),
            Int ? double(Integer(vm, 5)) : double(Float(vm, 5)), Int ? double(Integer(vm, 6)) : double(Float(vm, 6))};
        s.registry.Check(d);
        const auto code = InstallCode(d);
        s.defining = true;
        // Run uses the same gameplay VM and its compiler. No worker thread calls into Squirrel.
        const bool ok = bridge->Run(s.owner, code.c_str());
        s.defining = false;
        if (!ok) { s.registry.Fail(); throw std::runtime_error("engine registration/accessor installation failed; restart map after correcting schema"); }
        s.registry.Commit(d);
        bridge->StackPushBool(vm, true);
        return SQ_OK;
    });
}
template<bool Int> SQRESULT Validate(HSQUIRRELVM vm) {
    return Guard(vm, [&](State& s) {
        const auto& d = s.registry.Find(Text(vm, 2));
        if (Int != (d.kind == Kind::Int || d.kind == Kind::BigInt)) throw std::invalid_argument("setter type mismatch");
        Registry::CheckValue(d, Int ? double(Integer(vm, 3)) : double(Float(vm, 3)));
        return SQ_OK;
    });
}
SQRESULT Encode(HSQUIRRELVM vm) { return Guard(vm, [&](State&) { bridge->StackPushInteger(vm, EncodeFloat(Float(vm, 2))); return SQ_OK; }); }
SQRESULT Decode(HSQUIRRELVM vm) { return Guard(vm, [&](State&) {
    const auto value = Integer(vm, 2);
    if (value < INT32_MIN || value > INT32_MAX) throw std::invalid_argument("float bits exceed int32");
    bridge->StackPushFloat(vm, DecodeFloat(static_cast<std::int32_t>(value))); return SQ_OK;
}); }
SQRESULT Schema(HSQUIRRELVM vm) { return Guard(vm, [&](State& s) {
    const auto hash = s.registry.Fingerprint(); bridge->StackPushString(vm, hash.c_str(), static_cast<SQInteger>(hash.size())); return SQ_OK;
}); }
replication::Key Key(State& s, HSQUIRRELVM vm) {
    const auto name = Text(vm, 2);
    return {s.registry.Index(name), static_cast<std::uint32_t>(Integer(vm, 3))};
}
double Read(State& s, replication::Key key) {
    if (s.server) return s.server->Get(key);
    if (s.client) return s.client->Get(key);
    throw std::runtime_error("native schema is not finalized");
}
template<bool Int> SQRESULT GetValue(HSQUIRRELVM vm) { return Guard(vm, [&](State& s) {
    const auto key = Key(s, vm); const auto& d = s.registry.Definitions().at(key.field);
    if (Int != (d.kind == Kind::Int || d.kind == Kind::BigInt)) throw std::invalid_argument("getter type mismatch");
    const auto value = Read(s, key);
    if constexpr (Int) bridge->StackPushInteger(vm, static_cast<SQInteger>(value));
    else bridge->StackPushFloat(vm, static_cast<SQFloat>(value));
    return SQ_OK;
}); }
template<bool Int> SQRESULT SetValue(HSQUIRRELVM vm) { return Guard(vm, [&](State& s) {
    if (!s.server) throw std::runtime_error("native replicated writes are server-only");
    const auto key = Key(s, vm); const auto& d = s.registry.Definitions().at(key.field);
    if (Int != (d.kind == Kind::Int || d.kind == Kind::BigInt)) throw std::invalid_argument("setter type mismatch");
    const auto value = Int ? double(Integer(vm, 4)) : double(Float(vm, 4));
    bridge->StackPushBool(vm, s.server->Set(key, value)); return SQ_OK;
}); }
SQRESULT AssignOwner(HSQUIRRELVM vm) { return Guard(vm, [&](State& s) {
    if (!s.server) throw std::runtime_error("owner assignment is server-only");
    const auto peer = Integer(vm, 3);
    if (peer < 0 || peer > 128) throw std::invalid_argument("owner must be a player entity index or zero to clear");
    const auto entity = static_cast<std::uint32_t>(Integer(vm, 2));
    if (peer) s.server->Owner(entity, static_cast<std::uint32_t>(peer)); else s.server->ClearOwner(entity);
    return SQ_OK;
}); }
SQRESULT Forget(HSQUIRRELVM vm) { return Guard(vm, [&](State& s) {
    if (!s.server) throw std::runtime_error("entity removal is server-only");
    s.server->Forget(static_cast<std::uint32_t>(Integer(vm, 2))); return SQ_OK;
}); }
SQRESULT Ready(HSQUIRRELVM vm) { return Guard(vm, [&](State& s) {
    bridge->StackPushBool(vm, s.server != nullptr || (s.client && s.client->Ready())); return SQ_OK;
}); }
SQRESULT Status(HSQUIRRELVM vm) { return Guard(vm, [&](State& s) {
    const auto text = std::string(channel::Profile()) + (s.status.empty() ? "" : ": " + s.status);
    bridge->StackPushString(vm, text.c_str(), static_cast<SQInteger>(text.size())); return SQ_OK;
}); }
SQRESULT Tick(HSQUIRRELVM vm) { return Guard(vm, [&](State& s) {
    const bool server = s.owner->GetContext() == SQCONTEXT::SERVER;
    if (!s.schema) throw std::runtime_error("native schema must be finalized before networking");
    if (!server) {
        channel::AttachClient(); const auto connection = channel::ClientConnection();
        if (connection != s.connection) {
            s.connection = connection; s.nonce = ++epochCounter;
            s.client = std::make_unique<replication::Client>(*s.schema, s.fingerprint, s.nonce);
            s.changes.clear(); s.lastHello = {};
        }
        const auto now = std::chrono::steady_clock::now();
        if (connection && now - s.lastHello >= std::chrono::seconds(1)) {
            std::array<std::uint8_t, 20> hello{'R', 'S', 'H', '2'};
            for (unsigned i = 0; i < 8; ++i) hello[4 + i] = std::uint8_t(s.fingerprint >> (8 * i));
            for (unsigned i = 0; i < 8; ++i) hello[12 + i] = std::uint8_t(s.nonce >> (8 * i));
            if (channel::Send(false, 0, connection, hello)) s.lastHello = now;
        }
    }
    channel::Packet packet;
    for (unsigned budget = 0; budget < 64 && channel::Pop(server, packet); ++budget) {
        if (!channel::Alive(server, packet.peer, packet.connection)) continue;
        try {
            if (server) {
                if (packet.bytes.size() != 20 || !std::equal(packet.bytes.begin(), packet.bytes.begin() + 4, "RSH2"))
                    throw std::invalid_argument("client supplied a non-handshake native packet");
                std::uint64_t schema = 0; for (unsigned i = 0; i < 8; ++i) schema |= std::uint64_t(packet.bytes[4 + i]) << (8 * i);
                std::uint64_t nonce = 0; for (unsigned i = 0; i < 8; ++i) nonce |= std::uint64_t(packet.bytes[12 + i]) << (8 * i);
                if (!nonce) throw std::invalid_argument("zero native session nonce");
                if (schema != s.fingerprint) throw std::invalid_argument("client/server native schemas differ");
                const auto existing = s.peers.find(packet.peer);
                if (existing == s.peers.end() || existing->second.connection != packet.connection || existing->second.nonce != nonce)
                    s.peers[packet.peer] = {packet.connection, nonce, std::make_unique<replication::Peer>(packet.peer, s.fingerprint, s.epoch, nonce)};
            } else {
                const auto frame = replication::Decode(packet.bytes);
                std::map<replication::Key, std::uint32_t> old;
                if (frame.reset) for (const auto& [key, cell] : s.client->Cells()) old[key] = cell.bits;
                for (const auto& change : frame.changes) old[change.key] = replication::Bits(s.schema->At(change.key.field), s.client->Get(change.key));
                s.client->Apply(frame);
                for (const auto& [key, previous] : old) {
                    const auto& d = s.schema->At(key.field);
                    const auto bits = replication::Bits(d, s.client->Get(key));
                    if (bits != previous) {
                        if (!s.changes.contains(key) && s.changes.size() >= replication::MaxCells * 2) continue;
                        auto [entry, added] = s.changes.try_emplace(key, Changed{d.name, key.entity, previous, bits});
                        if (!added) {
                            entry->second.newBits = bits;
                            if (entry->second.newBits == entry->second.oldBits) s.changes.erase(entry);
                        }
                    }
                }
            }
            s.status.clear();
        } catch (const std::exception& e) { s.status = e.what(); }
    }
    if (server) for (auto it = s.peers.begin(); it != s.peers.end();) {
        if (!channel::Alive(true, it->first, it->second.connection)) { it = s.peers.erase(it); continue; }
        for (unsigned budget = 0; budget < 2; ++budget) {
            const auto* frame = it->second.state->Prepare(*s.server); if (!frame) break;
            const auto bytes = replication::Encode(*frame);
            if (!channel::Send(true, it->first, it->second.connection, bytes)) break;
            it->second.state->EnqueuedReliably();
        }
        ++it;
    }
    return SQ_OK;
}); }
SQRESULT ChangedName(HSQUIRRELVM vm) { return Guard(vm, [&](State& s) {
    if (s.changes.empty()) s.lastChange = {};
    else { auto entry = s.changes.begin(); s.lastChange = std::move(entry->second); s.changes.erase(entry); }
    bridge->StackPushString(vm, s.lastChange.name.c_str(), static_cast<SQInteger>(s.lastChange.name.size())); return SQ_OK;
}); }
template<unsigned Part> SQRESULT ChangedPart(HSQUIRRELVM vm) { return Guard(vm, [&](State& s) {
    const auto value = Part == 0 ? s.lastChange.entity : Part == 1 ? s.lastChange.oldBits : s.lastChange.newBits;
    bridge->StackPushInteger(vm, std::bit_cast<std::int32_t>(value)); return SQ_OK;
}); }
SQRESULT Poll(HSQUIRRELVM vm) { return Guard(vm, [&](State& s) {
    if (s.owner->GetContext() != SQCONTEXT::SERVER) throw std::runtime_error("server VM required");
    bridge->StackPushInteger(vm, pendingConnections.exchange(0)); return SQ_OK;
}); }
SQRESULT PollEvent(HSQUIRRELVM vm) { return Guard(vm, [&](State& s) {
    auto event = eventQueues[s.owner->GetContext() == SQCONTEXT::SERVER ? 0 : 1].Pop();
    s.lastEvent = event ? std::move(*event) : Event{};
    bridge->StackPushString(vm, s.lastEvent.name.c_str(), static_cast<SQInteger>(s.lastEvent.name.size()));
    return SQ_OK;
}); }
SQRESULT EventInteger(HSQUIRRELVM vm) { return Guard(vm, [&](State& s) { bridge->StackPushInteger(vm, s.lastEvent.integer); return SQ_OK; }); }
SQRESULT EventFloat(HSQUIRRELVM vm) { return Guard(vm, [&](State& s) { bridge->StackPushFloat(vm, s.lastEvent.scalar); return SQ_OK; }); }
struct Native {
    const char* name; const char* result; const char* parameters;
    ScriptFunctionBindingStorageType_t function;
};
Native natives[] = {
    {"ResourceNet_Begin", "void", "", Begin},
    {"ResourceNet_End", "void", "", End},
    {"ResourceNet_DefineInt", "bool", "string name, int scope, int initialValue, int minimum, int maximum, int wide", Define<true>},
    {"ResourceNet_DefineFloat", "bool", "string name, int scope, float initialValue, float minimum, float maximum, int timeValue", Define<false>},
    {"ResourceNet_ValidateInt", "void", "string name, int value", Validate<true>},
    {"ResourceNet_ValidateFloat", "void", "string name, float value", Validate<false>},
    {"ResourceNet_EncodeFloat", "int", "float value", Encode},
    {"ResourceNet_DecodeFloat", "float", "int value", Decode},
    {"ResourceNet_SchemaFingerprint", "string", "", Schema},
    {"ResourceHooks_PollConnections", "int", "", Poll},
    {"ResourceHooks_PollEvent", "string", "", PollEvent},
    {"ResourceHooks_EventInteger", "int", "", EventInteger},
    {"ResourceHooks_EventFloat", "float", "", EventFloat},
    {"ResourceNet_GetInt", "int", "string name, int handle", GetValue<true>},
    {"ResourceNet_GetFloat", "float", "string name, int handle", GetValue<false>},
    {"ResourceNet_SetInt", "bool", "string name, int handle, int value", SetValue<true>},
    {"ResourceNet_SetFloat", "bool", "string name, int handle, float value", SetValue<false>},
    {"ResourceNet_AssignOwner", "void", "int handle, int playerEntityIndex", AssignOwner},
    {"ResourceNet_Forget", "void", "int handle", Forget},
    {"ResourceNet_IsReady", "bool", "", Ready},
    {"ResourceNet_BackendStatus", "string", "", Status},
    {"ResourceNet_Tick", "void", "", Tick},
    {"ResourceNet_ChangedName", "string", "", ChangedName},
    {"ResourceNet_ChangedHandle", "int", "", ChangedPart<0>},
    {"ResourceNet_ChangedOldBits", "int", "", ChangedPart<1>},
    {"ResourceNet_ChangedNewBits", "int", "", ChangedPart<2>},
};
ScriptFunctionBinding_t bindings[2][std::size(natives)];
bool initializedBindings[2]{};
void Register(CSquirrelVM* vm) {
    std::lock_guard lock(stateMutex);
    if (!active || !vm || (vm->GetContext() != SQCONTEXT::SERVER && vm->GetContext() != SQCONTEXT::CLIENT)) return;
    auto state = std::make_unique<State>(); state->owner = vm; state->thread = std::this_thread::get_id();
    states[int(vm->GetContext())] = std::move(state);
    if (vm->GetContext() == SQCONTEXT::SERVER) pendingConnections = 0;
    const unsigned context = vm->GetContext() == SQCONTEXT::SERVER ? 0 : 1;
    eventQueues[context].Clear();
    for (std::size_t i = 0; i < std::size(natives); ++i) {
        auto& n = natives[i];
        auto& binding = bindings[context][i];
        if (!initializedBindings[context])
            binding.Init(n.name, n.name, "ReSource runtime network and event bridge", n.result, n.parameters, false, n.function);
        if (SQ_FAILED(bridge->RegisterFunction(vm, &binding, true))) {
            states[int(vm->GetContext())]->registry.Fail();
            plugin_output::line("script_functions", {{"context", context ? "client" : "server"}, {"registered", i}, {"failed_at", n.name}},
                                "The script function " + std::string(n.name) + " could not be registered");
            return;
        }
    }
    initializedBindings[context] = true;
    plugin_output::line("script_functions", {{"context", context ? "client" : "server"}, {"registered", std::size(natives)}});
}
bool Connected(CServer*, CClient* client, user_creds_s*) {
    if (active && client) {
        const bool attached = channel::AttachServer(client);
        plugin_output::event("client_connected", {{"attached", attached}});
        unsigned value = pendingConnections.load();
        while (value < 1024 && !pendingConnections.compare_exchange_weak(value, value + 1)) {}
    }
    return true; // Observe only; never reject a connection.
}
void Callback(PluginOperation_s::PluginCommand_e action, PluginOperation_s::PluginCallback_e event,
              const char* name, void* fn) {
    PluginOperation_s op{action, event, name, fn}; plugins->RunOperation(&op);
    if (action == PluginOperation_s::PluginCommand_e::PLUGIN_INSTALL_CALLBACK) plugin_output::hook_set(name, fn, "callback");
    else plugin_output::hook_removed(name);
}
void Update(PluginOperation_s::PluginCommand_e action) {
    using E = PluginOperation_s::PluginCallback_e;
    Callback(action, E::OnRegisterServerScriptFunctions, "ResourceRuntime_Server", reinterpret_cast<void*>(Register));
    Callback(action, E::OnRegisterClientScriptFunctions, "ResourceRuntime_Client", reinterpret_cast<void*>(Register));
    Callback(action, E::CServer_ConnectClient, "ResourceRuntime_Connected", reinterpret_cast<void*>(Connected));
}
}
bool Install(IPluginSystem& p, ISquirrelVMBridge& b) {
    if (plugins || installedOnce) {
        plugin_output::warn("The plugin was already started once in this process. Restart the game to start it again");
        return false;
    }
    installedOnce = true;
    plugin_output::value("pending_connections", [] { return std::to_string(pendingConnections.load()); });
    plugins = &p; bridge = &b; active = true;
    Update(PluginOperation_s::PluginCommand_e::PLUGIN_INSTALL_CALLBACK);
    return true;
}
void Remove() {
    if (!plugins) return;
    active = false;
    channel::Stop();
    Update(PluginOperation_s::PluginCommand_e::PLUGIN_REMOVE_CALLBACK);
    plugins = nullptr;
    // Pinned DLL and bridge stay valid for native functions retained by old VMs.
    // They now reject calls. A process restart is required to reload the plugin.
}
bool Publish(int gameplayVM, const char* name, int integer, float scalar) {
    if (!active || gameplayVM < 0 || gameplayVM > 1 || !name) return false;
    const auto length = strnlen_s(name, 65);
    return length < 65 && eventQueues[gameplayVM].Push(std::string_view(name, length), integer, scalar);
}
}
