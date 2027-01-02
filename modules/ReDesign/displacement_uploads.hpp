#pragma once
#include "foundation/map_parallel.hpp"
#include <cstdint>
#include <future>
#include <map>
#include <memory>
#include <mutex>

namespace rsr::detail
{
// One queue per package/device cache. No immediate-context calls or frame pump.
// Each upload is one job of the shared pool. The cache drains them before its texture store goes away.
template <class View> class DisplacementUploads
{
    using Ticket = std::shared_future<View>;
    std::mutex mutex;
    std::map<std::uint64_t, Ticket> tickets;
    map::PostedJobs posted; // last: its jobs use the rest

  public:
    template <class Load> Ticket request(std::uint64_t id, Load load)
    {
        auto result = std::make_shared<std::promise<View>>();
        Ticket ticket;
        {
            std::lock_guard lock(mutex);
            if (auto it = tickets.find(id); it != tickets.end())
                return it->second;
            ticket = result->get_future().share();
            tickets.emplace(id, ticket);
        }
        const auto forget = [this, id] {
            std::lock_guard lock(mutex);
            tickets.erase(id); // a subsequent discovery may retry
        };
        try
        {
            posted.post([load = std::move(load), result, forget]() mutable {
                try
                {
                    result->set_value(load());
                }
                catch (...)
                {
                    forget();
                    result->set_exception(std::current_exception());
                }
            });
        }
        catch (...)
        {
            forget();
            result->set_exception(std::current_exception()); // for those who got the ticket meanwhile
            throw;
        }
        return ticket;
    }
};
}
