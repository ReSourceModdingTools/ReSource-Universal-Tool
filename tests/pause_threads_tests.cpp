// Functions are hooked again and again while other threads allocate without a break.
// Usage: pause_threads_tests [old]   "old": as before the fix, 1 thread paused after the other with allocations in between.
// A run that stands still for 5 s ends with code 3.
#include "../foundation/pause_threads.hpp"
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

namespace
{
std::atomic<int> rounds{0};
std::atomic<bool> stop{false};
__declspec(noinline) int target(int value)
{
    volatile int a = value;
    for (int i = 0; i < 3; ++i)
        a = a * 3 + i;
    return a;
}
int (*original)(int) = target;
int hook(int value)
{
    return original(value) + 1;
}
std::string old_way(bool on)
{
    DetourTransactionBegin();
    std::vector<HANDLE> threads;
    const HANDLE list = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    THREADENTRY32 entry{sizeof(entry)};
    for (BOOL more = Thread32First(list, &entry); more; more = Thread32Next(list, &entry))
        if (entry.th32OwnerProcessID == GetCurrentProcessId() && entry.th32ThreadID != GetCurrentThreadId())
            if (const HANDLE one = OpenThread(THREAD_ALL_ACCESS, FALSE, entry.th32ThreadID))
            {
                threads.push_back(one);
                DetourUpdateThread(one);
            }
    CloseHandle(list);
    on ? DetourAttach(reinterpret_cast<PVOID *>(&original), reinterpret_cast<PVOID>(hook))
       : DetourDetach(reinterpret_cast<PVOID *>(&original), reinterpret_cast<PVOID>(hook));
    const LONG error = DetourTransactionCommit();
    for (HANDLE one : threads)
        CloseHandle(one);
    return error ? "error" : "";
}
std::string new_way(bool on)
{
    return resource::change_with_threads_paused([&] {
        return NO_ERROR == (on ? DetourAttach(reinterpret_cast<PVOID *>(&original), reinterpret_cast<PVOID>(hook))
                               : DetourDetach(reinterpret_cast<PVOID *>(&original), reinterpret_cast<PVOID>(hook)));
    });
}
} // namespace

int main(int count, char **values)
{
    const bool old = count > 1 && !std::strcmp(values[1], "old");
    std::vector<std::thread> workers;
    for (int i = 0; i < 24; ++i)
        workers.emplace_back([i] {
            std::vector<void *> held(64);
            for (unsigned n = i; !stop; ++n)
            {
                void *&one = held[n % held.size()];
                std::free(one);
                one = std::malloc(16 + (n * 7919u) % 70000); // small blocks and ones beyond the heap's fast lists
            }
            for (void *one : held)
                std::free(one);
        });
    std::thread([] {
        for (int before = -1;; Sleep(5000))
        {
            const int now = rounds;
            if (now == before)
            {
                char text[80];
                const int size = wsprintfA(text, "stands still after %d rounds\n", now);
                DWORD written = 0;
                WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), text, size, &written, nullptr);
                TerminateProcess(GetCurrentProcess(), 3);
            }
            before = now;
        }
    }).detach();
    const int plain = target(5);
    const ULONGLONG end = GetTickCount64() + 15000;
    int failed = 0;
    while (GetTickCount64() < end)
    {
        for (const bool on : {true, false})
        {
            const std::string why = old ? old_way(on) : new_way(on);
            failed += !why.empty() || target(5) != plain + on;
        }
        ++rounds;
    }
    stop = true;
    for (auto &one : workers)
        one.join();
    std::printf("%d rounds, %d failed\n", rounds.load(), failed);
    return failed ? 1 : 0;
}
