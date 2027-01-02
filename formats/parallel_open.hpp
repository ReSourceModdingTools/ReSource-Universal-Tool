#pragma once
#include "foundation/core.hpp"
#include "foundation/map_parallel.hpp"
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <exception>
#include <functional>
#include <mutex>
#include <source_location>
namespace rsr
{
// The budget of a loop whose items hold memory and that nobody limits: half of the memory that is free when it begins,
// and an item that is no larger than half of what is free when it starts. What is estimated is smaller than what is
// held in the end (packages are counted packed), and other programs need memory too.
inline constexpr std::uint64_t measured_memory = UINT64_MAX - 1;
// Runs work(i) for every i in [0,count) on the shared pool (map_parallel_for), started in the order of their index.
// cost(i) is the estimated bytes item i holds while it runs; items start only while the bytes in flight stay within
// budget (an item larger than the budget runs alone), and one that waits for that gives its core to others.
// Callers write results by index, so output order matches input order regardless of completion order.
// If any item throws, remaining items are not started and the exception from the lowest failing index is rethrown.
template <class Work>
void parallel_for_budgeted(std::size_t count, const std::function<std::uint64_t(std::size_t)> &cost,
                           std::uint64_t budget, Work &&work, unsigned limit = 0,
                           const std::source_location &where = std::source_location::current())
{
    if (count <= 1 || limit == 1)
    {
        for (std::size_t i = 0; i < count; ++i)
            work(i);
        return;
    }
    std::atomic_size_t next{0};
    std::atomic_bool stop{};
    std::mutex mutex;
    std::condition_variable ready;
    std::uint64_t inflight = 0;
    std::exception_ptr failure;
    std::size_t failure_index = SIZE_MAX;
    const auto failed = [&](std::size_t i) {
        std::lock_guard lock(mutex);
        if (i < failure_index)
            failure_index = i, failure = std::current_exception();
        stop = true;
        ready.notify_all();
    };
    const bool measured = cost && budget == measured_memory;
    if (measured)
        budget = available_physical_memory() / 2;
    const auto fits = [&](std::uint64_t bytes) {
        return stop || !inflight ||
               (inflight + bytes <= budget && (!measured || bytes <= available_physical_memory() / 2));
    };
    const auto enter = [&](std::uint64_t bytes) {
        std::unique_lock lock(mutex);
        if (fits(bytes))
        {
            inflight += bytes;
            return;
        }
        lock.unlock(); // never held while the pool is asked for anything
        map::PermitPause pause;
        lock.lock();
        ready.wait(lock, [&] { return fits(bytes); });
        inflight += bytes;
        lock.unlock();
    };
    map::ParallelOptions options;
    options.workers = limit;
    options.memory_budget_bytes = map::map_parallel_max_memory; // what an item holds is counted by its cost
    options.bytes_per_worker = 1;
    map::map_parallel_for(
        count, options,
        [&](std::size_t) {
            if (stop)
                return;
            const auto i = next.fetch_add(1);
            std::uint64_t bytes = 0;
            bool entered = false;
            try
            {
                if (cost)
                {
                    bytes = std::min(cost(i), budget);
                    enter(bytes);
                    entered = true;
                }
                if (!stop)
                    work(i);
            }
            catch (...)
            {
                failed(i);
            }
            if (entered)
            {
                {
                    std::lock_guard lock(mutex);
                    inflight -= bytes;
                }
                ready.notify_all();
            }
        },
        where);
    if (failure)
        std::rethrow_exception(failure);
}
// The budget of loops that open packages, whose cost is their size on disk.
inline constexpr std::uint64_t parallel_package_budget = measured_memory;
inline std::uint64_t package_file_cost(const fs::path &path)
{
    std::error_code error;
    const auto size = fs::file_size(path, error);
    return error ? 0 : size;
}
}
