#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "foundation/job_log.hpp"
#include "foundation/map_parallel.hpp"
#include "foundation/runtime_settings.hpp"
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdlib>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace rsr::map::parallel
{
// Runs fn(begin,end) over [0,n) in pieces of at least `grain` on the shared pool (map_parallel_for): a thread takes the
// next piece when it is done with its last one, so a slow piece holds nobody up. Each piece begins at a multiple of
// the first one's length; grain 1 with few items gives 1 item per piece.
// On the thread that draws the window the loop is prompt. A below-normal caller (the background viewport build) keeps
// one thread free for the render thread and runs its pieces at its own priority, whichever thread takes them.
template <class F>
void parallel_ranges(std::size_t n, std::size_t grain, F &&fn,
                     const std::source_location &where = std::source_location::current())
{
    if (!n)
        return;
    const int priority = GetThreadPriority(GetCurrentThread());
    const bool background = priority != THREAD_PRIORITY_ERROR_RETURN && priority < THREAD_PRIORITY_NORMAL;
    ParallelOptions options;
    options.memory_budget_bytes = map_parallel_max_memory; // the pieces write into what their caller holds
    options.bytes_per_worker = 1;
    options.prompt = map_on_drawing_thread();
    const std::size_t threads = map_worker_hard_limit;
    if (background && threads > 1)
        options.workers = unsigned(threads - 1);
    const std::size_t step = std::max({grain, std::size_t(1), (n + threads * 4 - 1) / (threads * 4)});
    const std::size_t pieces = (n + step - 1) / step;
    if (pieces == 1)
    {
        fn(std::size_t{0}, n);
        return;
    }
    struct Priority
    {
        int old = THREAD_PRIORITY_ERROR_RETURN;
        Priority(bool on, int wanted)
        {
            if (!on)
                return;
            if (const int now = GetThreadPriority(GetCurrentThread()); now != wanted)
            {
                old = now;
                SetThreadPriority(GetCurrentThread(), wanted);
            }
        }
        ~Priority()
        {
            if (old != THREAD_PRIORITY_ERROR_RETURN)
                SetThreadPriority(GetCurrentThread(), old);
        }
    };
    map_parallel_for(
        pieces, options,
        [&](std::size_t piece) {
            const Priority scope(background, priority);
            fn(piece * step, std::min(n, (piece + 1) * step));
        },
        where);
}
// Runs fn(i) for each i in [0,n), one by one, on the shared pool.
template <class F>
void parallel_items(std::size_t n, F &&fn, const std::source_location &where = std::source_location::current())
{
    parallel_ranges(
        n, 1,
        [&](std::size_t begin, std::size_t end) {
            for (auto i = begin; i < end; ++i)
                fn(i);
        },
        where);
}
}
