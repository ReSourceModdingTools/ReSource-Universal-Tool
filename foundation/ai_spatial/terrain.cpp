#include "terrain.hpp"

#include <algorithm>
#include <functional>
#include <limits>
#include <queue>
#include <unordered_map>

namespace npci::spatial
{
namespace
{
constexpr float kForever = std::numeric_limits<float>::infinity();
constexpr std::size_t kNone = std::numeric_limits<std::size_t>::max();

struct Neighbour
{
    std::size_t region, passage;
};
using Neighbours = std::vector<std::vector<Neighbour>>;

Neighbours neighbours_of(const TerrainGraph& graph)
{
    Neighbours result(graph.regions.size());
    for (std::size_t i = 0; i < graph.passages.size(); ++i)
    {
        result[graph.passages[i].a].push_back({graph.passages[i].b, i});
        result[graph.passages[i].b].push_back({graph.passages[i].a, i});
    }
    return result;
}
} // namespace

std::vector<Vantage> find_vantage(const NavSource& nav, TraceSource& traces, ExposureTracer& exposure,
                                  const std::vector<CoverSpot>& spots, const Flood& travel, const Body& body,
                                  const VantageQuery& query, const VantageSettings& settings, std::size_t wanted,
                                  const More& more)
{
    std::vector<Vec3> targets = query.watch;
    if (targets.empty())
        for (const Threat& threat : query.threats)
            targets.push_back(threat.position);
    std::vector<Vantage> result;
    if (targets.empty())
        return result;
    struct Candidate
    {
        Vantage base;
        float bound = 0;
        bool wall = false; // a cover spot: its own low wall is the parapet
    };
    std::vector<Candidate> candidates;
    const auto add = [&](PolyKey key, const Vec3& at, float seconds, bool wall) {
        float nearest = kForever, gain = kForever;
        Vec3 look;
        for (const Vec3& target : targets)
        {
            const float away = distance(target, at);
            if (away < nearest)
            {
                nearest = away;
                look = target;
            }
            gain = std::min(gain, at.z - target.z);
        }
        if (nearest < query.distance_low || (query.distance_high > 0 && nearest > query.distance_high) ||
            (query.gain > 0 && gain < query.gain))
            return;
        for (const Vec3& taken : query.taken)
            if (distance(taken, at) < std::max(query.spacing, body.radius * 2))
                return;
        Candidate one;
        one.base.polygon = key;
        one.base.position = at;
        one.base.yaw = yaw_of(look - at);
        one.base.seconds = seconds;
        one.base.gain = gain;
        const float high =
            settings.height_full > 0 ? std::clamp(gain / settings.height_full, 0.0f, 1.0f) * settings.height : 0.0f;
        one.base.score = high - settings.travel * seconds;
        one.bound = one.base.score + settings.line + settings.hidden + (wall ? settings.parapet : 0.0f);
        one.wall = wall;
        candidates.push_back(one);
    };
    for (const auto& [key, reached] : travel)
        if (const NavPolygon* const polygon = nav.polygon(key))
            add(key, polygon->centre, reached.seconds, false);
    for (const CoverSpot& spot : spots)
    {
        const auto reached = travel.find(spot.polygon);
        if (spot.can_fire() && reached != travel.end())
            add(spot.polygon, spot.position, reached->second.seconds, spot.hidden_stance() == Stance::crouched);
    }
    std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
        if (a.bound != b.bound)
            return a.bound > b.bound;
        if (a.base.polygon != b.base.polygon)
            return a.base.polygon < b.base.polygon;
        return a.base.position.x != b.base.position.x ? a.base.position.x < b.base.position.x
                                                      : a.base.position.y < b.base.position.y;
    });
    for (const Candidate& candidate : candidates)
    {
        if ((wanted > 0 && result.size() >= wanted && candidate.bound <= result[wanted - 1].score) || !go_on(more))
            break;
        Vantage one = candidate.base;
        const Vec3 eye = raised(one.position, body.standing_eye);
        std::size_t lines = 0;
        for (const Vec3& target : targets)
            if (exposure.clear_line(eye, raised(target, body.crouched_eye), Ray::shot))
                ++lines;
        // A high place without a line is only a place.
        if (lines == 0)
            continue;
        one.line = static_cast<float>(lines) / static_cast<float>(targets.size());
        one.exposure = exposure.at(one.position, candidate.wall ? Stance::crouched : Stance::standing, query.threats)
                           .hittable;
        one.parapet = candidate.wall;
        one.score += settings.line * one.line + settings.hidden * (1 - one.exposure) +
                     (one.parapet ? settings.parapet : 0.0f);
        // Seen from the target, is there anything behind the head?
        const Vec3 look = normalized(eye - raised(targets.front(), body.standing_eye));
        one.skyline = settings.sky_reach > 0 && !traces.line(eye, eye + look * settings.sky_reach, Ray::sight).hit;
        if (one.skyline)
            one.score -= settings.skyline;
        const float room = std::max(query.spacing, body.radius * 2);
        one.capacity = std::max(
            static_cast<int>(std::abs(signed_area(nav.polygon(one.polygon)->outline)) / (room * room)), 1);
        const auto place = std::upper_bound(result.begin(), result.end(), one.score,
                                            [](float value, const Vantage& other) { return value > other.score; });
        result.insert(place, one);
        if (wanted > 0 && result.size() > wanted)
            result.resize(wanted);
    }
    return result;
}

