// Searches for a way that do not hold up the tick. The other thread works on a copy of the ground and on rays that were
// cast before. What it misses it notes down; those rays and cover spots are looked at here, a share per tick, and it
// goes on with them. It is done when nothing was missing, so it answers what the call of the same name would.
#include "world_service.hpp"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <limits>

#include "../../../foundation/ai_spatial/nav_copy.hpp"
#include "../../../foundation/ai_spatial/trace_copy.hpp"

namespace npci
{
using namespace spatial;

// Only 1 thread has it at a time: the other one while it works, this one in between. Just the 2 flags are for both.
struct WorldService::SearchBoard
{
    NavCopy nav{std::uint64_t{0}};
    TraceCopy rays;
    std::unordered_map<PolyKey, float> ground; // seconds each polygon costs for what lies on it
    Body body;
    ExposureSettings exposure;
    RouteSettings settings;
    SearchAsk ask;
    RouteQuery query;
    float limit = 0; // seconds, of an intercept
    bool goals_known = false;
    std::vector<PolyKey> first; // whose cover spots it wants to know
    bool wants_spots = false, has_spots = false;
    std::vector<CoverSpot> spots;
    std::vector<Route> routes;
    bool routed = false;
    Interception interception;
    bool done = false;
    std::atomic<bool> dropped{false}, failed{false};
};

struct WorldService::Search
{
    enum class Stage : std::uint8_t
    {
        copy,
        think,
        spots,
        rays
    };
    std::uint64_t ticket = 0;
    SearchDone done;
    double asked = 0;
    std::shared_ptr<SearchBoard> board;
    // The ground that is copied.
    Vec3 centre;
    float radius = 0;
    bool listed = false, whole = false; // whole: there is no more ground than this
    std::vector<PolyKey> left;
    std::size_t next_spot = 0;
    Stage stage = Stage::copy;
};

std::uint64_t WorldService::search(const SearchAsk& ask, SearchDone done)
{
    Place from, to;
    if (!ready() || stopped_ || !ports_.add_job || !done || !ground(ask.walker.position, from))
        return 0;
    auto search = std::make_shared<Search>();
    auto board = std::make_shared<SearchBoard>();
    switch (ask.kind)
    {
    case SearchKind::route:
        if (!ground(ask.to, to))
            return 0;
        search->centre = lerp(from.position, to.position, 0.5f);
        search->radius = distance(from.position, to.position) * 0.5f + settings_.prepare_radius;
        break;
    case SearchKind::flank:
        search->centre = lerp(from.position, ask.to, 0.5f);
        search->radius = distance(from.position, ask.to) * 0.5f + ask.distance_high + settings_.prepare_radius;
        break;
    case SearchKind::intercept:
        if (ask.way.empty())
            return 0;
        // Nobody needs longer than the target takes to the end of its way.
        board->limit =
            ask.target_speed > 0 ? polyline_length(ask.way) / ask.target_speed : settings_.travel_seconds;
        search->centre = from.position;
        search->radius = board->limit * mover_of(ask.walker).speed + settings_.prepare_radius;
        break;
    }
    if (search->radius <= 0)
        search->radius = std::numeric_limits<float>::infinity();
    ++queries_;
    search->ticket = next_ticket_++;
    search->done = std::move(done);
    search->asked = now_;
    board->ask = ask;
    board->rays = TraceCopy(settings_.exposure.reuse_grid);
    search->board = std::move(board);
    restart_search(*search);
    searches_.emplace(search->ticket, search);
    add_search_job(*search);
    return search->ticket;
}

void WorldService::restart_search(Search& search)
{
    SearchBoard& board = *search.board;
    const SearchAsk& ask = board.ask;
    const std::uint64_t mesh = nav_.revision();
    // Rays through a door that opened in the meantime are worth nothing. Those for the same ground stay good.
    if (board.nav.revision() != mesh)
        board.rays = TraceCopy(settings_.exposure.reuse_grid);
    board.nav = NavCopy(mesh);
    board.ground.clear();
    board.body = body_;
    board.exposure = settings_.exposure;
    board.settings = settings_.routes;
    board.first.clear();
    board.spots.clear();
    board.routes.clear();
    board.interception = {};
    board.wants_spots = board.has_spots = board.routed = board.done = false;
    board.goals_known = ask.kind != SearchKind::flank;
    search.left.clear();
    search.listed = search.whole = false;
    search.next_spot = 0;
    search.stage = Search::Stage::copy;

    board.query = route_query(ask.walker, ask.wish);
    // The layers go on changing while the other thread works, so it gets their sums.
    board.query.ground = [on = &board](const NavPolygon& polygon) {
        const auto found = on->ground.find(polygon.key);
        return found != on->ground.end() ? found->second : 0.0f;
    };
    board.query.more = [on = &board] { return !on->dropped; };
    PathGoal goal;
    const bool has_goal = ask.kind == SearchKind::route;
    if (!ground(ask.walker.position, board.query.from) || (has_goal && !ground(ask.to, goal.place)))
    {
        // The ground is gone from under one of the 2 ends: there is no way, however far one looks.
        search.whole = board.done = true;
        search.stage = Search::Stage::think;
        return;
    }
    if (has_goal)
        board.query.goals.push_back(goal);
}

void WorldService::add_search_job(const Search& search)
{
    const SearchAsk& ask = search.board->ask;
    ports_.add_job(
        settings_.job_priority,
        [this, ticket = search.ticket, run = run_] { return stopped_ || run != run_ || search_step(ticket); },
        Item{ask.walker.who, ask.until});
}

// True ends the job. The search may still go on, on the other thread; its answer adds the job again.
bool WorldService::search_step(std::uint64_t ticket)
{
    const auto held = searches_.find(ticket);
    if (held == searches_.end())
        return true;
    const std::shared_ptr<Search> search = held->second;
    SearchBoard& board = *search->board;
    if (!ready())
        return false;
    if (board.nav.revision() != nav_.revision())
    {
        restart_search(*search);
        return false;
    }
    const auto after = [](Search& one) {
        const SearchBoard& on = *one.board;
        if (!on.done && on.wants_spots && !on.has_spots)
            one.stage = Search::Stage::spots;
        else if (!on.done)
            one.stage = Search::Stage::rays;
    };
    switch (search->stage)
    {
    case Search::Stage::copy:
        if (copy_ground(*search))
            search->stage = Search::Stage::think;
        return false;
    case Search::Stage::think:
        if (board.done)
        {
            answer_search(ticket);
            return searches_.count(ticket) == 0;
        }
        if (!ports_.background)
        {
            work_on(board);
            after(*search);
            return false;
        }
        ports_.background([this, ticket, run = run_, after, on = search->board]() -> std::function<void()> {
            try
            {
                work_on(*on);
            }
            catch (...)
            {
                on->failed = true; // whoever waits is told; the kernel keeps what went wrong
                throw;
            }
            return [this, ticket, run, after] {
                if (stopped_ || run != run_)
                    return;
                const auto found = searches_.find(ticket);
                if (found == searches_.end())
                    return;
                after(*found->second);
                add_search_job(*found->second);
            };
        });
        return true;
    case Search::Stage::spots:
        if (look_for_spots(*search))
            search->stage = Search::Stage::think;
        return false;
    case Search::Stage::rays:
        break;
    }
    const More more = for_a_while();
    std::vector<TraceCopy::Line>& missing = board.rays.missing();
    while (!missing.empty())
    {
        const TraceCopy::Line line = missing.back();
        missing.pop_back();
        board.rays.answer(line, tracer_.clear_line(line.from, line.to, line.kind));
        if (!go_on(more))
            break;
    }
    if (missing.empty())
        search->stage = Search::Stage::think;
    return false;
}

// True once all of it is copied.
bool WorldService::copy_ground(Search& search)
{
    SearchBoard& board = *search.board;
    if (!search.listed)
    {
        search.listed = true;
        nav_.around(search.centre, search.radius, search.left);
        std::vector<PolyKey> all;
        nav_.around({}, std::numeric_limits<float>::infinity(), all);
        search.whole = search.left.size() >= all.size();
    }
    // What lies on the ground is looked up anew in each step: the layers may be others by then.
    RouteQuery laid;
    laid.mover = board.query.mover;
    lay_on(laid, board.ask.walker.who);
    const More more = for_a_while();
    while (!search.left.empty())
    {
        const PolyKey key = search.left.back();
        search.left.pop_back();
        if (const NavPolygon* const polygon = nav_.polygon(key))
        {
            board.nav.add(*polygon);
            if (laid.ground)
                board.ground[key] = laid.ground(*polygon);
        }
        if (!go_on(more))
            break;
    }
    return search.left.empty();
}

// True once all of them are known. They come from the game's own rays, so the other thread cannot find them.
bool WorldService::look_for_spots(Search& search)
{
    SearchBoard& board = *search.board;
    const More more = for_a_while();
    while (search.next_spot < board.first.size())
    {
        if (const NavPolygon* const polygon = nav_.polygon(board.first[search.next_spot++]))
        {
            const std::vector<CoverSpot>& here = spots_of(*polygon);
            board.spots.insert(board.spots.end(), here.begin(), here.end());
        }
        if (!go_on(more))
            return false;
    }
    spots_between(board.query.from, board.query.goals, board.ask.wish.threats, board.ask.walker.who,
                  {board.first.begin(), board.first.end()}, board.spots);
    board.has_spots = true;
    return true;
}

// Everything it reads is on the board.
void WorldService::work_on(SearchBoard& board)
{
    const SearchAsk& ask = board.ask;
    ExposureTracer tracer(board.rays, board.body, board.exposure);
    const std::vector<TraceCopy::Line>& missing = board.rays.missing();
    if (ask.kind == SearchKind::intercept)
    {
        bool open = false;
        const Flood own = flood(board.nav, board.query.from, board.query.mover, board.limit, board.query.more, open);
        board.interception = spatial::intercept(own, board.query.mover, board.nav, ask.way, ask.target_speed,
                                                ask.lead, board.body);
        board.done = true;
        return;
    }
    if (!board.goals_known)
    {
        board.query.goals = arc_goals(board.nav, tracer, ask.to, ask.yaw, ask.half, ask.distance_low,
                                      ask.distance_high, true, board.body, board.query.more);
        if (!missing.empty())
            return;
        board.goals_known = true;
    }
    if (board.query.goals.empty())
    {
        board.done = true;
        return;
    }
    if (ask.wish.cover_stops && !board.has_spots)
    {
        PathQuery plain;
        plain.from = board.query.from;
        plain.goals = board.query.goals;
        plain.mover = board.query.mover;
        plain.more = board.query.more;
        board.first = beside_way(board.nav, find_path(board.nav, plain));
        board.wants_spots = true;
        return;
    }
    if (!board.routed)
    {
        std::vector<Route> routes;
        if (ask.kind == SearchKind::route && ask.wanted == 1)
            routes.push_back(
                find_route(board.nav, tracer, board.spots, board.body, board.query, board.settings));
        else
            routes = distinct_routes(board.nav, tracer, board.spots, board.body, board.query, board.settings,
                                     ask.wanted);
        if (!missing.empty())
            return;
        board.routes = std::move(routes);
        board.routed = true;
    }
    std::vector<Route> routes = board.routes;
    for (Route& route : routes)
        look_ahead(route, tracer, ask.wish.threats, board.body, board.query.mover.speed, board.settings,
                   board.query.more);
    if (!missing.empty())
        return;
    board.routes = std::move(routes);
    board.done = true;
}

void WorldService::answer_search(std::uint64_t ticket)
{
    const std::shared_ptr<Search> search = searches_.at(ticket);
    SearchBoard& board = *search->board;
    std::erase_if(board.routes, [](const Route& route) { return !route.found; });
    if (board.routes.empty() && !board.query.goals.empty() && !search->whole)
    {
        // The way may lead around outside of what was copied.
        search->radius += search->radius;
        restart_search(*search);
        return;
    }
    SearchAnswer answer;
    for (Route& route : board.routes)
        answer.routes.push_back(tell(std::move(route), board.ask.walker));
    answer.interception = board.interception;
    end_search(search, std::move(answer));
}

void WorldService::end_search(const std::shared_ptr<Search>& search, SearchAnswer answer)
{
    const SearchAsk& ask = search->board->ask;
    // Gone before anybody is told: they may well ask for the next one right away.
    searches_.erase(search->ticket);
    answer.ticket = search->ticket;
    answer.kind = ask.kind;
    if (wanted("world.search_done"))
    {
        Event event;
        event.kind = "world.search_done";
        event.source = ask.walker.who;
        event.set("ticket", static_cast<double>(answer.ticket))
            .set("search", name_of(answer.kind))
            .set("found", !answer.routes.empty() || answer.interception.found ? 1.0 : 0.0)
            .set("late", answer.late ? 1.0 : 0.0)
            .set("seconds", now_ - search->asked);
        publish(std::move(event));
    }
    search->done(answer);
}

void WorldService::end_late_searches()
{
    std::vector<std::shared_ptr<Search>> over;
    for (const auto& [ticket, search] : searches_)
        if (search->board->failed || (search->board->ask.until > 0 && now_ > search->board->ask.until))
            over.push_back(search);
    for (const std::shared_ptr<Search>& search : over)
    {
        // An answer before this one may have dropped it.
        if (searches_.count(search->ticket) == 0)
            continue;
        search->board->dropped = true;
        SearchAnswer answer;
        answer.late = !search->board->failed;
        end_search(search, std::move(answer));
    }
    std::erase_if(kept_answers_, [&](const auto& one) { return one.second.until > 0 && now_ > one.second.until; });
}

void WorldService::drop_search(std::uint64_t ticket)
{
    kept_answers_.erase(ticket);
    const auto found = searches_.find(ticket);
    if (found == searches_.end())
        return;
    found->second->board->dropped = true;
    searches_.erase(found);
}

void WorldService::drop_searches(Handle who)
{
    std::erase_if(searches_, [&](const auto& one) {
        SearchBoard& board = *one.second->board;
        if (who != kNoHandle && board.ask.walker.who != who)
            return false;
        board.dropped = true;
        return true;
    });
}

bool WorldService::searching(std::uint64_t ticket) const
{
    return searches_.count(ticket) != 0;
}

std::vector<RunningSearch> WorldService::searches() const
{
    std::vector<RunningSearch> result;
    for (const auto& [ticket, search] : searches_)
    {
        const SearchAsk& ask = search->board->ask;
        result.push_back({ticket, ask.kind, ask.walker.who, search->asked, ask.until});
    }
    return result;
}

std::uint64_t WorldService::search_and_keep(const SearchAsk& ask)
{
    return search(ask, [this](const SearchAnswer& answer) {
        kept_answers_[answer.ticket] = {settings_.area_seconds > 0 ? now_ + settings_.area_seconds : 0.0, answer};
    });
}

bool WorldService::found_search(std::uint64_t ticket, SearchAnswer& out)
{
    const auto found = kept_answers_.find(ticket);
    if (found == kept_answers_.end())
        return false;
    out = std::move(found->second.answer);
    kept_answers_.erase(found);
    return true;
}

const char* name_of(SearchKind kind)
{
    switch (kind)
    {
    case SearchKind::route:
        return "route";
    case SearchKind::flank:
        return "flank";
    case SearchKind::intercept:
        break;
    }
    return "intercept";
}
} // namespace npci
