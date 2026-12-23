#pragma once
// Optional diagnostic stack sampler (RUT_LOADTIME_SAMPLE=<file>): samples one thread and
// writes inclusive per-function sample counts. Header-only; used by offscreen preview paths.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dbghelp.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <string>
#include <thread>
#include <vector>
#pragma comment(lib, "dbghelp.lib")
namespace rsr
{
class LoadSampler
{
    HANDLE target{};
    std::atomic_bool stop{};
    std::thread worker;
    std::map<DWORD64, unsigned> inclusive, self;
    unsigned samples{};
    const char *path{};

  public:
    LoadSampler()
    {
        path = std::getenv("RUT_LOADTIME_SAMPLE");
        if (!path || !*path)
            return;
        if (!DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &target, 0, FALSE,
                             DUPLICATE_SAME_ACCESS))
        {
            target = nullptr;
            return;
        }
        SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
        SymInitialize(GetCurrentProcess(), nullptr, TRUE);
        worker = std::thread([this] {
            // Allocated before the target is suspended: a suspended thread may hold the heap lock.
            std::vector<DWORD64> pcs;
            pcs.reserve(128);
            while (!stop)
            {
                Sleep(10);
                pcs.clear();
                if (SuspendThread(target) == DWORD(-1))
                    continue;
                CONTEXT c{};
                c.ContextFlags = CONTEXT_FULL;
                if (GetThreadContext(target, &c))
                {
                    STACKFRAME64 f{};
                    f.AddrPC.Offset = c.Rip;
                    f.AddrPC.Mode = AddrModeFlat;
                    f.AddrFrame.Offset = c.Rbp;
                    f.AddrFrame.Mode = AddrModeFlat;
                    f.AddrStack.Offset = c.Rsp;
                    f.AddrStack.Mode = AddrModeFlat;
                    for (int i = 0;
                         i < 128 && StackWalk64(IMAGE_FILE_MACHINE_AMD64, GetCurrentProcess(), target, &f, &c, nullptr,
                                                SymFunctionTableAccess64, SymGetModuleBase64, nullptr);
                         ++i)
                        if (f.AddrPC.Offset)
                            pcs.push_back(f.AddrPC.Offset);
                }
                ResumeThread(target);
                ++samples;
                std::set<DWORD64> seen;
                bool first = true;
                for (auto pc : pcs)
                {
                    char buffer[sizeof(SYMBOL_INFO) + 256]{};
                    auto *s = reinterpret_cast<SYMBOL_INFO *>(buffer);
                    s->SizeOfStruct = sizeof(SYMBOL_INFO);
                    s->MaxNameLen = 255;
                    DWORD64 d = 0;
                    DWORD64 key = SymFromAddr(GetCurrentProcess(), pc, &d, s) ? s->Address : pc;
                    if (first)
                    {
                        ++self[key];
                        first = false;
                    }
                    if (seen.insert(key).second)
                        ++inclusive[key];
                }
            }
        });
    }
    ~LoadSampler()
    {
        if (!target)
            return;
        stop = true;
        worker.join();
        FILE *out = std::fopen(path, "wb");
        if (!out)
        {
            SymCleanup(GetCurrentProcess());
            CloseHandle(target);
            return;
        }
        auto dump = [&](const char *title, const std::map<DWORD64, unsigned> &m) {
            std::vector<std::pair<unsigned, DWORD64>> v;
            for (auto [k, n] : m)
                v.push_back({n, k});
            std::sort(v.rbegin(), v.rend());
            std::fprintf(out, "== %s (%u samples)\n", title, samples);
            for (std::size_t i = 0; i < v.size(); ++i)
            {
                char buffer[sizeof(SYMBOL_INFO) + 256]{};
                auto *s = reinterpret_cast<SYMBOL_INFO *>(buffer);
                s->SizeOfStruct = sizeof(SYMBOL_INFO);
                s->MaxNameLen = 255;
                DWORD64 d = 0;
                std::fprintf(out, "%6u %5.1f%%  %s\n", v[i].first, 100. * v[i].first / std::max(1u, samples),
                             SymFromAddr(GetCurrentProcess(), v[i].second, &d, s) ? s->Name : "?");
            }
        };
        dump("inclusive", inclusive);
        dump("self", self);
        std::fclose(out);
        SymCleanup(GetCurrentProcess());
        CloseHandle(target);
    }
};
}