std::size_t TerrainGraph::region_of(PolyKey polygon) const
{
    for (std::size_t i = 0; i < regions.size(); ++i)
        if (std::binary_search(regions[i].polygons.begin(), regions[i].polygons.end(), polygon))
            return i;
    return regions.size();
}

TerrainGraph read_terrain(const NavSource& nav, TraceSource& traces, const Vec3& centre, float radius,
                          const Body& body, const ClearingSettings& settings, const More& more)
{
    return build_terrain(nav, find_thresholds(nav, traces, centre, radius, body, settings, more), centre, radius, body);
}

TerrainGraph build_terrain(const NavSource& nav, std::vector<Threshold> thresholds, const Vec3& centre, float radius,
                           const Body& body)
{
    TerrainGraph graph;
    if (body.radius <= 0)
        return graph;
    graph.thresholds = std::move(thresholds);
    graph.regions = find_regions(nav, graph.thresholds, centre, radius);
    graph.facts.resize(graph.regions.size());

    // A passage joins the regions just in front of and just behind the narrow place.
    for (std::size_t i = 0; i < graph.thresholds.size(); ++i)
    {
        const Threshold& threshold = graph.thresholds[i];
        std::size_t ends[2] = {kNone, kNone};
        for (int side = 0; side < 2; ++side)
        {
            const Vec3 way = threshold.through * (side == 0 ? 1.0f : -1.0f);
            const float depth = passage_depth(threshold, body);
            for (float away = body.radius; away <= depth && ends[side] == kNone; away += body.radius)
            {
                const Walk move = walk(nav, {threshold.polygon, threshold.centre}, threshold.centre + way * away);
                if (move.blocked)
                    break;
                const NavPolygon* const polygon = nav.polygon(move.end.polygon);
                // A polygon that reaches through the opening belongs to the side its middle is on.
                if (!polygon || dot_2d(polygon->centre - threshold.centre, way) <= 0)
                    continue;
                const std::size_t region = graph.region_of(move.end.polygon);
                if (region < graph.regions.size())
                    ends[side] = region;
            }
        }
        if (ends[0] != kNone && ends[1] != kNone && ends[0] != ends[1])
            graph.passages.push_back({i, ends[0], ends[1], 0, false});
    }

    const Neighbours next = neighbours_of(graph);
    const std::size_t count = graph.regions.size();
    // Joints and only ways, by the order in which a walk through the graph first meets each region.
    std::vector<std::size_t> met(count, 0), low(count, 0);
    std::size_t clock = 0;
    const std::function<void(std::size_t, std::size_t)> visit = [&](std::size_t region, std::size_t by) {
        met[region] = low[region] = ++clock;
        std::size_t children = 0;
        for (const Neighbour& other : next[region])
        {
            if (other.passage == by)
                continue;
            if (met[other.region])
            {
                low[region] = std::min(low[region], met[other.region]);
                continue;
            }
            ++children;
            visit(other.region, other.passage);
            low[region] = std::min(low[region], low[other.region]);
            if (low[other.region] > met[region])
                graph.passages[other.passage].only_way = true;
            if (by != kNone && low[other.region] >= met[region])
                graph.facts[region].joint = true;
        }
        if (by == kNone && children > 1)
            graph.facts[region].joint = true;
    };
    for (std::size_t i = 0; i < count; ++i)
    {
        if (!met[i])
            visit(i, kNone);
        graph.facts[i].exits = next[i].size();
        graph.facts[i].dead_end = next[i].size() == 1;
    }
    for (std::size_t i = 0; i < count; ++i)
        graph.facts[i].on_loop = std::any_of(next[i].begin(), next[i].end(), [&](const Neighbour& other) {
            return !graph.passages[other.passage].only_way;
        });

    // How much traffic each passage carries when everybody takes the way with the fewest regions.
    std::vector<double> load(graph.passages.size(), 0);
    double pairs = 0;
    for (std::size_t start = 0; start < count; ++start)
    {
        std::vector<int> depth(count, -1);
        std::vector<double> ways(count, 0), carried(count, 0);
        std::vector<std::size_t> order;
        std::queue<std::size_t> queue;
        depth[start] = 0;
        ways[start] = 1;
        queue.push(start);
        while (!queue.empty())
        {
            const std::size_t region = queue.front();
            queue.pop();
            order.push_back(region);
            for (const Neighbour& other : next[region])
            {
                if (depth[other.region] < 0)
                {
                    depth[other.region] = depth[region] + 1;
                    queue.push(other.region);
                }
                if (depth[other.region] == depth[region] + 1)
                    ways[other.region] += ways[region];
            }
        }
        pairs += static_cast<double>(order.size()) - 1;
        for (auto region = order.rbegin(); region != order.rend(); ++region)
            for (const Neighbour& other : next[*region])
                if (depth[other.region] == depth[*region] - 1)
                {
                    const double part = ways[other.region] / ways[*region] * (1 + carried[*region]);
                    carried[other.region] += part;
                    load[other.passage] += part;
                }
    }
    for (std::size_t i = 0; i < load.size(); ++i)
        graph.passages[i].share = pairs > 0 ? static_cast<float>(load[i] / pairs) : 0.0f;
    return graph;
}

