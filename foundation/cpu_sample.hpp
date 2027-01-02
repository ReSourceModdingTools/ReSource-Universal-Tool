#pragma once
// RUT_CPU_SAMPLE=<file>: where a command spends its processor time, over all its threads. Each thread's stack is looked
// at again and again and counts with the processor cycles the thread used since the last look, so a thread that waits
// counts nothing. The file lists the functions with their share, with and without what they call. Diagnostics only.
#include "foundation/stack_sample.hpp"
#include <tlhelp32.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <thread>
namespace rsr
{
class CpuSample
{
    struct Seen
    {
        HANDLE thread{};
        ULONG64 cycles = 0;
    };
    const char *path_ = std::getenv("RUT_CPU_SAMPLE");
    std::atomic_bool stop_{};
    std::thread worker_;
    std::map<std::vector<DWORD64>, ULONG64> stacks_;
    std::map<DWORD, Seen> threads_;
    unsigned looks_ = 0;

    void look()
    {
        ++looks_;
        const HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        if (all == INVALID_HANDLE_VALUE)
            return;
        THREADENTRY32 entry{sizeof entry};
        for (BOOL more = Thread32First(all, &entry); more; more = Thread32Next(all, &entry))
            if (entry.th32OwnerProcessID == GetCurrentProcessId() && entry.th32ThreadID != GetCurrentThreadId())
                if (auto &seen = threads_[entry.th32ThreadID]; !seen.thread)
                    seen.thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE,
                                             entry.th32ThreadID);
        CloseHandle(all);
        std::vector<DWORD64> stack;
        for (auto &[id, seen] : threads_)
        {
            ULONG64 cycles = 0;
            if (!seen.thread || !QueryThreadCycleTime(seen.thread, &cycles) || cycles == seen.cycles)
                continue;
            const auto used = cycles - std::exchange(seen.cycles, cycles);
            stack_sample::take(seen.thread, stack);
            stacks_[stack] += used;
        }
    }

  public:
    CpuSample()
    {
        if (!path_ || !*path_)
            return;
        stack_sample::load_names();
        worker_ = std::thread([this] {
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
            while (!stop_)
            {
                Sleep(10);
                look();
            }
        });
    }
    ~CpuSample() { finish(); }
    void finish()
    {
        if (!worker_.joinable())
            return;
        stop_ = true;
        worker_.join();
        std::map<std::string, ULONG64> within, self;
        std::map<DWORD64, std::string> names;
        ULONG64 total = 0, waited = 0;
        for (const auto &[stack, cycles] : stacks_)
        {
            // What a thread did before it began to wait is not in its stack any more.
            if (const auto top = stack.empty() ? std::string() : stack_sample::place(stack[0]).name;
                top.find("Wait") != top.npos || top.find("Sleep") != top.npos)
            {
                waited += cycles;
                continue;
            }
            total += cycles;
            std::set<std::string> counted;
            for (std::size_t i = 0; i < stack.size(); ++i)
            {
                auto &name = names[stack[i]];
                if (name.empty())
                {
                    const auto place = stack_sample::place(stack[i]);
                    name = place.module + " " + place.name;
                }
                if (!i)
                    self[name] += cycles;
                if (counted.insert(name).second)
                    within[name] += cycles;
            }
        }
        FILE *out = nullptr;
        if (fopen_s(&out, path_, "wb") || !out)
            return;
        const auto write = [&](const char *title, const std::map<std::string, ULONG64> &rows) {
            std::fprintf(out, "== %s, %u looks, %.1f G cycles, and %.1f G of threads that were waiting when looked at\n",
                         title, looks_, double(total) / 1e9, double(waited) / 1e9);
            std::vector<std::pair<ULONG64, std::string>> sorted;
            for (const auto &[name, cycles] : rows)
                sorted.emplace_back(cycles, name);
            std::ranges::sort(sorted, std::greater{});
            for (const auto &[cycles, name] : sorted)
                std::fprintf(out, "%6.2f%%  %s\n", 100. * double(cycles) / double(std::max<ULONG64>(total, 1)), name.c_str());
        };
        write("with what they call", within);
        write("alone", self);
        std::fclose(out);
    }
};
}
