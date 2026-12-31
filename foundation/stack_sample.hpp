#pragma once
// The stack of another thread of this program, taken while it runs. Diagnostics only.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dbghelp.h>
#include <string>
#include <vector>
#pragma comment(lib, "dbghelp.lib")
namespace rsr::stack_sample
{
inline constexpr unsigned kDepth = 128; // frames of 1 sample; deeper ones are left out

// Stops the thread for the walk. Until it runs again nothing here takes a lock or memory: the stopped thread may hold
// the heap.
inline void take(HANDLE thread, std::vector<DWORD64> &pcs)
{
    pcs.clear();
    pcs.reserve(kDepth);
    if (SuspendThread(thread) == DWORD(-1))
        return;
    CONTEXT c{};
    c.ContextFlags = CONTEXT_FULL;
    if (GetThreadContext(thread, &c))
        for (DWORD64 before = 0; c.Rip && c.Rsp > before && pcs.size() < kDepth;)
        {
            before = c.Rsp;
            pcs.push_back(c.Rip);
            DWORD64 base = 0, frame = 0;
            void *data = nullptr;
            if (auto *const entry = RtlLookupFunctionEntry(c.Rip, &base, nullptr))
                RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, c.Rip, entry, &c, &data, &frame, nullptr);
            else // a function without a frame: the return address is on top of the stack
            {
                SIZE_T got = 0;
                if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void *>(c.Rsp), &c.Rip, sizeof c.Rip, &got,
                                       nullptr))
                    break;
                c.Rsp += 8;
            }
        }
    ResumeThread(thread);
}
// dbghelp is used by 1 thread at a time; the caller sees to that.
inline void load_names()
{
    static const bool once = [] {
        SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES);
        return SymInitialize(GetCurrentProcess(), nullptr, TRUE) != FALSE;
    }();
    (void)once;
}
struct Place
{
    DWORD64 function = 0; // start of the function, or the address itself when it has no name
    std::string name, module;
    bool ours = false; // in this program, not in a DLL
};
inline Place place(DWORD64 pc)
{
    Place p{pc, "?", "", false};
    char buffer[sizeof(SYMBOL_INFO) + 512]{};
    auto *s = reinterpret_cast<SYMBOL_INFO *>(buffer);
    s->SizeOfStruct = sizeof(SYMBOL_INFO);
    s->MaxNameLen = 511;
    DWORD64 off = 0;
    if (SymFromAddr(GetCurrentProcess(), pc, &off, s))
        p.function = s->Address, p.name = s->Name;
    HMODULE module = nullptr;
    char path[MAX_PATH]{};
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCSTR>(pc), &module) &&
        GetModuleFileNameA(module, path, MAX_PATH))
        p.module = std::string(path).substr(std::string(path).find_last_of('\\') + 1);
    p.ours = module && module == GetModuleHandleW(nullptr);
    return p;
}
}
