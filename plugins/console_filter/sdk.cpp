// Connects the SDK libraries this plugin links to the interfaces of the running SDK.
#include "sdk.hpp"

#include "plugin.hpp"

CSquirrelVMBridge* g_pSquirrelVMBridge = nullptr;
CFileSystem_Stdio* g_pFileSystem_Stdio = nullptr;

// The SDK libraries expect the program that links them to define this.
CFileSystem_Stdio* FileSystem()
{
    return g_pFileSystem_Stdio;
}

namespace
{
void forward_message(LogType_t type, LogLevel_t level, eDLL_T context, const char* logger, const char* format,
                     va_list args, const UINT exit_code, const char* uptime)
{
    plugin::host().plugins->CoreMsgV(static_cast<int>(type), static_cast<int>(level), static_cast<int>(context),
                                     logger, format, args, exit_code, uptime);
}
} // namespace

bool sdk_load()
{
    g_CoreMsgVCallback = &forward_message;
    g_pCVar = static_cast<CCvar*>(plugin::interface_of(CVAR_INTERFACE_VERSION));
    g_pFileSystem_Stdio = static_cast<CFileSystem_Stdio*>(plugin::interface_of(BASEFILESYSTEM_INTERFACE_VERSION));
    g_pSquirrelVMBridge = static_cast<CSquirrelVMBridge*>(plugin::interface_of(SQUIRRELVM_BRIDGE_INTERFACE_VERSION));
    if (!g_pCVar || !g_pFileSystem_Stdio || !g_pSquirrelVMBridge)
        return false;
    ConVar_Register();
    return true;
}

void sdk_unload()
{
    ConVar_Unregister();
}
