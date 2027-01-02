#include "vpc/interfaces.h"
#include "pluginsystem/ipluginsystem.h"
#include "tier1/convar.h"
#include "tier1/cvar.h"
#include "PluginLoaderCore.h"
#include "../console_filter/sink.hpp"
#include "../../foundation/plugin_output.hpp"

#include <psapi.h>

#include <array>
#include <cstring>
#include <string>
#include <vector>

CCvar* g_pCVar = nullptr;

namespace
{
PluginLoader loader;
IPluginSystem* pluginSystem = nullptr;

// Where the SDK keeps the function every console line goes through, null when that was not found.
sink::Function* consoleSink = nullptr;

void ForwardLog(LogType_t type, LogLevel_t level, eDLL_T context,
    const char* logger, const char* format, va_list args, UINT exitCode, const char* uptime)
{
    // CoreMsgV puts the name of this DLL in front, but an answer is printed here for another plugin.
    if (const auto print = consoleSink ? *consoleSink : nullptr)
        print(static_cast<int>(type), static_cast<int>(level), static_cast<int>(context), logger, format, args, exitCode, uptime);
    else
        pluginSystem->CoreMsgV(type, level, context, logger, format, args, exitCode, uptime);
}

std::string Utf8(const std::filesystem::path& path)
{
    const auto text = path.u8string();
    return {text.begin(), text.end()};
}

void ListPlugins(const CCommand&)
{
    plugin_output::line("plugins", {{"configured_or_found", loader.Detected().size()}});
    for (const auto& plugin : loader.Detected())
    {
        const char* status = "disabled";
        std::string problem;
        switch (plugin.status)
        {
        case PluginLoader::Status::Disabled: break;
        case PluginLoader::Status::Loaded: status = "loaded"; break;
        case PluginLoader::Status::InPack: status = "in_pack"; problem = "A plugin loaded before it has it inside and runs it. Take its line out of plugins.txt"; break;
        case PluginLoader::Status::BySdk: status = "loaded_by_sdk"; break;
        case PluginLoader::Status::Missing: status = "missing"; problem = "plugins.txt names it, but the file is not there"; break;
        case PluginLoader::Status::LoadFailed: status = "load_failed"; problem = "Windows could not load the DLL"; break;
        case PluginLoader::Status::MissingEntry: status = "no_entry"; problem = "The DLL has no PluginInstance_OnLoad"; break;
        case PluginLoader::Status::Rejected: status = "stays_off"; problem = "Its PluginInstance_OnLoad returned false; its own lines say why"; break;
        }
        if (plugin.error)
            problem += ", Windows error " + std::to_string(plugin.error);
        plugin_output::line("plugin", {{"file", Utf8(plugin.filename)}, {"status", status}}, problem);
    }
    for (const auto& warning : loader.Warnings())
        plugin_output::warn("%s", warning.c_str());
}

using Control = decltype(&ResourcePluginControl);

// Asks every DLL in the game that was built with foundation/plugin_output, whoever loaded it. Returns how many answered.
std::size_t AskPlugins(const char* request, const char* part)
{
    std::vector<HMODULE> modules(256);
    DWORD needed = 0;
    while (K32EnumProcessModules(GetCurrentProcess(), modules.data(), static_cast<DWORD>(modules.size() * sizeof(HMODULE)), &needed) &&
           needed > modules.size() * sizeof(HMODULE))
        modules.resize(needed / sizeof(HMODULE));
    modules.resize(needed / sizeof(HMODULE));
    std::size_t answered = 0;
    for (const HMODULE module : modules)
        if (const auto control = reinterpret_cast<Control>(GetProcAddress(module, "ResourcePluginControl")))
            answered += control(request, part, [](void*, const char* line) { Msg(eDLL_T::ENGINE, "%s\n", line); }, nullptr);
    return answered;
}

void Ask(const char* request, const char* part)
{
    const std::size_t answered = AskPlugins(request, part);
    plugin_output::line("asked", {{"request", request}, {"part", part}, {"answered", answered}},
                        answered ? "" : "No loaded plugin has this in its name");
    for (const auto& plugin : loader.Detected())
        if (plugin.module && !GetProcAddress(plugin.module, "ResourcePluginControl"))
            plugin_output::line("no_state", {{"file", Utf8(plugin.filename)},
                                             {"reason", "It was not built with the shared output of RUT"}});
}

void PluginState(const CCommand& args)
{
    Ask("state", args.ArgC() > 1 ? args.Arg(1) : "");
}

// plugin_verbose, plugin_verbose 0, plugin_verbose Name, plugin_verbose Name 0
void PluginVerbose(const CCommand& args)
{
    const auto number = [&](int at) {
        return args.ArgC() > at && (!std::strcmp(args.Arg(at), "0") || !std::strcmp(args.Arg(at), "1"));
    };
    const int last = args.ArgC() - 1;
    const bool given = last > 0 && number(last);
    Ask(given && !std::strcmp(args.Arg(last), "0") ? "verbose_off" : "verbose_on", last - given > 0 ? args.Arg(1) : "");
}

bool Refuse(const std::string& reason)
{
    plugin_output::warn("%s. No plugin of plugin-packages is loaded", reason.c_str());
    return false;
}

std::filesystem::path ManagedDirectory()
{
    HMODULE self = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&loader), &self))
        return {};
    std::array<wchar_t, 32768> name{};
    const DWORD size = GetModuleFileNameW(self, name.data(), static_cast<DWORD>(name.size()));
    if (size == 0 || size >= name.size())
        return {};
    return std::filesystem::path(name.data()).parent_path().parent_path() / L"plugin-packages";
}
}

