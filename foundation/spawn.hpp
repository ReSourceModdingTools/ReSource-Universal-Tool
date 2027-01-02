#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "target_game.hpp"
#include <windows.h>
#include <algorithm>
#include <array>
#include <memory>

namespace rsr
{
// CreateProcessW for a child that uses redirected standard handles. The child inherits exactly the standard handles
// in `startup` that are valid and inheritable, never the other inheritable handles this process has open (every C
// runtime file stream is one), so it cannot keep an unrelated file locked.
// job: the child belongs to it from its first instruction. Attaching it after creation leaves a suspended orphan when
// this process ends in between.
// It works for the game that counts here (foundation/target_game.hpp), also when another one is chosen meanwhile.
// On failure GetLastError() holds the reason.
inline bool spawn_process(const wchar_t *application, wchar_t *command, DWORD flags, const wchar_t *directory,
                          const STARTUPINFOW &startup, PROCESS_INFORMATION &process, HANDLE job = nullptr)
{
    std::array<HANDLE, 3> inherited{};
    std::size_t count = 0;
    if (startup.dwFlags & STARTF_USESTDHANDLES)
        for (HANDLE handle : {startup.hStdInput, startup.hStdOutput, startup.hStdError})
        {
            DWORD state = 0;
            if (!handle || handle == INVALID_HANDLE_VALUE || !GetHandleInformation(handle, &state) ||
                !(state & HANDLE_FLAG_INHERIT))
                continue;
            const auto end = inherited.begin() + count;
            if (std::find(inherited.begin(), end, handle) == end)
                inherited[count++] = handle;
        }
    STARTUPINFOEXW extended{};
    extended.StartupInfo = startup;
    extended.StartupInfo.cb = sizeof(extended);
    const DWORD attributes = (count ? 1 : 0) + (job ? 1 : 0);
    std::unique_ptr<unsigned char[]> storage;
    if (attributes)
    {
        SIZE_T bytes = 0;
        InitializeProcThreadAttributeList(nullptr, attributes, 0, &bytes);
        storage = std::make_unique<unsigned char[]>(bytes);
        const auto list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.get());
        if (!InitializeProcThreadAttributeList(list, attributes, 0, &bytes))
            return false;
        extended.lpAttributeList = list;
    }
    auto environment = target_games::child_environment();
    const bool started =
        (!count || UpdateProcThreadAttribute(extended.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                             inherited.data(), count * sizeof(HANDLE), nullptr, nullptr)) &&
        (!job || UpdateProcThreadAttribute(extended.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST, &job,
                                           sizeof(job), nullptr, nullptr)) &&
        CreateProcessW(application, command, nullptr, nullptr, count != 0, flags | EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT,
                       environment.data(), directory, &extended.StartupInfo, &process);
    const DWORD error = GetLastError();
    if (extended.lpAttributeList)
        DeleteProcThreadAttributeList(extended.lpAttributeList);
    SetLastError(error);
    return started;
}
}
