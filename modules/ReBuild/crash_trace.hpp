#pragma once
// RSR_CRASH_TRACE=1: a process-wide vectored handler that prints the faulting thread's symbolised stack to stderr on an
// access violation / illegal instruction / stack overflow / divide by zero / stack buffer overrun (first chance),
// then lets the crash proceed. Diagnostic only.
#include <cstdio>
#include "foundation/runtime_settings.hpp"
#include <cstdlib>
#include <windows.h>
#include <dbghelp.h>
#pragma comment(lib, "dbghelp.lib")
namespace rsr::crash_trace
{
inline LONG CALLBACK handler(EXCEPTION_POINTERS *info)
{
    const DWORD code = info->ExceptionRecord->ExceptionCode;
    if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_ILLEGAL_INSTRUCTION &&
        code != EXCEPTION_STACK_OVERFLOW && code != EXCEPTION_INT_DIVIDE_BY_ZERO && code != STATUS_STACK_BUFFER_OVERRUN)
        return EXCEPTION_CONTINUE_SEARCH;
    static volatile LONG once = 0;
    if (InterlockedExchange(&once, 1))
        return EXCEPTION_CONTINUE_SEARCH;
    HANDLE process = GetCurrentProcess();
    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES);
    SymInitialize(process, nullptr, TRUE);
    CONTEXT context = *info->ContextRecord;
    STACKFRAME64 frame{};
    frame.AddrPC.Offset = context.Rip;
    frame.AddrPC.Mode = AddrModeFlat;
    frame.AddrFrame.Offset = context.Rbp;
    frame.AddrFrame.Mode = AddrModeFlat;
    frame.AddrStack.Offset = context.Rsp;
    frame.AddrStack.Mode = AddrModeFlat;
    std::fprintf(stderr, "crash: code %08lx at %p thread %lu\n", code, info->ExceptionRecord->ExceptionAddress,
                 GetCurrentThreadId());
    // Walk the whole stack; stop when the unwinder ends or stops making progress (corrupt frames).
    DWORD64 previousStack = 0;
    for (int depth = 0; StackWalk64(IMAGE_FILE_MACHINE_AMD64, process, GetCurrentThread(), &frame, &context, nullptr,
                                    SymFunctionTableAccess64, SymGetModuleBase64, nullptr);
         ++depth)
    {
        if (!frame.AddrPC.Offset || (depth && frame.AddrStack.Offset <= previousStack))
            break;
        previousStack = frame.AddrStack.Offset;
        char buffer[sizeof(SYMBOL_INFO) + 512]{};
        auto *symbol = reinterpret_cast<SYMBOL_INFO *>(buffer);
        symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
        symbol->MaxNameLen = 511;
        DWORD64 displacement = 0;
        IMAGEHLP_LINE64 line{};
        line.SizeOfStruct = sizeof line;
        DWORD line_offset = 0;
        const bool named = SymFromAddr(process, frame.AddrPC.Offset, &displacement, symbol);
        const bool lined = SymGetLineFromAddr64(process, frame.AddrPC.Offset, &line_offset, &line);
        std::fprintf(stderr, "crash:  #%02d %s+0x%llx %s:%lu\n", depth, named ? symbol->Name : "?",
                     (unsigned long long)displacement, lined ? line.FileName : "", lined ? line.LineNumber : 0ul);
    }
    std::fflush(stderr);
    return EXCEPTION_CONTINUE_SEARCH;
}
inline void install()
{
    static const bool done = [] {
        const char *v = rsr::env_setting("RSR_CRASH_TRACE");
        if (v && v[0] && v[0] != '0')
            AddVectoredExceptionHandler(1, handler);
        return true;
    }();
    (void)done;
}
}
