// Finds a function by its exported name in whichever module of this process has it. A plugin can be a DLL of its own or
// a part of a larger one, so the name of the DLL says nothing about where its functions are.
#pragma once

#include <windows.h>
#include <psapi.h>

#include <atomic>
#include <vector>

namespace module_export
{
inline void *find(const char *name)
{
    std::vector<HMODULE> modules(256);
    DWORD size = 0;
    for (;;)
    {
        const auto room = static_cast<DWORD>(modules.size() * sizeof(HMODULE));
        if (!K32EnumProcessModules(GetCurrentProcess(), modules.data(), room, &size))
            return nullptr;
        if (size <= room)
            break;
        modules.resize(size / sizeof(HMODULE));
    }
    modules.resize(size / sizeof(HMODULE));
    for (const auto module : modules)
        if (const auto found = GetProcAddress(module, name))
            return reinterpret_cast<void *>(found);
    return nullptr;
}

// The same for a function that can come later and is asked for often: it searches again only after a module was loaded.
class Late
{
  public:
    explicit Late(const char *name) : name_(name)
    {
        if (const auto enter = ntdll<Register>("LdrRegisterDllNotification"))
            enter(0, &changed, this, &cookie_);
    }
    ~Late()
    {
        if (const auto leave = ntdll<Unregister>("LdrUnregisterDllNotification"); leave && cookie_)
            leave(cookie_);
    }
    Late(const Late &) = delete;
    Late &operator=(const Late &) = delete;

    void *get()
    {
        if (const auto found = found_.load(std::memory_order_acquire))
            return found;
        // Taken before the search, so a module that comes during it is not missed.
        const auto now = changes_.load(std::memory_order_acquire);
        if (cookie_ && searched_.load(std::memory_order_relaxed) == now)
            return nullptr;
        const auto found = find(name_);
        found_.store(found, std::memory_order_release);
        searched_.store(now, std::memory_order_relaxed);
        return found;
    }

  private:
    using Callback = void(CALLBACK *)(ULONG reason, const void *data, void *context);
    using Register = LONG(NTAPI *)(ULONG flags, Callback callback, void *context, void **cookie);
    using Unregister = LONG(NTAPI *)(void *cookie);
    template <class T> static T ntdll(const char *name)
    {
        const auto module = GetModuleHandleW(L"ntdll.dll");
        return module ? reinterpret_cast<T>(reinterpret_cast<void *>(GetProcAddress(module, name))) : nullptr;
    }
    static void CALLBACK changed(ULONG, const void *, void *context)
    {
        static_cast<Late *>(context)->changes_.fetch_add(1, std::memory_order_acq_rel);
    }

    const char *const name_;
    void *cookie_ = nullptr;
    std::atomic<void *> found_ = nullptr;
    std::atomic<unsigned> changes_ = 1, searched_ = 0;
};
} // namespace module_export
