#include "pluginsystem/ipluginsystem.h"
#include "vpc/interfaces.h"
#include "vscript/languages/squirrel_re/vsquirrel_bridge.h"
#include "sdk_adapter.h"
#include "native_channel.h"
#include "foundation/plugin_output.hpp"
#include <cstring>

namespace {
bool Refuse(const std::string& reason) { plugin_output::warn("%s. The plugin stays off", reason.c_str()); return false; }
}
extern "C" __declspec(dllexport) bool PluginInstance_OnLoad(const char*, const char* sdkModule) {
    plugin_output::start("ResourceRuntime");
    const auto module = sdkModule ? GetModuleHandleA(sdkModule) : nullptr;
    if (!module) return Refuse("The SDK module " + std::string(sdkModule ? sdkModule : "(no name given)") + " is not loaded");
    using FactoryFn = IFactorySystem* (*)();
    auto fn = reinterpret_cast<FactoryFn>(GetProcAddress(module, "GetFactorySystem"));
    auto* factory = fn ? fn() : nullptr;
    const char* version = factory ? factory->GetVersion() : nullptr;
    if (!version || std::strcmp(version, FACTORY_INTERFACE_VERSION))
        return Refuse(std::string("Expected the SDK interface ") + FACTORY_INTERFACE_VERSION + ", found " + (version ? version : "none"));
    auto* plugins = static_cast<IPluginSystem*>(factory->GetFactory(INTERFACEVERSION_PLUGINSYSTEM));
    auto* bridge = static_cast<ISquirrelVMBridge*>(factory->GetFactory(SQUIRRELVM_BRIDGE_INTERFACE_VERSION));
    if (!plugins) return Refuse(std::string("The SDK does not offer ") + INTERFACEVERSION_PLUGINSYSTEM);
    if (!bridge) return Refuse(std::string("The SDK does not offer ") + SQUIRRELVM_BRIDGE_INTERFACE_VERSION);
    HMODULE pinned{};
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
            reinterpret_cast<LPCWSTR>(&PluginInstance_OnLoad), &pinned))
        return Refuse("The plugin could not be kept in memory, Windows error " + std::to_string(GetLastError()));
    plugin_output::value("channel", [] { return std::string(resource::net::channel::Profile()); });
    plugin_output::value("connections", [] { return std::to_string(resource::net::channel::ConnectionCount()); });
    if (!resource::net::channel::Initialize(module)) return false; // it said why
    return resource::net::sdk::Install(*plugins, *bridge);
}
extern "C" __declspec(dllexport) bool PluginInstance_OnUnload() {
    resource::net::sdk::Remove(); plugin_output::stop(); return true;
}
extern "C" __declspec(dllexport) bool ResourceRuntime_EmitEvent(int gameplayVM, const char* name, int integer, float scalar) {
    return resource::net::sdk::Publish(gameplayVM, name, integer, scalar);
}