// The way for the lines of the plugins, see foundation/plugin_output.cpp.
extern "C" __declspec(dllexport) sink::Function* ResourceConsoleSink()
{
    return consoleSink;
}

extern "C" __declspec(dllexport) bool PluginInstance_OnLoad(const char*, const char* sdkModule)
{
    const auto directory = ManagedDirectory();
    const HMODULE sdk = sdkModule ? GetModuleHandleA(sdkModule) : nullptr;
    const auto raw = sdk ? GetProcAddress(sdk, "GetFactorySystem") : nullptr;
    IFactorySystem* (*getFactory)(){};
    static_assert(sizeof(getFactory) == sizeof(raw));
    std::memcpy(&getFactory, &raw, sizeof(raw));
    auto* factory = getFactory ? getFactory() : nullptr;
    const char* const version = factory ? factory->GetVersion() : nullptr;
    const bool known = version && !std::strcmp(version, FACTORY_INTERFACE_VERSION);
    auto* system = known ? static_cast<IPluginSystem*>(factory->GetFactory(INTERFACEVERSION_PLUGINSYSTEM)) : nullptr;
    std::string noSink = "the SDK does not offer " INTERFACEVERSION_PLUGINSYSTEM;
    // Before the first line, so that this and every other plugin prints the same way. CoreMsgV is the second function.
    if (system)
        consoleSink = sink::find(sdk, (*reinterpret_cast<void* const* const*>(system))[1], noSink);
    plugin_output::start("PluginLoader");
    if (directory.empty())
        return Refuse("The folder of PluginLoader.dll could not be read, Windows error " + std::to_string(GetLastError()));
    if (!sdk)
        return Refuse("The SDK module " + std::string(sdkModule ? sdkModule : "(no name given)") + " is not loaded");
    if (!known)
        return Refuse(std::string("Expected the SDK interface ") + FACTORY_INTERFACE_VERSION + ", found " + (version ? version : "none"));
    auto* cvar = static_cast<CCvar*>(factory->GetFactory(CVAR_INTERFACE_VERSION));
    if (!cvar || !system)
        return Refuse(std::string("The SDK does not offer ") + (cvar ? INTERFACEVERSION_PLUGINSYSTEM : CVAR_INTERFACE_VERSION));
    if (consoleSink)
        plugin_output::line("console", {{"at", plugin_output::place(consoleSink)}});
    else
        plugin_output::warn("The console's own function was not found (%s), so the SDK puts \"UNKNOWN PLUGIN\" in front of the lines "
                            "of the plugins", noSink.c_str());
    const char* commandName = cvar->FindCommandBase("pluginsystem_listplugins")
        ? "pluginsystem_listmanaged" : "pluginsystem_listplugins";
    for (const char* name : {commandName, "plugin_state", "plugin_verbose"})
        if (cvar->FindCommandBase(name))
            return Refuse(std::string("The console command ") + name + " already exists, so PluginLoader is probably loaded twice");
    static ConCommand listPlugins(commandName, ListPlugins,
        "Show detected plugins and their load status.", FCVAR_RELEASE);
    static ConCommand pluginState("plugin_state", PluginState,
        "Show what the plugins do now: plugin_state [part of a name].", FCVAR_RELEASE);
    static ConCommand pluginVerbose("plugin_verbose", PluginVerbose,
        "Let plugins print more: plugin_verbose [part of a name] [0|1].", FCVAR_RELEASE);
    g_pCVar = cvar;
    pluginSystem = system;
    g_CoreMsgVCallback = ForwardLog;
    ConVar_Register();
    if (cvar->FindCommandBase(commandName) != &listPlugins)
    {
        ConVar_Unregister();
        g_CoreMsgVCallback = nullptr;
        pluginSystem = nullptr;
        g_pCVar = nullptr;
        return Refuse(std::string("The console command ") + commandName + " could not be registered");
    }
    loader.Load(directory, sdkModule, directory.parent_path() / L"plugins");
    ListPlugins(CCommand{});
    // Lines a plugin kept because it printed them before the SDK was there.
    AskPlugins("connect", "");
    return true;
}

extern "C" __declspec(dllexport) bool PluginInstance_OnUnload()
{
    const bool unloaded = loader.Unload();
    if (!unloaded)
        plugin_output::warn("Not every plugin could be unloaded");
    plugin_output::stop();
    ConVar_Unregister();
    g_CoreMsgVCallback = nullptr;
    pluginSystem = nullptr;
    g_pCVar = nullptr;
    return unloaded;
}
