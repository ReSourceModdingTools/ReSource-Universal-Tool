#pragma once
// A Detours transaction with every other thread of the process paused.
// Detours allocates between pausing 2 threads and frees before it lets them go on. A thread that is paused inside the heap keeps
// the heap's lock, so the next allocation would wait for it for ever. Here the heap's lock is ours before the first thread stops:
// nobody can be paused inside it, and our own thread may go on allocating.
#include <windows.h>
#include <detours.h>
#include <tlhelp32.h>
#include <string>
#include <vector>

namespace resource
{
/** Runs attach() (DetourAttach/DetourDetach calls, true when all went well) and puts its changes in while no other thread runs.
    Returns "" or what went wrong; then nothing was changed. */
template <class Attach> std::string change_with_threads_paused(Attach attach)
{
    struct Threads
    {
        std::vector<HANDLE> all;
        ~Threads()
        {
            for (HANDLE one : all)
                CloseHandle(one);
        }
    } threads;
    const HANDLE list = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (list == INVALID_HANDLE_VALUE)
        return "the threads could not be listed, error " + std::to_string(GetLastError());
    THREADENTRY32 entry{sizeof(entry)};
    for (BOOL more = Thread32First(list, &entry); more; more = Thread32Next(list, &entry))
        if (entry.th32OwnerProcessID == GetCurrentProcessId() && entry.th32ThreadID != GetCurrentThreadId())
        {
            constexpr DWORD rights = THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_SET_CONTEXT | THREAD_QUERY_INFORMATION | SYNCHRONIZE;
            if (const HANDLE one = OpenThread(rights, FALSE, entry.th32ThreadID))
                threads.all.push_back(one);
            else if (GetLastError() != ERROR_INVALID_PARAMETER) // that one has ended since
            {
                const DWORD error = GetLastError();
                CloseHandle(list);
                return "thread " + std::to_string(entry.th32ThreadID) + " could not be opened, error " + std::to_string(error);
            }
        }
    CloseHandle(list);
    LONG error = DetourTransactionBegin();
    if (error != NO_ERROR)
        return "no change could be started, error " + std::to_string(error);
    if (!attach())
    {
        DetourTransactionAbort();
        return "a function could not be prepared";
    }
    const HANDLE heap = GetProcessHeap(); // where new and delete of Detours work
    if (!HeapLock(heap))
    {
        error = static_cast<LONG>(GetLastError());
        DetourTransactionAbort();
        return "the heap could not be held, error " + std::to_string(error);
    }
    const char *step = "a thread could not be paused, error ";
    for (HANDLE one : threads.all)
        if (error == NO_ERROR && WaitForSingleObject(one, 0) == WAIT_TIMEOUT)
            error = DetourUpdateThread(one);
    if (error == NO_ERROR)
    {
        step = "the change failed, error ";
        error = DetourTransactionCommit();
    }
    else
        DetourTransactionAbort();
    HeapUnlock(heap);
    return error == NO_ERROR ? "" : step + std::to_string(error);
}
} // namespace resource
