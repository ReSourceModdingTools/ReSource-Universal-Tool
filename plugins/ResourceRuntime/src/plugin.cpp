#include "pluginsystem/ipluginsystem.h"
#include "vpc/interfaces.h"
#include "vscript/languages/squirrel_re/vsquirrel_bridge.h"
#include "sdk_adapter.h"
#include "native_channel.h"
#include <cstring>

extern "C" __declspec(dllexport) bool PluginInstance_OnLoad(const char*, const char* sdkModule) {
    if (!sdkModule) return false;
    const auto module = GetModuleHandleA(sdkModule);
    using FactoryFn = IFactorySystem* (*)();
    auto fn = module ? reinterpret_cast<FactoryFn>(GetProcAddress(module, "GetFactorySystem")) : nullptr;
    auto* factory = fn ? fn() : nullptr;
    if (!factory || !factory->GetVersion() || std::strcmp(factory->GetVersion(), FACTORY_INTERFACE_VERSION)) return false;
    auto* plugins = static_cast<IPluginSystem*>(factory->GetFactory(INTERFACEVERSION_PLUGINSYSTEM));
    auto* bridge = static_cast<ISquirrelVMBridge*>(factory->GetFactory(SQUIRRELVM_BRIDGE_INTERFACE_VERSION));
    if (!plugins || !bridge) return false;
    HMODULE pinned{};
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
            reinterpret_cast<LPCWSTR>(&PluginInstance_OnLoad), &pinned)) return false;
    if (!resource::net::channel::Initialize(module)) {
        OutputDebugStringA(resource::net::channel::Profile());
        return false;
    }
    return resource::net::sdk::Install(*plugins, *bridge);
}
extern "C" __declspec(dllexport) bool PluginInstance_OnUnload() {
    resource::net::sdk::Remove(); return true;
}
extern "C" __declspec(dllexport) bool ResourceRuntime_EmitEvent(int gameplayVM, const char* name, int integer, float scalar) {
    return resource::net::sdk::Publish(gameplayVM, name, integer, scalar);
}
