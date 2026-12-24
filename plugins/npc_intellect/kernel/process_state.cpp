// Whether the process is closing. Asked before a destructor waits for a thread: during process exit the other threads
// are already gone, and waiting for 1 that held a lock would never end.
#include "kernel.hpp"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace npci
{
bool process_is_ending()
{
#if defined(_WIN32)
    using Asked = BOOLEAN(NTAPI*)();
    const HMODULE system = GetModuleHandleW(L"ntdll.dll");
    const Asked asked = system ? reinterpret_cast<Asked>(GetProcAddress(system, "RtlDllShutdownInProgress")) : nullptr;
    return asked && asked() != 0;
#else
    return false;
#endif
}
} // namespace npci