std::vector<std::size_t> blocking_set(const TerrainGraph& graph, std::size_t from, std::size_t to)
{
    const std::size_t count = graph.regions.size();
    if (from >= count || to >= count || from == to)
        return {};
    const Neighbours next = neighbours_of(graph);
    // 1 person per passage and direction. Each round finds 1 more way that shares no passage with the others.
    std::vector<int> flow(graph.passages.size(), 0); // 1: from a to b, -1: from b to a
    std::vector<char> reached;
    for (;;)
    {
        reached.assign(count, 0);
        std::vector<Neighbour> by(count, Neighbour{kNone, kNone});
        std::queue<std::size_t> queue;
        queue.push(from);
        reached[from] = 1;
        while (!queue.empty() && !reached[to])
        {
            const std::size_t region = queue.front();
            queue.pop();
            for (const Neighbour& other : next[region])
            {
                const int way = graph.passages[other.passage].a == region ? 1 : -1;
                if (reached[other.region] || flow[other.passage] == way)
                    continue;
                reached[other.region] = 1;
                by[other.region] = {region, other.passage};
                queue.push(other.region);
            }
        }
        if (!reached[to])
            break;
        for (std::size_t region = to; region != from; region = by[region].region)
            flow[by[region].passage] += graph.passages[by[region].passage].b == region ? 1 : -1;
    }
    std::vector<std::size_t> result;
    for (std::size_t i = 0; i < graph.passages.size(); ++i)
        if (reached[graph.passages[i].a] != reached[graph.passages[i].b])
            result.push_back(i);
    return result;
}

std::vector<PolyKey> dead_ground(const NavSource& nav, ExposureTracer& exposure, const Flood& travel,
                                 const std::vector<Threat>& threats, const More& more)
{
    std::vector<std::pair<float, PolyKey>> order;
    for (const auto& [key, reached] : travel)
        order.emplace_back(reached.seconds, key);
    std::sort(order.begin(), order.end());
    std::vector<PolyKey> result;
    for (const auto& [seconds, key] : order)
    {
        if (!go_on(more))
            break;
        const NavPolygon* const polygon = nav.polygon(key);
        if (polygon && exposure.at(polygon->centre, Stance::standing, threats).hittable <= 0)
            result.push_back(key);
    }
    return result;
}

