#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstring>

extern "C" __declspec(dllexport) void RUI_CONTROL_EXPORT(void *api, void *, void *instance, char *values)
{
    if (!api || !instance || !values)
        return;
    const char *message;
    std::memcpy(&message, values + 40, sizeof(message));
    if (const auto owner = GetModuleHandleW(L"RUI_OWNER.dll"))
    {
        using Control = void (*)(const char *);
        const auto callback = reinterpret_cast<Control>(GetProcAddress(owner, "ResourceRuiTimelineControl"));
        if (callback && message)
            callback(message);
    }
    using HideWidget = void (*)(void *);
    if (const auto hide = reinterpret_cast<HideWidget>(static_cast<void *const *>(api)[1]))
        hide(instance);
}

extern "C" __declspec(dllexport) void RUI_CONTROL_EXPORT__hidden(void *, void *, void *, char *) {}
