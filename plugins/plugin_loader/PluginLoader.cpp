#include "vpc/interfaces.h"
#include "pluginsystem/ipluginsystem.h"
#include "tier1/convar.h"
#include "tier1/cvar.h"
#include "PluginLoaderCore.h"

#include <array>
#include <cstring>

CCvar* g_pCVar = nullptr;

namespace
{
PluginLoader loader;
IPluginSystem* pluginSystem = nullptr;

void ForwardLog(LogType_t type, LogLevel_t level, eDLL_T context,
    const char* logger, const char* format, va_list args, UINT exitCode, const char* uptime)
{
    pluginSystem->CoreMsgV(type, level, context, logger, format, args, exitCode, uptime);
}

void ListPlugins(const CCommand&)
{
    Msg(eDLL_T::ENGINE, "Detected plugins: %zu (including bootstrap)\n", loader.Detected().size() + 1);
    Msg(eDLL_T::ENGINE, "  PluginLoader.dll - loaded first\n");
    for (const auto& plugin : loader.Detected())
    {
        const char* status = "disabled";
        switch (plugin.status)
        {
        case PluginLoader::Status::Disabled: break;
        case PluginLoader::Status::Missing: status = "configured file missing"; break;
        case PluginLoader::Status::LoadFailed: status = "load failed"; break;
        case PluginLoader::Status::MissingEntry: status = "PluginInstance_OnLoad missing"; break;
        case PluginLoader::Status::Rejected: status = "PluginInstance_OnLoad returned false"; break;
        case PluginLoader::Status::Loaded: status = "loaded"; break;
        }
        const auto name = plugin.filename.u8string();
        const auto* printable = reinterpret_cast<const char*>(name.c_str());
        if (plugin.error)
            Msg(eDLL_T::ENGINE, "  %s - %s (Win32 %lu)\n", printable, status, plugin.error);
        else
            Msg(eDLL_T::ENGINE, "  %s - %s\n", printable, status);
    }
    for (const auto& warning : loader.Warnings())
        Msg(eDLL_T::ENGINE, "  %s\n", warning.c_str());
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

extern "C" __declspec(dllexport) bool PluginInstance_OnLoad(const char*, const char* sdkModule)
{
    const auto directory = ManagedDirectory();
    const HMODULE sdk = sdkModule ? GetModuleHandleA(sdkModule) : nullptr;
    if (directory.empty() || !sdk)
        return false;
    const auto raw = GetProcAddress(sdk, "GetFactorySystem");
    IFactorySystem* (*getFactory)(){};
    static_assert(sizeof(getFactory) == sizeof(raw));
    std::memcpy(&getFactory, &raw, sizeof(raw));
    auto* factory = getFactory ? getFactory() : nullptr;
    if (!factory || std::strcmp(factory->GetVersion(), FACTORY_INTERFACE_VERSION))
        return false;
    auto* cvar = static_cast<CCvar*>(factory->GetFactory(CVAR_INTERFACE_VERSION));
    auto* system = static_cast<IPluginSystem*>(factory->GetFactory(INTERFACEVERSION_PLUGINSYSTEM));
    if (!cvar || !system)
        return false;
    const char* commandName = cvar->FindCommandBase("pluginsystem_listplugins")
        ? "pluginsystem_listmanaged" : "pluginsystem_listplugins";
    if (cvar->FindCommandBase(commandName))
        return false;
    static ConCommand listPlugins(commandName, ListPlugins,
        "Show detected plugins and their load status.", FCVAR_RELEASE);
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
        return false;
    }
    loader.Load(directory, sdkModule);
    ListPlugins(CCommand{});
    return true;
}

extern "C" __declspec(dllexport) bool PluginInstance_OnUnload()
{
    const bool unloaded = loader.Unload();
    ConVar_Unregister();
    g_CoreMsgVCallback = nullptr;
    pluginSystem = nullptr;
    g_pCVar = nullptr;
    return unloaded;
}
