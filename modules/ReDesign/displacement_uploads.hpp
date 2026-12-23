#pragma once
#include <algorithm>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <future>
#include <map>
#include <mutex>
#include <thread>
#include <vector>

namespace rsr::detail
{
// One queue per package/device cache. No immediate-context calls or frame pump.
// The cache owns the workers and drains them before its texture store goes away.
template <class View> class DisplacementUploads
{
    using Ticket = std::shared_future<View>;
    std::mutex mutex;
    std::condition_variable changed;
    std::map<std::uint64_t, Ticket> tickets;
    std::deque<std::packaged_task<void()>> jobs;
    std::vector<std::thread> workers;
    std::size_t idle = 0;
    bool closing = false;

    void run()
    {
        for (;;)
        {
            std::unique_lock lock(mutex);
            ++idle;
            changed.wait(lock, [&] { return closing || !jobs.empty(); });
            --idle;
            if (jobs.empty())
                return;
            auto job = std::move(jobs.front());
            jobs.pop_front();
            lock.unlock();
            job();
        }
    }

  public:
    ~DisplacementUploads()
    {
        {
            std::lock_guard lock(mutex);
            closing = true;
        }
        changed.notify_all();
        for (auto &worker : workers)
            worker.join();
    }

    template <class Load> Ticket request(std::uint64_t id, Load load)
    {
        std::unique_lock lock(mutex);
        if (auto it = tickets.find(id); it != tickets.end())
            return it->second;
        std::promise<View> result;
        auto ticket = result.get_future().share();
        tickets.emplace(id, ticket);
        try
        {
            jobs.emplace_back([this, id, load = std::move(load), result = std::move(result)]() mutable {
                try
                {
                    result.set_value(load());
                }
                catch (...)
                {
                    std::lock_guard guard(mutex);
                    tickets.erase(id); // a subsequent discovery may retry
                    result.set_exception(std::current_exception());
                }
            });
        }
        catch (...)
        {
            tickets.erase(id);
            throw;
        }
        // Grow only while every worker is busy, up to the machine's hardware threads.
        const std::size_t limit = std::max(1u, std::thread::hardware_concurrency());
        if (idle < jobs.size() && workers.size() < limit)
            workers.emplace_back([this] { run(); });
        lock.unlock();
        changed.notify_one();
        return ticket;
    }
};
}
