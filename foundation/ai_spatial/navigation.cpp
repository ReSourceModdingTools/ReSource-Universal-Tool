#include "navigation.hpp"

#include <queue>
#include <set>

namespace npci::spatial
{
namespace
{
constexpr float kForever = std::numeric_limits<float>::infinity();

// The height of the polygon's surface under a point inside its outline.
float surface_height(const Vec3& point, const NavPolygon& polygon)
{
    const std::vector<Vec3>& o = polygon.outline;
    for (std::size_t i = 1; i + 1 < o.size(); ++i)
    {
        const Vec3 u = o[i] - o[0], v = o[i + 1] - o[0], w = point - o[0];
        const float area = cross_2d(u, v);
        if (area == 0)
            continue;
        const float s = cross_2d(w, v) / area, t = cross_2d(u, w) / area;
        constexpr float slack = -0.01f;
        if (s >= slack && t >= slack && s + t <= 1 - slack)
            return o[0].z + u.z * s + v.z * t;
    }
    return polygon.centre.z;
}

// Where a link is crossed on the way to a goal: as straight as the opening allows.
Vec3 crossing(const NavEdge& edge, const Vec3& from, const Vec3& to)
{
    float at = 0;
    if (segments_cross(edge.a, edge.b, from, to, at))
        return lerp(edge.a, edge.b, at);
    return closest_on_segment(lerp(from, to, 0.5f), edge.a, edge.b);
}

struct Portal
{
    Vec3 left, right;
};

// The tight line through a row of openings. `out` ends with the start already. No point comes twice: the one before the
// last is where the line really bends last.
void pull_tight(const Vec3& start, const Vec3& end, std::vector<Portal> portals, std::vector<Vec3>& out)
{
    portals.push_back({end, end});
    Vec3 apex = start, left = portals[0].left, right = portals[0].right;
    std::size_t left_at = 0, right_at = 0;
    const auto turn = [](const Vec3& a, const Vec3& b, const Vec3& c) { return cross_2d(b - a, c - a); };
    const auto same = [](const Vec3& a, const Vec3& b) { return distance_2d(a, b) < 0.01f; };
    // A corner that several openings share is turned at once for each of them, and the end is an opening of its own
    // with both sides in 1 point, so the search below finds both again.
    const auto bend = [&out, &end](const Vec3& at) {
        if (distance(at, out.back()) >= 0.01f && distance(at, end) >= 0.01f)
            out.push_back(at);
    };
    for (std::size_t i = 1; i < portals.size(); ++i)
    {
        const Vec3 l = portals[i].left, r = portals[i].right;
        if (turn(apex, right, r) >= 0)
        {
            if (same(apex, right) || turn(apex, left, r) < 0)
            {
                right = r;
                right_at = i;
            }
            else
            {
                bend(left);
                apex = left;
                i = left_at;
                right_at = left_at;
                right = apex;
                left = apex;
                continue;
            }
        }
        if (turn(apex, left, l) <= 0)
        {
            if (same(apex, left) || turn(apex, right, l) > 0)
            {
                left = l;
                left_at = i;
            }
            else
            {
                bend(right);
                apex = right;
                i = right_at;
                left_at = right_at;
                left = apex;
                right = apex;
                continue;
            }
        }
    }
    // A line has 2 points at least, also when it ends where it starts.
    if (out.size() > 1 && distance(out.back(), end) < 0.01f)
        out.back() = end;
    else
        out.push_back(end);
}

const NavEdge* link_between(const NavPolygon& from, PolyKey to, std::uint8_t traverse, const Vec3& near_point)
{
    const NavEdge* best = nullptr;
    float least = kForever;
    for (const NavEdge& edge : from.edges)
    {
        if (edge.to != to || edge.traverse != traverse)
            continue;
        const float away = distance_2d(near_point, closest_on_segment(near_point, edge.a, edge.b));
        if (away < least)
        {
            least = away;
            best = &edge;
        }
    }
    return best;
}

// Over a link from a point on it. False when the mover cannot take it.
bool cross_link(const Mover& mover, const NavEdge& edge, const NavPolygon& other, const Vec3& door, Vec3& landing,
                float& seconds)
{
    landing = door;
    seconds = 0;
    if (edge.traverse == kWalk)
        return true;
    if (edge.ride)
    {
        landing = edge.ride->off;
        seconds = edge.ride->seconds;
        return mover.rides > 0;
    }
    landing = closest_on_polygon(door, other);
    return link_seconds(mover, edge.traverse, distance(door, landing), seconds);
}
} // namespace

Vec3 closest_on_polygon(const Vec3& point, const NavPolygon& polygon)
{
    Vec3 best = point;
    if (inside(point, polygon.outline))
    {
        best.z = surface_height(point, polygon);
        return best;
    }
    float least = kForever;
    for (std::size_t i = 0; i < polygon.outline.size(); ++i)
    {
        const Vec3 at =
            closest_on_segment(point, polygon.outline[i], polygon.outline[(i + 1) % polygon.outline.size()]);
        const float away = distance_2d(point, at);
        if (away < least)
        {
            least = away;
            best = at;
        }
    }
    return best;
}

bool locate(const NavSource& nav, const Vec3& point, float reach, float height, Place& out)
{
    std::vector<PolyKey> keys;
    nav.around(point, reach, keys);
    float least = kForever;
    for (const PolyKey key : keys)
    {
        const NavPolygon* const polygon = nav.polygon(key);
        if (!polygon)
            continue;
        const Vec3 at = closest_on_polygon(point, *polygon);
        const float side = distance_2d(at, point), up = std::abs(at.z - point.z);
        if (side > reach || up > height)
            continue;
        // Standing over a polygon beats being near one.
        const float away = side + up;
        if (away < least)
        {
            least = away;
            out = {key, at};
        }
    }
    return least < kForever;
}

Walk walk(const NavSource& nav, const Place& from, const Vec3& to)
{
    Walk result;
    result.end = from;
    PolyKey key = from.polygon;
    std::set<PolyKey> seen;
    while (seen.insert(key).second)
    {
        const NavPolygon* const polygon = nav.polygon(key);
        if (!polygon)
        {
            result.blocked = true;
            return result;
        }
        if (inside(to, polygon->outline))
        {
            result.end = {key, closest_on_polygon(to, *polygon)};
            return result;
        }
        const bool against_clock = signed_area(polygon->outline) > 0;
        const NavEdge* out = nullptr;
        float farthest = -1;
        for (const NavEdge& edge : polygon->edges)
        {
            if (edge.traverse != kWalk)
                continue;
            float at = 0;
            // Only edges the walk leaves through, never the one it came in by.
            const float leaving = cross_2d(edge.b - edge.a, to - from.position);
            if ((against_clock ? leaving < 0 : leaving > 0) &&
                segments_cross(from.position, to, edge.a, edge.b, at) &&
                (at > farthest || (at == farthest && edge.to != kNoPolygon)))
            {
                farthest = at;
                out = &edge;
            }
        }
        if (!out)
        {
            // The start lies a hair outside its polygon. Nothing can be said about the walk.
            result.blocked = true;
            result.end.polygon = key;
            return result;
        }
        float at = 0;
        segments_cross(from.position, to, out->a, out->b, at);
        result.end = {key, closest_on_segment(lerp(from.position, to, at), out->a, out->b)};
        if (out->to == kNoPolygon || !nav.polygon(out->to))
        {
            result.blocked = true;
            result.wall = normalized(flat(out->b - out->a));
            return result;
        }
        key = out->to;
    }
    result.blocked = true;
    return result;
}

bool next_wall(const NavSource& nav, const WallEdge& from, bool forward, float slack, WallEdge& out)
{
    const NavPolygon* polygon = nav.polygon(from.polygon);
    if (!polygon || from.edge >= polygon->edges.size())
        return false;
    const NavEdge& start = polygon->edges[from.edge];
    const Vec3 corner = forward ? start.b : start.a;
    PolyKey key = from.polygon;
    std::size_t skip = from.edge;
    std::set<PolyKey> seen;
    // Turns around the corner from polygon to polygon until a wall touches it again.
    while (polygon && seen.insert(key).second)
    {
        const NavEdge* link = nullptr;
        for (std::size_t i = 0; i < polygon->edges.size(); ++i)
        {
            const NavEdge& edge = polygon->edges[i];
            if (i == skip || edge.traverse != kWalk)
                continue;
            const Vec3& near_end = forward ? edge.a : edge.b;
            if (distance_2d(near_end, corner) > slack || distance_2d(edge.a, edge.b) <= 0)
                continue;
            if (edge.to == kNoPolygon)
            {
                out = {key, i};
                return true;
            }
            link = &edge;
        }
        if (!link)
            return false;
        const PolyKey last = key;
        key = link->to;
        polygon = nav.polygon(key);
        skip = polygon ? polygon->edges.size() : 0;
        for (std::size_t i = 0; polygon && i < polygon->edges.size(); ++i)
            if (polygon->edges[i].to == last && polygon->edges[i].traverse == kWalk)
                skip = i;
    }
    return false;
}

bool link_seconds(const Mover& mover, std::uint8_t traverse, float length, float& out)
{
    if (mover.speed <= 0)
        return false;
    out = length / mover.speed;
    if (traverse == kWalk)
        return true;
    if (traverse >= 32 || !(mover.traverses >> traverse & 1u))
        return false;
    const auto clip = mover.traverse_seconds.find(traverse);
    if (clip != mover.traverse_seconds.end())
        out = std::max(out, clip->second);
    return true;
}

Flood flood(const NavSource& nav, const Place& from, const Mover& mover, float limit, const More& more, bool& open,
            const Usable& usable)
{
    struct Entry
    {
        float seconds;
        PolyKey key;
        bool operator<(const Entry& other) const
        {
            return seconds > other.seconds;
        }
    };
    Flood result;
    open = false;
    if (!nav.polygon(from.polygon))
        return result;
    result[from.polygon] = {0, from.position, kNoPolygon, kWalk};
    std::priority_queue<Entry> queue;
    queue.push({0, from.polygon});
    while (!queue.empty())
    {
        if (!go_on(more))
        {
            open = true;
            break;
        }
        const Entry entry = queue.top();
        queue.pop();
        const Reached here = result[entry.key];
        if (entry.seconds > here.seconds)
            continue;
        const NavPolygon* const polygon = nav.polygon(entry.key);
        if (!polygon)
            continue;
        for (const NavEdge& edge : polygon->edges)
        {
            const NavPolygon* const other = edge.to != kNoPolygon ? nav.polygon(edge.to) : nullptr;
            if (!other)
                continue;
            const Vec3 door = crossing(edge, here.at, other->centre);
            Vec3 landing;
            float step = 0, jump = 0;
            if (!link_seconds(mover, kWalk, distance(here.at, door), step) ||
                !cross_link(mover, edge, *other, door, landing, jump))
                continue;
            const float seconds = here.seconds + step + jump;
            if (seconds > limit)
                continue;
            const auto known = result.find(edge.to);
            if (known != result.end() && known->second.seconds <= seconds)
                continue;
            if (usable && known == result.end() && !usable(edge.to, *other))
                continue;
            result[edge.to] = {seconds, landing, entry.key, edge.traverse};
            queue.push({seconds, edge.to});
        }
    }
    return result;
}

Path find_path(const NavSource& nav, const PathQuery& query)
{
    struct Node
    {
        float cost = kForever;
        float seconds = 0;
        Vec3 at;
        PolyKey from = kNoPolygon;
        std::uint8_t traverse = kWalk;
        float travel = 0; // seconds of the link into this node
        const NavEdge* ride = nullptr; // that link, when it is a zipline
        float exposure = -1; // below 0: not looked at yet, counted as hidden, which is a lower bound
        bool closed = false;
    };
    struct Entry
    {
        float total;
        float cost;
        PolyKey key;
        bool operator<(const Entry& other) const
        {
            return total > other.total;
        }
    };
    Path path;
    if (!nav.polygon(query.from.polygon) || query.goals.empty() || query.mover.speed <= 0)
        return path;
    const float weight = query.exposure ? std::max(query.exposure_weight, 0.0f) : 0.0f;
    // Never more than the truth, so a line that is faster or liked better than walking counts at its best.
    const float fastest = query.mover.rides > 0 ? std::max(query.mover.speed, query.mover.ride_speed /
                                                                                  std::min(query.mover.rides, 1.0f))
                                                : query.mover.speed;
    std::unordered_map<const Ride*, float> seen_rides;
    const auto ride_exposure = [&](const Ride& ride) {
        if (weight <= 0 || !query.ride_exposure)
            return 0.0f;
        const auto [known, fresh] = seen_rides.try_emplace(&ride, 0.0f);
        if (fresh)
            known->second = std::clamp(query.ride_exposure(ride), 0.0f, 1.0f);
        return known->second;
    };
    const auto estimate = [&](const Vec3& at) {
        float least = kForever;
        for (const PathGoal& goal : query.goals)
            least = std::min(least, distance(at, goal.place.position) / fastest +
                                        std::max(goal.terminal, 0.0f));
        return least;
    };
    const auto toward = [&](const Vec3& at) {
        const PathGoal* best = &query.goals.front();
        float least = kForever;
        for (const PathGoal& goal : query.goals)
        {
            const float value = distance(at, goal.place.position) / query.mover.speed + std::max(goal.terminal, 0.0f);
            if (value < least)
            {
                least = value;
                best = &goal;
            }
        }
        return best->place.position;
    };

    std::unordered_map<PolyKey, Node> nodes;
    std::priority_queue<Entry> queue;
    Node first;
    first.cost = 0;
    first.at = query.from.position;
    nodes[query.from.polygon] = first;
    queue.push({estimate(first.at), 0, query.from.polygon});
    float best_cost = kForever;
    PolyKey best_polygon = kNoPolygon;
    std::size_t best_goal = 0;

    while (!queue.empty())
    {
        const Entry entry = queue.top();
        if (entry.total >= best_cost)
            break;
        if (!go_on(query.more))
        {
            path.open = true;
            break;
        }
        queue.pop();
        Node& node = nodes[entry.key];
        if (node.closed || entry.cost > node.cost)
            continue;
        const NavPolygon* const polygon = nav.polygon(entry.key);
        if (!polygon)
            continue;
        if (weight > 0 && node.exposure < 0)
        {
            node.exposure = std::clamp(query.exposure(*polygon), 0.0f, 1.0f);
            const float more_cost = node.travel * weight * node.exposure;
            if (more_cost > 0)
            {
                // The truth is dearer than the bound. The node waits its new turn.
                node.cost += more_cost;
                queue.push({node.cost + estimate(node.at), node.cost, entry.key});
                continue;
            }
        }
        node.closed = true;
        const Node here = node; // the map may move its nodes below
        const float seen = std::max(here.exposure, 0.0f);

        for (std::size_t i = 0; i < query.goals.size(); ++i)
        {
            const PathGoal& goal = query.goals[i];
            if (goal.place.polygon != entry.key)
                continue;
            const float seconds = distance(here.at, goal.place.position) / query.mover.speed;
            const float total =
                here.cost + seconds * (1 + weight * seen) + std::max(goal.terminal, 0.0f) +
                (query.barrier ? std::max(query.barrier(here.at, goal.place.position), 0.0f) : 0.0f);
            if (total < best_cost)
            {
                best_cost = total;
                best_polygon = entry.key;
                best_goal = i;
            }
        }
        const Vec3 target = toward(here.at);
        for (const NavEdge& edge : polygon->edges)
        {
            const NavPolygon* const other = edge.to != kNoPolygon ? nav.polygon(edge.to) : nullptr;
            if (!other)
                continue;
            const Vec3 door = crossing(edge, here.at, target);
            Vec3 landing;
            float step = 0, jump = 0;
            if (!link_seconds(query.mover, kWalk, distance(here.at, door), step) ||
                !cross_link(query.mover, edge, *other, door, landing, jump))
                continue;
            Node& next = nodes[edge.to];
            if (next.closed)
                continue;
            const float seconds = here.seconds + step + jump;
            const float extra = (query.extra ? std::max(query.extra(*other, seconds), 0.0f) : 0.0f) +
                                (query.barrier ? std::max(query.barrier(here.at, door), 0.0f) : 0.0f);
            if (extra == kForever)
                continue;
            // The walk up to the link is inside this polygon and seen as this polygon is. The jump belongs to the
            // next one.
            const float known = std::max(next.exposure, 0.0f);
            const float link = edge.ride ? jump * (query.mover.rides + weight * ride_exposure(*edge.ride))
                                         : jump * (1 + weight * known);
            const float cost = here.cost + step * (1 + weight * seen) + link + extra;
            if (cost >= next.cost)
                continue;
            next.cost = cost;
            next.seconds = seconds;
            next.at = landing;
            next.from = entry.key;
            next.traverse = edge.traverse;
            next.travel = edge.ride ? 0 : jump; // a ride has paid for being seen
            next.ride = edge.ride ? &edge : nullptr;
            queue.push({cost + estimate(landing), cost, edge.to});
        }
    }
    if (best_polygon == kNoPolygon)
        return path;

    path.found = true;
    path.cost = best_cost;
    path.goal = best_goal;
    for (PolyKey key = best_polygon; key != kNoPolygon; key = nodes[key].from)
    {
        const Node& node = nodes[key];
        PathStep step{key, node.traverse, node.seconds, std::max(node.exposure, 0.0f)};
        if (node.ride)
        {
            step.ride = node.ride->ride;
            step.ride_exposure = ride_exposure(*step.ride);
        }
        path.corridor.push_back(std::move(step));
    }
    std::reverse(path.corridor.begin(), path.corridor.end());

    // The line through the corridor. A traverse is a fixed pair of points between 2 stretches of walking.
    const Vec3 end = query.goals[best_goal].place.position;
    path.points.push_back(query.from.position);
    Vec3 start = query.from.position;
    std::vector<Portal> portals;
    for (std::size_t i = 1; i < path.corridor.size(); ++i)
    {
        const NavPolygon& from = *nav.polygon(path.corridor[i - 1].polygon);
        const NavPolygon& to = *nav.polygon(path.corridor[i].polygon);
        const Node& entered = nodes[path.corridor[i].polygon];
        const NavEdge* const edge =
            entered.ride ? entered.ride : link_between(from, to.key, path.corridor[i].traverse, entered.at);
        if (!edge)
            continue;
        if (edge->traverse == kWalk)
        {
            const bool against_clock = signed_area(from.outline) > 0;
            // Going out over an edge of an outline that runs against the clock, its start is on the right.
            portals.push_back(against_clock ? Portal{edge->b, edge->a} : Portal{edge->a, edge->b});
            continue;
        }
        const Vec3 landing = nodes[path.corridor[i].polygon].at;
        const Vec3 leap = closest_on_segment(landing, edge->a, edge->b);
        pull_tight(start, leap, std::move(portals), path.points);
        portals.clear();
        path.points.push_back(landing);
        start = landing;
    }
    pull_tight(start, end, std::move(portals), path.points);

    const Node& last = nodes[best_polygon];
    path.seconds = last.seconds + distance(last.at, end) / query.mover.speed;
    sum_exposure(path);
    return path;
}

void sum_exposure(Path& path)
{
    path.exposed_seconds = path.longest_exposed_seconds = 0;
    float stretch = 0;
    const auto spend = [&](float seconds, float seen) {
        path.exposed_seconds += seconds * seen;
        stretch = seen > 0 ? stretch + seconds : 0;
        path.longest_exposed_seconds = std::max(path.longest_exposed_seconds, stretch);
    };
    // Seconds per polygon, from arrival to arrival. A ride lies between 2 of them.
    for (std::size_t i = 0; i < path.corridor.size(); ++i)
    {
        const PathStep* const next = i + 1 < path.corridor.size() ? &path.corridor[i + 1] : nullptr;
        const float ride = next && next->ride ? next->ride->seconds : 0.0f;
        const float leave = next ? next->arrival : path.seconds;
        spend(std::max(leave - path.corridor[i].arrival - ride, 0.0f), path.corridor[i].exposure);
        if (ride > 0)
            spend(ride, next->ride_exposure);
    }
}
} // namespace npci::spatial
