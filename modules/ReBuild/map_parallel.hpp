#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "foundation/job_log.hpp"
#include "foundation/runtime_settings.hpp"
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace rsr::map::parallel
{
// Runs fn(begin,end) over [0,n) split across the hardware threads (inline when small or single core).
// A below-normal caller (the background viewport build) keeps one hardware thread free for the render thread and
// runs its helpers at its own priority (pool threads do not inherit it; restored after each range).
// Persistent helping executor for parallel_ranges (normal-priority callers): physical cores minus two workers,
// created once and sized from the detected core count. The caller claims parts as well, so nested calls cannot
// deadlock (a waiting caller only waits on parts that another thread is already running). Replaces one
// std::async per part per call.
struct RangeBatch
{
    std::function<void(std::size_t)> part;
    std::size_t parts{};
    std::atomic<std::size_t> next{0};
    std::size_t done{};
    std::mutex m;
    std::condition_variable cv;
    std::exception_ptr failure;
    bool work()
    {
        const std::size_t i = next.fetch_add(1, std::memory_order_relaxed);
        if (i >= parts)
            return false;
        std::exception_ptr f;
        try
        {
            part(i);
        }
        catch (...)
        {
            f = std::current_exception();
        }
        std::lock_guard l(m);
        if (f && !failure)
            failure = f;
        if (++done == parts)
            cv.notify_all();
        return true;
    }
};
class RangePool
{
    std::mutex m;
    std::condition_variable cv;
    std::deque<std::shared_ptr<RangeBatch>> queue;
    std::size_t count{};
    static std::size_t physical_cores()
    {
        DWORD bytes = 0;
        GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &bytes);
        std::vector<char> buffer(bytes);
        std::size_t cores = 0;
        if (bytes && GetLogicalProcessorInformationEx(
                         RelationProcessorCore,
                         reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buffer.data()), &bytes))
            for (DWORD at = 0; at < bytes;)
            {
                auto *info = reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buffer.data() + at);
                if (info->Relationship == RelationProcessorCore)
                    ++cores;
                at += info->Size;
            }
        return cores ? cores : std::max(1u, std::thread::hardware_concurrency() / 2);
    }
    void loop()
    {
        for (;;)
        {
            std::shared_ptr<RangeBatch> b;
            {
                std::unique_lock l(m);
                cv.wait(l, [&] { return !queue.empty(); });
                b = queue.front();
                if (b->next.load(std::memory_order_relaxed) >= b->parts)
                {
                    queue.pop_front();
                    continue;
                }
            }
            while (b->work())
            {
            }
        }
    }
    RangePool()
    {
        const std::size_t cores = physical_cores();
        count = cores > 2 ? cores - 2 : 1;
        for (std::size_t i = 0; i < count; ++i)
            std::thread([this] {
                SetThreadDescription(GetCurrentThread(), L"rut-range");
                loop();
            }).detach();
    }

  public:
    static RangePool &get()
    {
        static RangePool *pool = new RangePool;
        return *pool;
    } /* never destroyed: detached workers outlive static destruction */
    std::size_t workers() const { return count; }
    void post(std::function<void()> fn)
    {
        auto batch = std::make_shared<RangeBatch>();
        batch->parts = 1;
        batch->part = [fn = std::move(fn)](std::size_t) {
            fn();
        };
        {
            std::lock_guard lock(m);
            queue.push_back(std::move(batch));
        }
        cv.notify_one();
    }
    void run(std::size_t parts, std::function<void(std::size_t)> part)
    {
        auto b = std::make_shared<RangeBatch>();
        b->part = std::move(part);
        b->parts = parts;
        {
            std::lock_guard l(m);
            queue.push_back(b);
        }
        cv.notify_all();
        while (b->work())
        {
        }
        {
            std::unique_lock l(b->m);
            b->cv.wait(l, [&] { return b->done == b->parts; });
        }
        if (b->failure)
            std::rethrow_exception(b->failure);
    }
};
template <class F> void parallel_ranges(std::size_t n, std::size_t grain, F &&fn)
{
    const int priority = GetThreadPriority(GetCurrentThread());
    const bool background = priority != THREAD_PRIORITY_ERROR_RETURN && priority < THREAD_PRIORITY_NORMAL;
    static const bool pooled = [] {
        const char *v = rsr::env_setting("RSR_RANGE_POOL");
        return !(v && *v == '0');
    }();
    if (pooled && !background)
    {
        auto &pool = RangePool::get();
        const std::size_t parts = std::min(pool.workers() + 1, grain ? (n + grain - 1) / grain : pool.workers() + 1);
        if (parts <= 1)
        {
            if (n)
                fn(std::size_t{0}, n);
            return;
        }
        const std::size_t step = (n + parts - 1) / parts;
        pool.run((n + step - 1) / step, [&fn, step, n](std::size_t i) { fn(i * step, std::min(n, (i + 1) * step)); });
        return;
    }
    const std::size_t hw = std::max<std::size_t>(
        1, std::thread::hardware_concurrency() - (background && std::thread::hardware_concurrency() > 2 ? 1 : 0));
    const std::size_t parts = std::min(hw, grain ? (n + grain - 1) / grain : hw);
    if (parts <= 1)
    {
        if (n)
            fn(std::size_t{0}, n);
        return;
    }
    const std::size_t step = (n + parts - 1) / parts;
    std::vector<std::future<void>> jobs;
    jobs.reserve(parts);
    struct Priority
    {
        int old = THREAD_PRIORITY_ERROR_RETURN;
        Priority(bool on, int p)
        {
            if (on)
            {
                old = GetThreadPriority(GetCurrentThread());
                SetThreadPriority(GetCurrentThread(), p);
            }
        }
        ~Priority()
        {
            if (old != THREAD_PRIORITY_ERROR_RETURN)
                SetThreadPriority(GetCurrentThread(), old);
        }
    };
    for (std::size_t begin = step; begin < n; begin += step)
        jobs.push_back(
            std::async(std::launch::async, [&fn, begin, end = std::min(n, begin + step), background, priority,
                                            place = rsr::job_log::here] {
                const rsr::job_log::Bind bound(place);
                Priority scope(background, priority);
                fn(begin, end);
            }));
    std::exception_ptr failure;
    try
    {
        fn(std::size_t{0}, std::min(n, step));
    }
    catch (...)
    {
        failure = std::current_exception();
    }
    for (auto &job : jobs)
        try
        {
            job.get();
        }
        catch (...)
        {
            if (!failure)
                failure = std::current_exception();
        }
    if (failure)
        std::rethrow_exception(failure);
}
// Runs fn(i) for each i in [0,n) with dynamic load balancing across the hardware threads.
template <class F> void parallel_items(std::size_t n, F &&fn)
{
    const std::size_t workers = std::min<std::size_t>(std::max(1u, std::thread::hardware_concurrency()), n);
    if (workers <= 1)
    {
        for (std::size_t i = 0; i < n; ++i)
            fn(i);
        return;
    }
    std::atomic<std::size_t> next{0};
    auto run = [&] {
        for (std::size_t i; (i = next.fetch_add(1)) < n;)
            fn(i);
    };
    parallel_ranges(workers, 1, [&](std::size_t, std::size_t) { run(); });
}
}
