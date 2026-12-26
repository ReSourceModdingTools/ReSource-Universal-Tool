#pragma once
#include "foundation/core.hpp"
#include "foundation/job_log.hpp"
#ifdef _WIN32
#include "foundation/resource_pool.hpp"
#endif
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <exception>
#include <functional>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>
namespace rsr
{
// Worker count for package decoding: logical CPUs up to the native limit of 64. Package opening is
// mostly decompression (CPU-bound), but each open holds a whole decompressed package in memory, so it is capped.
inline unsigned parallel_package_workers(std::size_t count)
{
#ifdef _WIN32
    const unsigned hardware = native_cpu_limit(); // Includes affinity and the inherited --resource-cpu ceiling.
#else
    const unsigned hardware = std::max(1u, std::thread::hardware_concurrency());
#endif
    return unsigned(std::min<std::size_t>(count, std::min(64u, hardware)));
}
// True on threads owned by parallel_for_budgeted; nested calls then run serially instead of multiplying threads.
inline thread_local bool parallel_budgeted_worker = false;
// Runs work(i) for every i in [0,count) on a bounded pool. cost(i) is the estimated bytes item i holds while it
// runs; items start only while the bytes in flight stay within budget (an item larger than the budget runs alone).
// Callers write results by index, so output order matches input order regardless of completion order.
// If any item throws, remaining items are not started and the exception from the lowest failing index is rethrown.
template <class Work>
void parallel_for_budgeted(std::size_t count, const std::function<std::uint64_t(std::size_t)> &cost,
                           std::uint64_t budget, Work &&work, unsigned limit = 64)
{
    if (!count)
        return;
    const unsigned workers = parallel_budgeted_worker ? 1u : std::min(limit, parallel_package_workers(count));
    if (workers <= 1)
    {
        for (std::size_t i = 0; i < count; ++i)
            work(i);
        return;
    }
    std::atomic_size_t next{0};
    std::mutex mutex;
    std::condition_variable ready;
    std::uint64_t inflight = 0;
    bool stop = false;
    std::exception_ptr failure;
    std::size_t failure_index = SIZE_MAX;
    const auto place = rsr::job_log::here;
    const rsr::job_log::Loop counted(next, count);
    {
        std::vector<std::jthread> pool;
        pool.reserve(workers);
        for (unsigned t = 0; t < workers; ++t)
            pool.emplace_back([&] {
                parallel_budgeted_worker = true;
                const rsr::job_log::Bind bound(place);
                for (;;)
                {
                    const auto i = next.fetch_add(1);
                    if (i >= count)
                        return;
                    std::uint64_t bytes = 0;
                    try
                    {
                        bytes = std::min<std::uint64_t>(cost ? cost(i) : 0, budget);
                    }
                    catch (...)
                    {
                        // A throwing estimate must not escape the thread (std::terminate); fail like work(i) would.
                        std::lock_guard lock(mutex);
                        if (i < failure_index)
                        {
                            failure_index = i;
                            failure = std::current_exception();
                        }
                        stop = true;
                        ready.notify_all();
                        return;
                    }
                    {
                        std::unique_lock lock(mutex);
                        ready.wait(lock, [&] { return stop || inflight == 0 || inflight + bytes <= budget; });
                        if (stop)
                            return;
                        inflight += bytes;
                    }
                    try
                    {
                        work(i);
                    }
                    catch (...)
                    {
                        std::lock_guard lock(mutex);
                        if (i < failure_index)
                        {
                            failure_index = i;
                            failure = std::current_exception();
                        }
                        stop = true;
                    }
                    {
                        std::lock_guard lock(mutex);
                        inflight -= bytes;
                    }
                    ready.notify_all();
                }
            });
    }
    if (failure)
        std::rethrow_exception(failure);
}
// In-flight budget for package opening, measured in on-disk bytes (decompressed packages are larger).
inline constexpr std::uint64_t parallel_package_budget = 1024ull * 1024 * 1024;
inline std::uint64_t package_file_cost(const fs::path &path)
{
    std::error_code error;
    const auto size = fs::file_size(path, error);
    return error ? 0 : size;
}
}
