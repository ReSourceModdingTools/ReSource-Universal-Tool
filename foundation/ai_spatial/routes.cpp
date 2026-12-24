#include "routes.hpp"

#include <limits>
#include <set>

namespace npci::spatial
{
namespace
{
constexpr float kForever = std::numeric_limits<float>::infinity();

float cost_at(const std::vector<TimeCost>& costs, const NavPolygon& polygon, float seconds)
{
    float total = 0;
    for (const TimeCost& cost : costs)
    {
        if (cost.across)
            continue;
        if ((cost.from != 0 || cost.until != 0) && (seconds < cost.from || seconds > cost.until))
            continue;
        const bool touched =
            cost.polygons.empty()
                ? distance(closest_on_polygon(cost.centre, polygon), cost.centre) <= cost.radius
                : std::find(cost.polygons.begin(), cost.polygons.end(), polygon.key) != cost.polygons.end();
        if (!touched)
            continue;
        if (cost.blocked)
            return kForever;
        total += std::max(cost.seconds, 0.0f);
    }
    return total;
}

// Whether a straight walk goes through a line on the ground.
bool crosses(const TimeCost& line, const Vec3& from, const Vec3& to)
{
    const Vec3 way = to - from, door = line.b - line.a, gap = line.a - from;
    const float across = way.x * door.y - way.y * door.x;
    if (across == 0)
        return false; // along the door is not through it
    const float walked = (gap.x * door.y - gap.y * door.x) / across;
    const float beside = (gap.x * way.y - gap.y * way.x) / across;
    // A walk that ends on the line pays, the next one that starts there does not pay again.
    if (walked <= 0 || walked > 1 || beside < 0 || beside > 1)
        return false;
    return std::abs(from.z + way.z * walked - (line.a.z + door.z * beside)) <= line.radius;
}

PathQuery path_query(ExposureTracer& exposure, const RouteQuery& query, const RouteSettings& settings)
{
    PathQuery path;
    path.from = query.from;
    path.goals = query.goals;
    path.mover = query.mover;
    path.more = query.more;
    if (!query.threats.empty() && settings.exposure_weight * query.caution > 0)
    {
        path.exposure_weight = settings.exposure_weight * query.caution;
        path.exposure = [&exposure, &query](const NavPolygon& polygon) {
            return exposure.at(polygon.centre, Stance::standing, query.threats).hittable;
        };
        path.ride_exposure = [&exposure, &query](const Ride& ride) {
            float worst = 0;
            for (const Vec3& feet : ride.way)
                worst = std::max(worst, exposure.at(feet, Stance::standing, query.threats).hittable);
            return worst;
        };
    }
    if (!query.costs.empty() || query.ground)
        path.extra = [&query](const NavPolygon& polygon, float seconds) {
            return cost_at(query.costs, polygon, seconds) +
                   (query.ground ? std::max(query.ground(polygon), 0.0f) : 0.0f);
        };
    if (std::any_of(query.costs.begin(), query.costs.end(), [](const TimeCost& cost) { return cost.across; }))
        path.barrier = [&query](const Vec3& from, const Vec3& to) {
            float total = 0;
            for (const TimeCost& cost : query.costs)
                if (cost.across && crosses(cost, from, to))
                    total += cost.blocked ? kForever : std::max(cost.seconds, 0.0f);
            return total;
        };
    return path;
}

void add_leg(Route& route, const Path& path, const CoverSpot* stop, float seconds_before,
             const RouteSettings& settings, bool threatened)
{
    Leg leg;
    leg.points = path.points;
    leg.goal = path.points.back();
    leg.corridor = path.corridor;
    leg.polygon = path.corridor.back().polygon;
    leg.tolerance = settings.tolerance;
    leg.seconds = path.seconds;
    leg.exposed_seconds = path.exposed_seconds;
    leg.longest_exposed_seconds = path.longest_exposed_seconds;
    leg.crossing = threatened && path.longest_exposed_seconds > settings.open_seconds;
    leg.sprint = threatened && path.exposed_seconds > path.seconds * 0.5f;
    leg.no_stop = leg.sprint;
    leg.may_shoot = !leg.sprint;
    if (path.corridor.size() > 1 && path.corridor.back().traverse != kWalk)
        leg.end = LegEnd::traverse;
    if (leg.end == LegEnd::traverse && path.corridor.back().ride)
    {
        leg.end = LegEnd::ride;
        leg.ride = path.corridor.back().ride;
        leg.line = leg.ride->line;
        leg.on = leg.ride->on;
        leg.off = leg.ride->off;
        leg.sprint = false;
        leg.no_stop = leg.may_shoot = true;
    }
    if (stop)
    {
        leg.end = LegEnd::cover;
        leg.has_cover = true;
        leg.cover = *stop;
        leg.has_facing = true;
        leg.facing = stop->yaw;
        leg.stance_at_end = stop->hidden_stance();
    }
    for (std::size_t i = 0; i < path.corridor.size(); ++i)
    {
        PathStep step = path.corridor[i];
        step.arrival += seconds_before;
        if (!route.corridor.empty() && route.corridor.back().polygon == step.polygon)
            continue;
        route.corridor.push_back(step);
    }
    route.seconds += path.seconds;
    route.exposed_seconds += path.exposed_seconds;
    route.longest_exposed_seconds = std::max(route.longest_exposed_seconds, path.longest_exposed_seconds);
    route.legs.push_back(std::move(leg));
}

// A path with rides is walked up to each line, ridden, and walked on from where he lands.
constexpr float kSamePoint = 0.01f; // the line of a path joins points this close

void add_legs(Route& route, const Path& path, const CoverSpot* stop, const RouteSettings& settings, bool threatened)
{
    std::size_t first = 0, point = 0;
    float start = 0;
    const auto part = [&](std::size_t last, float until) {
        Path piece;
        piece.found = true;
        piece.corridor.assign(path.corridor.begin() + static_cast<std::ptrdiff_t>(first),
                              path.corridor.begin() + static_cast<std::ptrdiff_t>(last) + 1);
        for (PathStep& step : piece.corridor)
            step.arrival = std::max(step.arrival - start, 0.0f);
        PathStep& entered = piece.corridor.front();
        entered.traverse = kWalk;
        entered.ride.reset();
        piece.seconds = std::max(until - start, 0.0f);
        return piece;
    };
    for (std::size_t i = 1; i < path.corridor.size(); ++i)
    {
        const std::shared_ptr<const Ride> ride = path.corridor[i].ride;
        if (!ride)
            continue;
        std::size_t on = point;
        while (on + 1 < path.points.size() &&
               (distance(path.points[on], ride->on) > kSamePoint ||
                distance(path.points[on + 1], ride->off) > kSamePoint))
            ++on;
        if (on + 1 >= path.points.size())
            break; // not in the line: the rest stays 1 piece
        const float leaves = path.corridor[i].arrival - ride->seconds;
        Path walked = part(i - 1, leaves);
        walked.points.assign(path.points.begin() + static_cast<std::ptrdiff_t>(point),
                             path.points.begin() + static_cast<std::ptrdiff_t>(on) + 1);
        if (walked.points.size() > 1)
        {
            sum_exposure(walked);
            add_leg(route, walked, nullptr, route.seconds, settings, threatened);
        }
        first = i - 1;
        start = leaves;
        Path ridden = part(i, path.corridor[i].arrival);
        ridden.points = {ride->on, ride->off};
        sum_exposure(ridden);
        add_leg(route, ridden, nullptr, route.seconds, settings, threatened);
        first = i;
        start = path.corridor[i].arrival;
        point = on + 1;
    }
    Path rest = part(path.corridor.size() - 1, path.seconds);
    rest.points.assign(path.points.begin() + static_cast<std::ptrdiff_t>(point), path.points.end());
    sum_exposure(rest);
    if (rest.points.size() > 1 || route.legs.empty() || stop)
        add_leg(route, rest, stop, route.seconds, settings, threatened);
}
} // namespace

Route find_route(const NavSource& nav, ExposureTracer& exposure, const std::vector<CoverSpot>& spots,
                 const Body& body, const RouteQuery& query, const RouteSettings& settings)
{
    Route route;
    const bool threatened = !query.threats.empty();
    const PathQuery whole_query = path_query(exposure, query, settings);
    const Path whole = find_path(nav, whole_query);
    route.open = whole.open;
    if (!whole.found)
        return route;
    route.found = true;
    route.goal = whole.goal;
    route.cost = whole.cost;

    // Cover close to the way, each with the moment it is passed.
    struct Stop
    {
        const CoverSpot* spot;
        float at;        // seconds along the whole path
        float off;       // seconds of detour
        float hidden;    // 0 to 1
    };
    std::vector<Stop> stops;
    if (threatened && query.cover_stops && whole.seconds > settings.open_seconds)
    {
        const float total = polyline_length(whole.points);
        for (const CoverSpot& spot : spots)
        {
            float least = kForever, along = 0, passed = 0;
            for (std::size_t i = 1; i < whole.points.size(); ++i)
            {
                const Vec3 &a = whole.points[i - 1], &b = whole.points[i];
                const float t = along_segment(spot.position, a, b);
                const float away = distance(spot.position, lerp(a, b, t));
                const float size = distance(a, b);
                if (away < least)
                {
                    least = away;
                    along = passed + size * t;
                }
                passed += size;
            }
            if (least > settings.detour || total <= 0)
                continue;
            bool arc = true;
            for (const Threat& threat : query.threats)
                arc = arc && protected_from(spot, threat);
            if (!arc)
                continue;
            stops.push_back({&spot, whole.seconds * along / total, 2 * least / query.mover.speed, 0});
        }
        std::sort(stops.begin(), stops.end(), [](const Stop& a, const Stop& b) {
            return a.at != b.at ? a.at < b.at : a.off < b.off;
        });
        // Of the stops within the same stride only the nearest to the way needs rays.
        const float stride = body.radius * 4 / query.mover.speed;
        std::vector<Stop> thinned;
        for (const Stop& stop : stops)
        {
            if (!thinned.empty() && stop.at - thinned.back().at < stride)
            {
                if (stop.off < thinned.back().off)
                    thinned.back() = stop;
                continue;
            }
            thinned.push_back(stop);
        }
        stops = std::move(thinned);
        for (Stop& stop : stops)
            stop.hidden =
                go_on(query.more)
                    ? 1 - exposure.at(stop.spot->position, stop.spot->hidden_stance(), query.threats).hittable
                    : 0.0f;
        stops.erase(std::remove_if(stops.begin(), stops.end(), [](const Stop& stop) { return stop.hidden < 0.5f; }),
                    stops.end());
    }

    // The cheapest chain of stops: a stop costs time, a long stretch in view costs more.
    const auto exposed_between = [&](float from, float until) {
        float sum = 0;
        for (std::size_t i = 0; i < whole.corridor.size(); ++i)
        {
            const float start = whole.corridor[i].arrival;
            const float end = i + 1 < whole.corridor.size() ? whole.corridor[i + 1].arrival : whole.seconds;
            sum += std::max(std::min(end, until) - std::max(start, from), 0.0f) * whole.corridor[i].exposure;
        }
        return sum;
    };
    const auto stretch = [&](float from, float until) {
        const float over = std::max(exposed_between(from, until) - settings.open_seconds, 0.0f);
        const float longer =
            settings.leg_seconds > 0 ? std::max(until - from - settings.leg_seconds, 0.0f) : 0.0f;
        return over * settings.exposure_weight * query.caution + longer;
    };
    const std::size_t count = stops.size();
    std::vector<float> best(count + 1, kForever);
    std::vector<std::size_t> before(count + 1, count + 1);
    for (std::size_t i = 0; i <= count; ++i)
    {
        const float at = i < count ? stops[i].at : whole.seconds;
        const float own = i < count ? settings.stop_seconds + stops[i].off : 0.0f;
        best[i] = stretch(0, at) + own;
        for (std::size_t j = 0; j < i && j < count; ++j)
        {
            const float value = best[j] + stretch(stops[j].at, at) + own;
            if (value < best[i])
            {
                best[i] = value;
                before[i] = j;
            }
        }
    }
    std::vector<std::size_t> chain;
    for (std::size_t i = before[count]; i < count; i = before[i])
        chain.push_back(i);
    std::reverse(chain.begin(), chain.end());

    Place at = query.from;
    for (const std::size_t i : chain)
    {
        const CoverSpot& spot = *stops[i].spot;
        PathQuery piece = whole_query;
        piece.from = at;
        piece.goals = {{{spot.polygon, spot.position}, 0}};
        const Path path = find_path(nav, piece);
        // A stop that turns out to be hard to reach is left out, the way goes on without it.
        if (!path.found || path.seconds > stops[i].at + stops[i].off + settings.leg_seconds)
            continue;
        add_legs(route, path, &spot, settings, threatened);
        at = {spot.polygon, spot.position};
    }
    if (route.legs.empty())
    {
        add_legs(route, whole, nullptr, settings, threatened);
        return route;
    }
    PathQuery last = whole_query;
    last.from = at;
    last.goals = {query.goals[whole.goal]};
    const Path path = find_path(nav, last);
    if (path.found)
        add_legs(route, path, nullptr, settings, threatened);
    else
    {
        // Only when time ran out. The unbroken way is known to be good.
        Route plain;
        plain.found = true;
        plain.open = true;
        plain.goal = whole.goal;
        plain.cost = whole.cost;
        add_legs(plain, whole, nullptr, settings, threatened);
        return plain;
    }
    return route;
}

float route_overlap(const NavSource& nav, const Route& a, const Route& b, float shared_ends)
{
    const auto middle = [&](const Route& route) {
        std::set<PolyKey> result;
        if (route.legs.empty())
            return result;
        const Vec3 start = route.legs.front().points.front(), end = route.legs.back().goal;
        for (const PathStep& step : route.corridor)
            if (const NavPolygon* const polygon = nav.polygon(step.polygon);
                polygon && distance(polygon->centre, start) > shared_ends &&
                distance(polygon->centre, end) > shared_ends)
                result.insert(step.polygon);
        return result;
    };
    const std::set<PolyKey> first = middle(a), second = middle(b);
    const std::size_t least = std::min(first.size(), second.size());
    if (least == 0)
        return 1; // nothing but ends: the same way
    std::size_t both = 0;
    for (const PolyKey key : first)
        both += second.count(key);
    return static_cast<float>(both) / static_cast<float>(least);
}

std::vector<Route> distinct_routes(const NavSource& nav, ExposureTracer& exposure,
                                   const std::vector<CoverSpot>& spots, const Body& body, const RouteQuery& query,
                                   const RouteSettings& settings, std::size_t wanted)
{
    std::vector<Route> result;
    RouteQuery next = query;
    float penalty = settings.distinct_penalty;
    while (result.size() < wanted && go_on(query.more))
    {
        Route route = find_route(nav, exposure, spots, body, next, settings);
        if (!route.found)
            break;
        bool differs = true;
        for (const Route& known : result)
            differs = differs && route_overlap(nav, known, route, settings.shared_ends) <= settings.distinct_overlap;
        TimeCost used;
        used.kind = "used";
        for (const PathStep& step : route.corridor)
            used.polygons.push_back(step.polygon);
        if (differs)
        {
            // What the ways cost by themselves, without the penalty that pushed them apart.
            route.cost = route.seconds + route.exposed_seconds * settings.exposure_weight * query.caution;
            result.push_back(std::move(route));
        }
        else
        {
            // The same narrow place again. A dearer penalty finds a longer way round; once a doubled penalty would
            // outweigh the whole route there is no other way.
            penalty *= 2;
            if (penalty <= 0 || penalty > result.front().seconds * 4 + settings.distinct_penalty * 4)
                break;
        }
        used.seconds = penalty;
        next.costs.push_back(std::move(used));
    }
    return result;
}

std::vector<PathGoal> arc_goals(const NavSource& nav, ExposureTracer& exposure, const Vec3& target, float yaw,
                                float half, float distance_low, float distance_high, bool needs_line,
                                const Body& body, const More& more)
{
    std::vector<PathGoal> goals;
    std::vector<PolyKey> keys;
    nav.around(target, distance_high, keys);
    std::sort(keys.begin(), keys.end());
    for (const PolyKey key : keys)
    {
        if (!go_on(more))
            break;
        const NavPolygon* const polygon = nav.polygon(key);
        if (!polygon)
            continue;
        const float away = distance(polygon->centre, target);
        const float turn = std::abs(yaw_delta(yaw_of(polygon->centre - target), yaw));
        if (away < distance_low || away > distance_high || turn > half)
            continue;
        if (needs_line && !exposure.clear_line(raised(polygon->centre, body.muzzle),
                                               raised(target, body.crouched_eye), Ray::shot))
            continue;
        goals.push_back({{key, polygon->centre}, 0});
    }
    return goals;
}

bool limit_of_advance(const Route& route, ExposureTracer& exposure, const std::vector<Threat>& threats,
                      const Body& body, float speed, const RouteSettings& settings, Vec3& where, float& reached)
{
    if (threats.empty() || body.radius <= 0)
        return false;
    std::vector<Vec3> line;
    for (const Leg& leg : route.legs)
        line.insert(line.end(), leg.points.begin() + (line.empty() ? 0 : 1), leg.points.end());
    const float total = polyline_length(line);
    // Coarse steps first, then halving down to a body's radius.
    const float step = body.radius * 4;
    const auto open_at = [&](float at) {
        return exposure.at(along_polyline(line, at), Stance::standing, threats).hittable > 0;
    };
    float hidden = 0;
    for (float at = 0;; at = std::min(at + step, total))
    {
        if (open_at(at))
        {
            float low = hidden, high = at;
            while (high - low > body.radius)
            {
                const float middle = (low + high) * 0.5f;
                (open_at(middle) ? high : low) = middle;
            }
            reached = std::max(high - body.radius - speed * settings.advance_lead, 0.0f);
            where = along_polyline(line, reached);
            return true;
        }
        hidden = at;
        if (at >= total)
            return false;
    }
}

bool route_intact(const NavSource& nav, const Route& route, std::size_t& from)
{
    for (std::size_t i = 0; i < route.corridor.size(); ++i)
    {
        from = i > 0 ? i - 1 : 0;
        const NavPolygon* const polygon = nav.polygon(route.corridor[i].polygon);
        if (!polygon)
            return false;
        if (i + 1 == route.corridor.size())
            break;
        const PathStep& next = route.corridor[i + 1];
        const bool linked = std::any_of(polygon->edges.begin(), polygon->edges.end(), [&](const NavEdge& edge) {
            return edge.to == next.polygon && edge.traverse == next.traverse &&
                   (!next.ride || (edge.ride && edge.ride->line == next.ride->line));
        });
        if (!linked)
        {
            from = i;
            return false;
        }
    }
    return !route.corridor.empty();
}

Interception intercept(const Flood& own, const Mover& mover, const NavSource& nav, const std::vector<Vec3>& way,
                       float target_speed, float lead, const Body& body)
{
    Interception result;
    if (target_speed <= 0 || mover.speed <= 0 || body.radius <= 0)
        return result;
    const float total = polyline_length(way);
    for (float at = 0; at <= total; at += body.radius * 4)
    {
        const Vec3 where = along_polyline(way, at);
        Place place;
        if (!locate(nav, where, body.radius * 2, body.height, place))
            continue;
        const auto reached = own.find(place.polygon);
        if (reached == own.end())
            continue;
        const float seconds = reached->second.seconds + distance(reached->second.at, place.position) / mover.speed;
        if (seconds + lead <= at / target_speed)
            return {true, place.position, at / target_speed, seconds};
    }
    return result;
}

RallyPoint find_rally(const NavSource& nav, ExposureTracer& exposure, const std::vector<CoverSpot>& spots,
                      const Flood& a, const Flood& b, const std::vector<Threat>& threats,
                      const RouteSettings& settings, const Body& body, const More& more)
{
    struct Candidate
    {
        PolyKey key;
        float slower;
        float cover;
        float bound;
    };
    std::map<PolyKey, int> covers;
    for (const CoverSpot& spot : spots)
        ++covers[spot.polygon];
    std::vector<Candidate> candidates;
    for (const auto& [key, reached] : a)
    {
        const auto other = b.find(key);
        if (other == b.end() || !nav.polygon(key))
            continue;
        const float slower = std::max(reached.seconds, other->second.seconds);
        const auto cover = covers.find(key);
        // 1 spot is worth a stop, every further one half as much again.
        const float worth =
            cover == covers.end() ? 0.0f : settings.stop_seconds * (2 - std::pow(0.5f, static_cast<float>(
                                                                                          cover->second - 1)));
        candidates.push_back({key, slower, worth, worth - slower});
    }
    std::sort(candidates.begin(), candidates.end(), [](const Candidate& x, const Candidate& y) {
        return x.bound != y.bound ? x.bound > y.bound : x.key < y.key;
    });
    RallyPoint best;
    for (const Candidate& candidate : candidates)
    {
        if ((best.found && candidate.bound <= best.score) || !go_on(more))
            break;
        const NavPolygon& polygon = *nav.polygon(candidate.key);
        // A group needs room to stand.
        if (std::abs(signed_area(polygon.outline)) < kPi * body.radius * body.radius * 4)
            continue;
        const float seen = threats.empty() ? 0.0f : exposure.at(polygon.centre, Stance::standing, threats).seen;
        const float score = candidate.bound - seen * settings.exposure_weight * settings.leg_seconds;
        if (!best.found || score > best.score)
            best = {true, candidate.key, polygon.centre, a.at(candidate.key).seconds, b.at(candidate.key).seconds,
                    seen, score};
    }
    return best;
}

std::vector<EntrySpot> find_entries(const NavSource& nav, TraceSource& traces, ExposureTracer& exposure,
                                    const Flood& back, const Vec3& objective, const std::vector<EntryKind>& kinds,
                                    const std::vector<Threat>& threats, const std::vector<Vec3>& taken,
                                    const RouteSettings& settings, const Body& body, std::size_t wanted,
                                    const More& more)
{
    struct Candidate
    {
        const EntryKind* kind;
        PolyKey key;
        float seconds;
    };
    std::vector<Candidate> candidates;
    for (const auto& [key, reached] : back)
    {
        const NavPolygon* const polygon = nav.polygon(key);
        if (!polygon)
            continue;
        const float away = distance(polygon->centre, objective);
        float threat = kForever, other = kForever;
        for (const Threat& one : threats)
            threat = std::min(threat, distance(one.position, polygon->centre) - one.error_radius);
        for (const Vec3& one : taken)
            other = std::min(other, distance_2d(one, polygon->centre));
        for (const EntryKind& kind : kinds)
            if (away >= kind.distance_low && (kind.distance_high <= 0 || away <= kind.distance_high) &&
                threat >= kind.away_from_threats && other >= std::max(kind.footprint * 2, body.radius * 2))
                candidates.push_back({&kind, key, kind.seconds + reached.seconds});
    }
    std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
        if (a.seconds != b.seconds)
            return a.seconds < b.seconds;
        return a.key != b.key ? a.key < b.key : a.kind < b.kind;
    });
    std::vector<EntrySpot> result;
    const float worst = settings.exposure_weight * settings.leg_seconds;
    for (const Candidate& candidate : candidates)
    {
        if (result.size() >= wanted && wanted > 0 && -candidate.seconds <= result[wanted - 1].score)
            break;
        if (!go_on(more))
            break;
        const EntryKind& kind = *candidate.kind;
        const Vec3 at = nav.polygon(candidate.key)->centre;
        bool fits = true;
        float lowest = at.z, highest = at.z;
        for (int i = 0; i < 8 && fits && kind.footprint > 0; ++i)
        {
            const Vec3 rim = at + from_yaw(static_cast<float>(i) * 45.0f) * kind.footprint;
            const Walk move = walk(nav, {candidate.key, at}, rim);
            fits = !move.blocked;
            lowest = std::min(lowest, move.end.position.z);
            highest = std::max(highest, move.end.position.z);
        }
        if (!fits || (kind.flatness > 0 && highest - lowest > kind.flatness))
            continue;
        if (kind.needs_sky)
        {
            const float half = std::max(kind.footprint, body.radius);
            const Hit up = traces.hull(raised(at, body.height), raised(at, kind.sky_height), {-half, -half, 0},
                                       {half, half, body.height}, Ray::body);
            if (up.hit || up.inside)
                continue;
        }
        const float seen = threats.empty() ? 0.0f : exposure.at(at, Stance::standing, threats).seen;
        if (kind.out_of_sight && seen > 0)
            continue;
        EntrySpot spot{kind.id, candidate.key, at,   yaw_of(objective - at),
                       candidate.seconds, seen, -candidate.seconds - seen * worst};
        const auto place = std::upper_bound(result.begin(), result.end(), spot.score,
                                            [](float value, const EntrySpot& other) { return value > other.score; });
        result.insert(place, std::move(spot));
        if (wanted > 0 && result.size() > wanted)
            result.resize(wanted);
    }
    return result;
}
} // namespace npci::spatial
