#include <Windows.h>
#include <cstdlib>
#include <fstream>
#include <string>

namespace
{
std::string name;

void Record(const char* operation)
{
    char path[32768]{};
    const DWORD length = GetEnvironmentVariableA("RESOURCE_PLUGIN_LOADER_TEST_LOG", path, sizeof(path));
    if (length && length < sizeof(path))
        std::ofstream(path, std::ios::app) << operation << ' ' << name << '\n';
}
}

extern "C" __declspec(dllexport) bool PluginInstance_OnLoad(const char* filename, const char* sdkModule)
{
    if (!filename || !sdkModule || std::string(sdkModule) != "test-sdk.dll")
        return false;
    name = filename;
    Record("load");
    return name != "Reject.dll";
}

// Beta.dll stands for a pack that has Inside.dll in it.
extern "C" __declspec(dllexport) bool ResourcePackRuns(const wchar_t* file)
{
    return name == "Beta.dll" && _wcsicmp(file, L"Inside.dll") == 0;
}

extern "C" __declspec(dllexport) bool PluginInstance_OnUnload()
{
    Record("unload");
    return true;
}
