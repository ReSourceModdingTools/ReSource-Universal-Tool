// NPC Intellect: loading and unloading. The features are listed in the table below; each has its own file.
#include "plugin.hpp"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

bool npc_intellect_load();
void npc_intellect_unload();

namespace
{
constexpr char kName[] = "NPC Intellect";

struct Feature
{
    const char* name;
    bool (*load)();
    void (*unload)();
};

// Loaded in this order and unloaded in reverse. A feature whose load returns false stops the whole plugin.
constexpr Feature kFeatures[] = {
    {"NPC behavior", npc_intellect_load, npc_intellect_unload},
};

plugin::Host g_host;
bool g_active = false;
std::vector<const Feature*> g_loaded;
std::vector<plugin::Operation> g_callbacks;

void message(int type, const char* logger, const char* format, va_list args)
{
    if (!g_host.plugins)
        return;
    va_list measure;
    va_copy(measure, args);
    const int size = std::vsnprintf(nullptr, 0, format, measure);
    va_end(measure);
    if (size < 0)
        return;
    std::string text(static_cast<std::size_t>(size) + 1, '\0');
    std::vsnprintf(text.data(), text.size(), format, args);
    text.pop_back();

    constexpr int notify = 2;  // LogLevel_t::LEVEL_NOTIFY
    constexpr int common = 12; // eDLL_T::COMMON
    const auto send = [&](const char* line, ...) {
        va_list values;
        va_start(values, line);
        g_host.plugins->CoreMsgV(type, notify, common, logger, line, values, 0, nullptr);
        va_end(values);
    };
    send("[%s] %s\n", kName, text.c_str());
}

void unload_all()
{
    // Callbacks first, so nothing calls into a feature that is going away.
    for (auto row = g_callbacks.rbegin(); row != g_callbacks.rend(); ++row)
    {
        row->command = plugin::Command::remove;
        g_host.plugins->RunOperation(&*row);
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
const Host& host()
{
    return g_host;
}

bool active()
{
    return g_active;
}

void log(const char* format, ...)
{
    va_list args;
    va_start(args, format);
    message(0, "sdk", format, args);
    va_end(args);
}

namespace
{
std::atomic<void (*)(const char*)> g_warning_reader{nullptr};
} // namespace

void warnings_to(void (*reader)(const char* text))
{
    g_warning_reader = reader;
}

void warn(const char* format, ...)
{
    va_list args;
    va_start(args, format);
    if (const auto reader = g_warning_reader.load())
    {
        va_list again;
        va_copy(again, args);
        const int size = std::vsnprintf(nullptr, 0, format, again);
        va_end(again);
        if (size > 0)
        {
            std::string text(static_cast<std::size_t>(size), ' ');
            va_copy(again, args);
            std::vsnprintf(text.data(), text.size() + 1, format, again);
            va_end(again);
            reader(text.c_str());
        }
    }
    message(2, "sdk(warning)", format, args);
    va_end(args);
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
}

void keep_loaded()
{
    HMODULE ignored = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                       reinterpret_cast<const wchar_t*>(&find_host), &ignored);
}
} // namespace plugin

extern "C" __declspec(dllexport) bool PluginInstance_OnLoad(const char* /*self_module*/, const char* sdk_module)
{
    if (g_active)
        return false;
    g_host = {};
    if (!find_host(sdk_module))
        return false;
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
    plugin::log("Loaded");
    return true;
}

extern "C" __declspec(dllexport) bool PluginInstance_OnUnload()
{
    if (!g_active)
        return false;
    unload_all();
    return true;
}
