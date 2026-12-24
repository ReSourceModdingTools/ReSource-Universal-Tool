#include "way_search.hpp"

#include <algorithm>
#include <utility>

namespace npci
{
namespace
{
bool fits(const SpotSearch& search, const Vec3& around, std::uint64_t only, const Vec3& from,
          const SearchLimits& limits)
{
    return search.only == only && distance(search.last_around, around) <= limits.reach &&
           distance(search.last_from, from) <= limits.reach;
}

// A result he has not seen yet is never too old, or a soldier who thinks seldom would search for ever.
bool too_old(const SpotSearch& search, double now, const SearchLimits& limits)
{
    return search.done() && search.used && now - search.ended > limits.keep_s;
}

void drop_all(SpotSearch& search, const std::function<void(std::uint64_t)>& drop)
{
    // Taken out first: nothing that still arrives counts.
    const std::map<std::uint64_t, std::uint64_t> running = std::move(search.running);
    search.running.clear();
    for (const auto& [ticket, spot] : running)
        drop(ticket);
}
} // namespace

const SpotSearch* SpotSearches::look(const Vec3& around, std::uint64_t only, const Vec3& from, double now,
                                     const SearchLimits& limits, const SearchPorts& ports)
{
    const auto known = std::find_if(searches_.begin(), searches_.end(), [&](const std::shared_ptr<SpotSearch>& at) {
        return fits(*at, around, only, from, limits) && !too_old(*at, now, limits);
    });
    std::shared_ptr<SpotSearch> search;
    if (known != searches_.end())
        search = *known;
    else
    {
        search = std::make_shared<SpotSearch>();
        search->around = around;
        search->only = only;
        search->from = from;
        search->begun = now;
        searches_.push_back(search);
        std::vector<std::uint64_t> ways;
        ports.find(*search, ways);
        for (const std::uint64_t spot : ways)
        {
            const auto goal = std::find_if(search->spots.begin(), search->spots.end(),
                                           [&](const SpotChoice& at) { return at.id == spot; });
            if (goal == search->spots.end())
                continue;
            const std::weak_ptr<SpotSearch> held = search;
            const std::uint64_t ticket =
                ports.ask(goal->position, limits.wait_s > 0 ? now + limits.wait_s : 0.0,
                          [held](std::uint64_t answered, const spatial::Route& route) {
                              const std::shared_ptr<SpotSearch> of = held.lock();
                              if (!of)
                                  return;
                              const auto asked = of->running.find(answered);
                              if (asked == of->running.end())
                                  return;
                              if (route.found)
                                  of->routes[asked->second] = route;
                              of->running.erase(asked);
                          });
            if (ticket != 0)
                search->running[ticket] = spot;
        }
    }
    search->wanted = now;
    if (!search->used)
    {
        search->last_around = around;
        search->last_from = from;
    }
    if (!search->done() && limits.wait_s > 0 && now - search->begun >= limits.wait_s)
        drop_all(*search, ports.drop);
    if (!search->done())
        return nullptr;
    if (!search->used)
        search->ended = now;
    search->used = true;
    return search.get();
}

const SpotSearch* SpotSearches::find(const Vec3& around, std::uint64_t only, const Vec3& from,
                                     const SearchLimits& limits) const
{
    // The youngest: an older 1 of the same place may still wait to be swept.
    for (auto at = searches_.rbegin(); at != searches_.rend(); ++at)
        if ((*at)->done() && fits(**at, around, only, from, limits))
            return at->get();
    return nullptr;
}

void SpotSearches::sweep(double since, double now, const SearchLimits& limits,
                         const std::function<void(std::uint64_t)>& drop)
{
    for (const std::shared_ptr<SpotSearch>& search : searches_)
        if (!search->done() && search->wanted < since)
            drop_all(*search, drop);
    searches_.erase(std::remove_if(searches_.begin(), searches_.end(),
                                   [&](const std::shared_ptr<SpotSearch>& at) {
                                       return too_old(*at, now, limits) || (!at->used && at->wanted < since);
                                   }),
                    searches_.end());
}

void SpotSearches::clear(const std::function<void(std::uint64_t)>& drop)
{
    for (const std::shared_ptr<SpotSearch>& search : searches_)
        drop_all(*search, drop);
    searches_.clear();
}
} // namespace npci
