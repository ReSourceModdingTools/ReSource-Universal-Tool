// Runs your code when the game calls one of its own functions.
#include "hook_target.hpp"
#include "plugin.hpp"

#include <detours.h>

namespace
{
// The function to hook. Give a pattern that occurs once, or the SHA-256 of the module and an offset.
constexpr hook_target::Target kTarget{
    L"", // module, empty for the game itself
    "",  // pattern
    0,   // offset
    "",  // sha256
};

// Must match the real function exactly: same parameters, same return type.
using Function = void*(__fastcall*)(void* a1, void* a2, void* a3, void* a4);
Function g_original = nullptr;

void* __fastcall on_call(void* a1, void* a2, void* a3, void* a4)
{
    // Your code here. Leave out the call below to replace the function.
    return g_original(a1, a2, a3, a4);
}

bool commit(LONG(WINAPI* change)(PVOID*, PVOID))
{
    if (DetourTransactionBegin() != NO_ERROR)
        return false;
    DetourUpdateThread(GetCurrentThread());
    if (change(reinterpret_cast<PVOID*>(&g_original), reinterpret_cast<PVOID>(&on_call)) != NO_ERROR)
    {
        DetourTransactionAbort();
        return false;
    }
    return DetourTransactionCommit() == NO_ERROR;
}
} // namespace

bool hook_load()
{
    const hook_target::Result target = hook_target::find(kTarget);
    if (!target.address)
    {
        plugin::hook_failed("on_call", nullptr, target.reason);
        return false;
    }
    if (!target.warning.empty())
        plugin::warn("%s", target.warning.c_str());
    g_original = reinterpret_cast<Function>(target.address);
    if (!commit(&DetourAttach))
    {
        g_original = nullptr;
        plugin::hook_failed("on_call", target.address, "the function could not be changed");
        return false;
    }
    plugin::hook_set("on_call", target.address);
    return true;
}

void hook_unload()
{
    if (!g_original)
        return;
    if (commit(&DetourDetach))
    {
        g_original = nullptr;
        plugin::hook_removed("on_call");
    }
    else
    {
        // The game still jumps into this DLL, so it has to stay.
        plugin::keep_loaded();
        plugin::warn("The hook could not be removed. It stays until the game closes");
    }
}
