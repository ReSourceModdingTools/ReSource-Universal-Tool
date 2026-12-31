#pragma once
// Optional diagnostic stack sampler (RUT_LOADTIME_SAMPLE=<file>): samples one thread and
// writes inclusive per-function sample counts. Header-only; used by offscreen preview paths.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "foundation/stack_sample.hpp"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <string>
#include <thread>
#include <vector>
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
        stack_sample::load_names();
        worker = std::thread([this] {
            std::vector<DWORD64> pcs;
            while (!stop)
            {
                Sleep(10);
                stack_sample::take(target, pcs);
                if (pcs.empty())
                    continue;
                ++samples;
                std::set<DWORD64> seen;
                bool first = true;
                for (auto pc : pcs)
                {
                    const DWORD64 key = stack_sample::place(pc).function;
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
                std::fprintf(out, "%6u %5.1f%%  %s\n", v[i].first, 100. * v[i].first / std::max(1u, samples),
                             stack_sample::place(v[i].second).name.c_str());
            }
        };
        dump("inclusive", inclusive);
        dump("self", self);
        std::fclose(out);
        CloseHandle(target);
    }
};
}