WayOut way_out(const NavSource& nav, ExposureTracer& exposure, const Place& from, const Mover& mover,
               const std::vector<Threat>& threats, float away, float limit, const Usable& safe, const More& more)
{
    WayOut result;
    std::unordered_map<PolyKey, bool> looked;
    const auto usable = [&](PolyKey key, const NavPolygon& polygon) {
        const auto known = looked.find(key);
        if (known != looked.end())
            return known->second;
        const bool good = (!safe || safe(key, polygon)) &&
                          exposure.at(polygon.centre, Stance::standing, threats).seen <= 0;
        looked.emplace(key, good);
        if (good && !result.found && distance(polygon.centre, from.position) >= away)
        {
            result.found = true;
            result.position = polygon.centre;
        }
        return good;
    };
    // 1 way is enough, so the search ends with the first.
    bool stopped = false;
    const Flood travel = flood(nav, from, mover, limit, [&] { return !result.found && go_on(more); }, stopped, usable);
    result.open = stopped && !result.found;
    if (result.found)
        for (const auto& [key, reached] : travel)
            if (const NavPolygon* const polygon = nav.polygon(key);
                polygon && distance(polygon->centre, result.position) <= 0)
                result.seconds = reached.seconds;
    return result;
}

std::vector<DropPlace> drop_places(const NavSource& nav, TraceSource& rays, ExposureTracer& exposure,
                                   const Place& middle, const Mover& mover, const Body& body, const DropQuery& query,
                                   float limit, std::size_t wanted, const More& flood_more, const More& weigh_more,
                                   const More& more, bool& open)
{
    struct Candidate
    {
        const NavPolygon* polygon;
        float seen, cost;
    };
    std::vector<Candidate> candidates;
    for (const auto& [key, reached] : flood(nav, middle, mover, limit, flood_more, open))
    {
        const NavPolygon* const polygon = nav.polygon(key);
        const float away = polygon ? distance_2d(polygon->centre, middle.position) : -1.0f;
        if (away < query.nearest || away > query.farthest)
            continue;
        candidates.push_back({polygon, query.threats.empty() ? 0.0f : 1.0f, reached.seconds});
    }
    // The nearest first: the time goes to those that can still be the best.
    std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
        return a.cost != b.cost ? a.cost < b.cost : a.polygon->key < b.polygon->key;
    });
    bool weigh = !query.threats.empty();
    for (Candidate& candidate : candidates)
    {
        if (weigh && !go_on(weigh_more))
        {
            weigh = false;
            open = true;
        }
        if (weigh)
            candidate.seen = exposure.at(candidate.polygon->centre, Stance::standing, query.threats).seen;
        candidate.cost += candidate.seen * query.exposure_seconds;
    }
    std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
        return a.cost != b.cost ? a.cost < b.cost : a.polygon->key < b.polygon->key;
    });
    std::vector<DropPlace> result;
    const float half = std::max(query.room, body.radius);
    for (const Candidate& candidate : candidates)
    {
        if (result.size() >= wanted)
            break;
        if (!go_on(more))
        {
            open = true;
            break;
        }
        const Vec3 at = candidate.polygon->centre;
        // Above what a person steps over, so a kerb or a slope is no roof.
        const Vec3 low = at + Vec3{0, 0, body.step}, high = at + Vec3{0, 0, std::max(query.sky, body.height)};
        const Hit roof = rays.hull(low, high, {-half, -half, 0}, {half, half, 0}, Ray::body);
        // The sky is where it comes from, however low the level has it.
        if (roof.inside || (roof.hit && !roof.sky))
            continue;
        // The search went outward. A ledge he drops down from is no way back up.
        PathQuery back;
        back.from = {candidate.polygon->key, at};
        back.goals = {{middle, 0}};
        back.mover = mover;
        back.more = more;
        const Path path = find_path(nav, back);
        open = open || path.open;
        if (path.found)
            result.push_back({at, path.seconds, candidate.seen});
    }
    return result;
}

Vec3 shield_shadow(const Vec3& carrier, const Vec3& threat, float shield_half_width, std::size_t rank,
                   const Body& body, bool& fits)
{
    const Vec3 way = flat(carrier - threat);
    const float away = length(way);
    const float behind = body.radius * 2 * static_cast<float>(rank + 1);
    // Seen from 1 point the shadow grows with the distance behind the shield.
    const float half = away > 0 ? shield_half_width * (away + behind) / away : 0.0f;
    fits = half >= body.radius;
    return carrier + normalized(way) * behind;
}
} // namespace npci::spatial
