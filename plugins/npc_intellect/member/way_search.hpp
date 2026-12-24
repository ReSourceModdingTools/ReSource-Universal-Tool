// The searches for ways 1 soldier has running. Spots are found at once, the ways to them are worked out beside the
// game, so he keeps doing what he does until they are known. A search nobody asks for any more is dropped.
// Engine-free: the glue brings the spots and passes the searches on to the world.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <vector>

#include "../../../foundation/ai_spatial/routes.hpp"
#include "planner_core.hpp"

namespace npci
{
struct SpotSearch
{
    Vec3 around;
    std::uint64_t only = 0; // the 1 spot it is about, 0: every spot around the place
    Vec3 from;              // where he stood
    // As asked for last while it ran: somebody on the move asks from somewhere else in every step.
    Vec3 last_around, last_from;
    double begun = 0;
    double ended = 0; // when he first saw that all answers are there
    double wanted = 0; // asked for last
    bool used = false; // its result was seen, from then on it gets old
    std::vector<SpotChoice> spots;
    std::map<std::uint64_t, spatial::Route> routes;  // found, by spot
    std::map<std::uint64_t, std::uint64_t> running; // search of the world, spot

    bool done() const
    {
        return running.empty();
    }
};

struct SearchLimits
{
    double wait_s = 0; // without an answer by then the way counts as not known, 0: he waits for the answer
    double keep_s = 0; // a result he has seen is good for this long
    double reach = 0;  // units he and the place may have moved
};

// How the glue answers. All of it runs on the game's thread.
struct SearchPorts
{
    // Fills the spots and names those whose way has to be searched.
    std::function<void(SpotSearch& search, std::vector<std::uint64_t>& ways)> find;
    using Answer = std::function<void(std::uint64_t ticket, const spatial::Route& route)>;
    // Begins 1 search and gives its number, 0 when there is no way to search. Never answers inside the call.
    std::function<std::uint64_t(const Vec3& goal, double until, Answer answer)> ask;
    std::function<void(std::uint64_t ticket)> drop;
};

class SpotSearches
{
  public:
    // The finished search, or null while it runs. Begins it when there is none.
    const SpotSearch* look(const Vec3& around, std::uint64_t only, const Vec3& from, double now,
                           const SearchLimits& limits, const SearchPorts& ports);
    // A finished one, without beginning any.
    const SpotSearch* find(const Vec3& around, std::uint64_t only, const Vec3& from,
                           const SearchLimits& limits) const;
    // Drops what was not asked for since then, and results that are too old.
    void sweep(double since, double now, const SearchLimits& limits,
               const std::function<void(std::uint64_t)>& drop);
    void clear(const std::function<void(std::uint64_t)>& drop);
    const std::vector<std::shared_ptr<SpotSearch>>& all() const
    {
        return searches_;
    }

  private:
    // Shared, so an answer that comes when its search is gone finds nothing.
    std::vector<std::shared_ptr<SpotSearch>> searches_;
};
} // namespace npci
