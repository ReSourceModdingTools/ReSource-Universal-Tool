// Loading and unloading of a plugin with the features of features.hpp; each has its own file.
#include "plugin_host.hpp"

#include <cstring>
#include <vector>

// Names the plugin and lists its features. Another plugin that uses this file names its own list.
#ifndef PLUGIN_FEATURES
#define PLUGIN_FEATURES "features.hpp"
#endif
#include PLUGIN_FEATURES

namespace
{
using plugin::Feature;

plugin::Host g_host;
bool g_active = false;
std::vector<const Feature*> g_loaded;
std::vector<plugin::Operation> g_callbacks;

void unload_all()
{
    // Callbacks first, so nothing calls into a feature that is going away.
    for (auto row = g_callbacks.rbegin(); row != g_callbacks.rend(); ++row)
    {
        row->command = plugin::Command::remove;
        g_host.plugins->RunOperation(&*row);
        plugin_output::hook_removed(row->name);
    }
    g_callbacks.clear();
    for (auto row = g_loaded.rbegin(); row != g_loaded.rend(); ++row)
        if ((*row)->unload)
            (*row)->unload();
    g_loaded.clear();
    g_active = false;
}

bool find_host(const char* sdk_module)
{
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<const wchar_t*>(&find_host), &g_host.self);
    g_host.game = GetModuleHandleW(nullptr);
    g_host.sdk = sdk_module ? GetModuleHandleA(sdk_module) : nullptr;
    if (!g_host.sdk)
        return false;
    const auto factory = reinterpret_cast<void* (*)()>(GetProcAddress(g_host.sdk, "GetFactorySystem"));
    g_host.factory = factory ? static_cast<plugin::FactorySystem*>(factory()) : nullptr;
    // Another version lays its functions out differently. Calling into it would crash the game.
    if (!g_host.factory || std::strcmp(g_host.factory->GetVersion(), "VFactorySystem002") != 0)
        return false;
    g_host.plugins = static_cast<plugin::PluginSystem*>(g_host.factory->GetFactory("VPluginSystem002"));
    return g_host.plugins != nullptr;
}
} // namespace

namespace plugin
{
inline namespace RUT_PART
{
const Host& host()
{
    return g_host;
}

bool active()
{
    return g_active;
}

void* interface_of(const char* version)
{
    void* const found = g_host.factory->GetFactory(version);
    if (!found)
        warn("The SDK does not offer %s", version);
    return found;
}

void add_callback_address(Callback callback, const char* name, void* function)
{
    Operation row{Command::install, callback, name, function};
    g_host.plugins->RunOperation(&row);
    g_callbacks.push_back(row);
    hook_set(name, function, "callback");
}

void keep_loaded()
{
    HMODULE ignored = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                       reinterpret_cast<const wchar_t*>(&find_host), &ignored);
}
} // namespace RUT_PART
} // namespace plugin

extern "C" __declspec(dllexport) bool PluginInstance_OnLoad(const char* /*self_module*/, const char* sdk_module)
{
    if (g_active)
        return false;
    plugin_output::start(kName);
    g_host = {};
    if (!find_host(sdk_module))
    {
        plugin::warn("Not loaded: %s does not offer VFactorySystem002 with VPluginSystem002",
                     sdk_module ? sdk_module : "no SDK, which");
        return false;
    }
    g_active = true;
    for (const Feature& feature : kFeatures)
    {
        if (!feature.load())
        {
            plugin::warn("Not loaded: %s did not start", feature.name);
            unload_all();
            return false;
        }
        g_loaded.push_back(&feature);
    }
    plugin::log("Loaded, %zu features", g_loaded.size());
    return true;
}

extern "C" __declspec(dllexport) bool PluginInstance_OnUnload()
{
    if (!g_active)
        return false;
    unload_all();
    plugin_output::stop();
    return true;
}
