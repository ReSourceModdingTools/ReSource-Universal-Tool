#pragma once
#ifdef _WIN32
#include <atomic>
#include <thread>
#include <windows.h>
namespace rsr
{
// Windows gives the segment heap (rut.manifest) a table of free blocks per thread. A thread that ends gives its table
// back first and then takes the process lock, to free its TLS slots above 64. The first time any thread has to wait for
// that lock, Windows allocates the lock's debug record, and when the waiting thread is one that is ending, it does so
// from the table it just gave back: the process dies in RtlAllocateHeap. The record is made once per process, so 1 wait
// by a thread that is not ending, before the program starts its work, removes the case. Call it first in main.
inline RTL_CRITICAL_SECTION *process_lock()
{
    const auto environment = *reinterpret_cast<char **>(reinterpret_cast<char *>(NtCurrentTeb()) + 0x60);
    return *reinterpret_cast<RTL_CRITICAL_SECTION **>(environment + 0x38); // PEB.FastPebLock, x64
}
inline bool process_lock_has_record()
{
    const auto record = *reinterpret_cast<void *volatile *>(&process_lock()->DebugInfo);
    return record && record != reinterpret_cast<void *>(-1);
}
inline bool prepare_process_lock()
{
    const auto system = GetModuleHandleW(L"ntdll.dll");
    const auto acquire = reinterpret_cast<void(NTAPI *)()>(GetProcAddress(system, "RtlAcquirePebLock"));
    const auto release = reinterpret_cast<void(NTAPI *)()>(GetProcAddress(system, "RtlReleasePebLock"));
    if (!acquire || !release)
        return false;
    if (process_lock_has_record())
        return true;
    std::atomic_bool held = false;
    std::thread waiter([&] { // started before the lock is held, because starting a thread takes it too
        while (!held)
            SwitchToThread();
        acquire();
        release();
    });
    acquire();
    held = true;
    // The record exists as soon as the other thread waits. A Windows that no longer makes one ends this by time.
    for (const auto start = GetTickCount64(); !process_lock_has_record() && GetTickCount64() - start < 100;)
        Sleep(0);
    release();
    waiter.join();
    return process_lock_has_record();
}
void test_process_lock(); // tests/process_lock_tests.cpp
}
#endif
