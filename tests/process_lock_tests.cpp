#include "foundation/process_lock.hpp"
#include "foundation/core.hpp"
#include <cstdlib>
#include <vector>

namespace rsr
{
// Threads that used the heap and a high TLS slot end while another thread holds the process lock. Without
// prepare_process_lock() Windows ends the process here within a few rounds (see process_lock.hpp).
void test_process_lock()
{
    if (!prepare_process_lock())
        throw Error("process lock selftest: Windows made no record for a lock a thread waited for");
    const auto system = GetModuleHandleW(L"ntdll.dll");
    const auto acquire = reinterpret_cast<void(NTAPI *)()>(GetProcAddress(system, "RtlAcquirePebLock"));
    const auto release = reinterpret_cast<void(NTAPI *)()>(GetProcAddress(system, "RtlReleasePebLock"));
    std::vector<DWORD> slots; // up to 1 above the 64 every thread has room for
    do
        slots.push_back(TlsAlloc());
    while (slots.back() != TLS_OUT_OF_INDEXES && slots.back() < TLS_MINIMUM_AVAILABLE);
    const DWORD high = slots.back();
    for (int round = 0; high != TLS_OUT_OF_INDEXES && round < 3; ++round)
    {
        std::atomic_uint ready = 0;
        std::atomic_bool end = false;
        std::vector<std::thread> threads;
        for (unsigned t = 0; t < 64; ++t)
            threads.emplace_back([&, t] {
                TlsSetValue(high, &ready);
                for (unsigned i = 0; i < 4096; ++i)
                    std::free(std::malloc(16 + (i * 37 + t * 11) % 200));
                ++ready;
                while (!end)
                    Sleep(1);
            });
        while (ready < threads.size())
            Sleep(1);
        acquire();
        end = true;
        Sleep(50);
        release();
        for (auto &thread : threads)
            thread.join();
    }
    for (const DWORD slot : slots)
        if (slot != TLS_OUT_OF_INDEXES)
            TlsFree(slot);
}
}
