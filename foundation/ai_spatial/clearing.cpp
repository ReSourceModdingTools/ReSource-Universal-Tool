#include "clearing.hpp"

#include <limits>
#include <map>
#include <numeric>
#include <set>

namespace npci::spatial
{
namespace
{
constexpr float kForever = std::numeric_limits<float>::infinity();

struct Wall
{
    WallEdge at;
    Vec3 a, b;
};

// How wide the walkable ground is across a direction.
float ground_width(const NavSource& nav, const Place& at, const Vec3& across, float reach)
{
    const Walk one = walk(nav, at, at.position + across * reach);
    const Walk two = walk(nav, at, at.position - across * reach);
    return distance_2d(one.end.position, at.position) + distance_2d(two.end.position, at.position);
}

// Whether going from polygon to polygon over this link passes a threshold.
bool passes(const Threshold& threshold, const NavPolygon& from, const NavEdge& edge, const NavPolygon& to)
{
    // The mesh ends lie inside the opening. A hair more on both sides closes the gap to the wall.
    const Vec3 more = normalized(flat(threshold.b - threshold.a));
    const Vec3 a = threshold.a - more, b = threshold.b + more;
    const Vec3 door = lerp(edge.a, edge.b, 0.5f);
    if (std::abs(door.z - threshold.centre.z) > from.radius + to.radius)
        return false;
    // Counted twice means in and out again.
    float at = 0;
    const bool first = segments_cross(from.centre, door, a, b, at) && at < 1;
    const bool second = segments_cross(door, to.centre, a, b, at);
    return first != second;
}

struct Links
{
    std::map<PolyKey, std::vector<PolyKey>> to;
};
Links region_links(const NavSource& nav, const std::vector<Threshold>& thresholds, const Vec3& centre, float radius)
{
    std::vector<PolyKey> keys;
    nav.around(centre, radius, keys);
    Links links;
    for (const PolyKey key : keys)
        if (nav.polygon(key))
            links.to[key];
    for (auto& [key, others] : links.to)
    {
        const NavPolygon& polygon = *nav.polygon(key);
        for (const NavEdge& edge : polygon.edges)
        {
            if (edge.to == kNoPolygon || edge.traverse != kWalk || !links.to.count(edge.to))
                continue;
            const NavPolygon& other = *nav.polygon(edge.to);
            const bool cut = std::any_of(thresholds.begin(), thresholds.end(), [&](const Threshold& threshold) {
                return passes(threshold, polygon, edge, other);
            });
            if (!cut)
                others.push_back(edge.to);
        }
    }
    return links;
}

Region collect(const NavSource& nav, const std::vector<Threshold>& thresholds, const Links& links, PolyKey start,
               std::set<PolyKey>& used)
{
    Region region;
    std::vector<PolyKey> queue{start};
    used.insert(start);
    while (!queue.empty())
    {
        const PolyKey key = queue.back();
        queue.pop_back();
        region.polygons.push_back(key);
        const auto found = links.to.find(key);
        if (found == links.to.end())
            continue;
        for (const PolyKey other : found->second)
            if (used.insert(other).second)
                queue.push_back(other);
    }
    std::sort(region.polygons.begin(), region.polygons.end());
    Vec3 sum;
    for (const PolyKey key : region.polygons)
    {
        const NavPolygon& polygon = *nav.polygon(key);
        const float area = std::abs(signed_area(polygon.outline));
        region.area += area;
        sum = sum + polygon.centre * area;
    }
    if (region.area > 0)
        region.centre = sum * (1.0f / region.area);
    const std::set<PolyKey> mine(region.polygons.begin(), region.polygons.end());
    for (std::size_t i = 0; i < thresholds.size(); ++i)
    {
        const Threshold& threshold = thresholds[i];
        bool touches = mine.count(threshold.polygon) != 0;
        for (const PolyKey key : region.polygons)
        {
            if (touches)
                break;
            const NavPolygon& polygon = *nav.polygon(key);
            touches = distance(closest_on_polygon(threshold.centre, polygon), threshold.centre) <= threshold.width;
        }
        if (touches)
            region.thresholds.push_back(i);
    }
    return region;
}
} // namespace

float passage_depth(const Threshold& threshold, const Body& body)
{
    return threshold.width + (body.radius + body.mesh_voxel) * 2;
}

void merge_threshold(std::vector<Threshold>& list, const Threshold& threshold, const Body& body)
{
    const auto close = std::find_if(list.begin(), list.end(), [&](const Threshold& known) {
        return distance(known.centre, threshold.centre) <= body.radius * 2 &&
               std::abs(dot(known.through, threshold.through)) > std::cos(radians(45));
    });
    // The frame has 4 corners. The narrowest pair speaks for all of them.
    if (close == list.end())
        list.push_back(threshold);
    else if (threshold.width < close->width)
        *close = threshold;
}

std::vector<Threshold> find_thresholds(const NavSource& nav, TraceSource& traces, const Vec3& centre, float radius,
                                       const Body& body, const ClearingSettings& settings, const More& more,
                                       PolyKey only)
{
    std::vector<Threshold> result;
    std::vector<PolyKey> keys;
    nav.around(centre, radius, keys);
    std::sort(keys.begin(), keys.end());
    std::vector<Wall> walls;
    for (const PolyKey key : keys)
        if (const NavPolygon* const polygon = nav.polygon(key))
            for (std::size_t i = 0; i < polygon->edges.size(); ++i)
            {
                const NavEdge& edge = polygon->edges[i];
                if (edge.to == kNoPolygon && edge.traverse == kWalk && distance_2d(edge.a, edge.b) > 0)
                    walls.push_back({{key, i}, edge.a, edge.b});
            }
    const float margin = body.radius * 2; // the mesh keeps a radius away from each side
    const float slack = std::max(body.mesh_voxel, 0.1f);
    for (const Wall& wall : walls)
    {
        if (only != kNoPolygon && wall.at.polygon != only)
            continue;
        if (!go_on(more))
            break;
        WallEdge next;
        const NavPolygon& polygon = *nav.polygon(wall.at.polygon);
        if (!next_wall(nav, wall.at, true, slack, next))
            continue;
        const NavEdge& after = nav.polygon(next.polygon)->edges[next.edge];
        const Vec3 one = normalized(flat(wall.b - wall.a)), two = normalized(flat(after.b - after.a));
        // Only where the wall turns away from the ground can an opening begin.
        const float turn = cross_2d(one, two) * (signed_area(polygon.outline) > 0 ? 1.0f : -1.0f);
        if (turn >= -std::sin(radians(15)))
            continue;
        const Vec3 corner = wall.b;
        Vec3 across;
        float least = settings.widest - margin;
        for (const Wall& other : walls)
        {
            const Vec3 at = closest_on_segment(corner, other.a, other.b);
            const float away = distance_2d(corner, at);
            if (away >= least || std::abs(at.z - corner.z) > body.height)
                continue;
            // The walls that meet in the corner are no opposite side.
            const bool own = (other.at.polygon == wall.at.polygon && other.at.edge == wall.at.edge) ||
                             (other.at.polygon == next.polygon && other.at.edge == next.edge) || away <= slack;
            // Neither is what lies further along one of them, such as the other end of the frame. Straight ahead of
            // where a wall ends is the opposite: there stands the other side of a doorway in this wall.
            const Vec3 way = normalized(flat(at - corner));
            const float along_wall = std::cos(radians(15));
            if (own || dot_2d(one, way) < -along_wall || dot_2d(two, way) > along_wall)
                continue;
            const Vec3 middle = lerp(corner, at, 0.5f);
            Place place;
            if (!locate(nav, middle, slack, body.step + slack, place))
                continue;
            const Walk there = walk(nav, place, lerp(corner, at, 0.95f));
            const Walk back = walk(nav, place, lerp(corner, at, 0.05f));
            if (there.blocked || back.blocked)
                continue;
            least = away;
            across = at;
        }
        if (least >= settings.widest - margin)
            continue;
        Threshold threshold;
        threshold.a = corner;
        threshold.b = across;
        threshold.centre = lerp(corner, across, 0.5f);
        const Vec3 along = normalized(flat(across - corner));
        threshold.through = left_of(along);
        Place place;
        if (!locate(nav, threshold.centre, slack, body.step + slack, place))
            continue;
        threshold.centre = place.position;
        threshold.polygon = place.polygon;
        threshold.width = least + margin;
        // A corridor is as narrow as its door. Only a place where the ground widens on both sides is one.
        bool wider = true;
        float shift = 0;
        for (const float side : {1.0f, -1.0f})
        {
            bool found = false;
            for (float away = body.radius; away <= passage_depth(threshold, body) && !found; away += body.radius)
            {
                const Walk move = walk(nav, place, place.position + threshold.through * (side * away));
                if (move.blocked)
                    break;
                found = ground_width(nav, move.end, along, settings.widest) >= least + margin;
                if (found)
                    shift += side * away * 0.5f;
            }
            wider = wider && found;
        }
        if (!wider)
            continue;
        // The corner is on 1 face of the wall. The middle of the frame is the same from all of its corners.
        const Walk middle = walk(nav, place, place.position + threshold.through * shift);
        if (!middle.blocked)
        {
            const Walk one_side = walk(nav, middle.end, middle.end.position - along * settings.widest);
            const Walk other_side = walk(nav, middle.end, middle.end.position + along * settings.widest);
            const float width = distance_2d(one_side.end.position, other_side.end.position);
            Place between;
            // Between 2 posts the narrowest place is the one found first.
            if (width <= least + slack &&
                locate(nav, lerp(one_side.end.position, other_side.end.position, 0.5f), slack, body.step + slack,
                       between))
            {
                threshold.a = one_side.end.position;
                threshold.b = other_side.end.position;
                threshold.centre = between.position;
                threshold.polygon = between.polygon;
                threshold.width = width + margin;
            }
        }
        merge_threshold(result, threshold, body);
    }
    for (Threshold& threshold : result)
    {
        threshold.bodies = std::max(static_cast<int>(threshold.width / margin), 1);
        const Vec3 low = raised(threshold.centre, body.step);
        const Hit up = traces.line(low, raised(threshold.centre, body.height * 4), Ray::body);
        threshold.height = up.hit ? up.position.z - threshold.centre.z : 0.0f;
        const Vec3 step = threshold.through * (body.radius * 2);
        const Vec3 chest = raised(threshold.centre, body.crouched_eye);
        const Hit across = traces.line(chest - step, chest + step, Ray::body);
        if (across.hit)
            threshold.door = across.entity;
        const auto part = [](float value) {
            return static_cast<std::uint64_t>(static_cast<std::int64_t>(std::llround(value)) & 0xfffff);
        };
        threshold.id =
            1 + (part(threshold.centre.x) << 40 | part(threshold.centre.y) << 20 | part(threshold.centre.z));
    }
    return result;
}

std::vector<Region> find_regions(const NavSource& nav, const std::vector<Threshold>& thresholds, const Vec3& centre,
                                 float radius)
{
    const Links links = region_links(nav, thresholds, centre, radius);
    std::vector<Region> result;
    std::set<PolyKey> used;
    for (const auto& [key, others] : links.to)
        if (!used.count(key))
            result.push_back(collect(nav, thresholds, links, key, used));
    return result;
}

Region region_behind(const NavSource& nav, const std::vector<Threshold>& thresholds, const Threshold& threshold,
                     const Vec3& inward, float radius)
{
    // The first polygon whose middle lies on the far side, found by walking through.
    const Links links = region_links(nav, thresholds, threshold.centre, radius);
    PolyKey start = kNoPolygon;
    float least = kForever;
    for (const auto& [key, others] : links.to)
    {
        const NavPolygon& polygon = *nav.polygon(key);
        const Vec3 way = polygon.centre - threshold.centre;
        const Walk move = walk(nav, {threshold.polygon, threshold.centre}, polygon.centre);
        const float away = length(flat(way));
        if (dot_2d(way, inward) > 0 && !move.blocked && away < least)
        {
            least = away;
            start = key;
        }
    }
    if (start == kNoPolygon)
        return {};
    std::set<PolyKey> used;
    return collect(nav, thresholds, links, start, used);
}

ClearingPlan plan_clearing(const NavSource& nav, TraceSource& traces, const std::vector<Threshold>& thresholds,
                           const Threshold& threshold, const Vec3& from, std::size_t people, const Body& body,
                           const ClearingSettings& settings, const More& more)
{
    ClearingPlan plan;
    plan.threshold = threshold;
    plan.inward = dot_2d(threshold.through, threshold.centre - from) >= 0 ? threshold.through
                                                                         : threshold.through * -1.0f;
    plan.room = region_behind(nav, thresholds, threshold, plan.inward, settings.room_radius);
    if (plan.room.polygons.empty())
        return plan;
    plan.found = true;
    const Vec3 in = plan.inward, left = left_of(in);
    const Place door{threshold.polygon, threshold.centre};
    const float half = threshold.width * 0.5f;

    // What has to be seen: the room's outline, where somebody can stand against a wall.
    std::vector<Vec3> looks;
    const auto add_look = [&](const Vec3& at) {
        if (dot_2d(at - threshold.centre, in) <= body.radius)
            return;
        for (const Vec3& known : looks)
            if (distance(known, at) < settings.corner_step)
                return;
        looks.push_back(at);
    };
    // Real corners first, so that thinning keeps them.
    for (const bool corners : {true, false})
        for (const PolyKey key : plan.room.polygons)
        {
            const NavPolygon& polygon = *nav.polygon(key);
            for (std::size_t i = 0; i < polygon.edges.size(); ++i)
            {
                const NavEdge& edge = polygon.edges[i];
                if (edge.to != kNoPolygon || edge.traverse != kWalk)
                    continue;
                if (!corners)
                {
                    add_look(lerp(edge.a, edge.b, 0.5f));
                    continue;
                }
                WallEdge next;
                if (!next_wall(nav, {key, i}, true, std::max(body.mesh_voxel, 0.1f), next))
                    continue;
                const NavEdge& after = nav.polygon(next.polygon)->edges[next.edge];
                const float turn = std::abs(cross_2d(normalized(flat(edge.b - edge.a)),
                                                     normalized(flat(after.b - after.a))));
                if (turn > std::sin(radians(30)))
                    add_look(edge.b);
            }
        }
    const auto sees = [&](const Vec3& feet, const Vec3& at) {
        return traces.clear(raised(feet, body.standing_eye), raised(at, body.crouched_eye), Ray::sight);
    };

    // The stack: along the wall on both sides of the frame, out of the line through the opening.
    const float back = body.radius + body.mesh_voxel;
    for (int side = 0; side < 2; ++side)
    {
        const Vec3 way = left * (side == 0 ? 1.0f : -1.0f);
        for (std::size_t i = 0; i < std::max<std::size_t>(people, 1); ++i)
        {
            const float out = half + back + body.radius * 2 * static_cast<float>(i);
            // The wall is as thick as it is: the first free depth in front of it is taken.
            bool placed = false;
            for (float depth = back; depth <= passage_depth(threshold, body) && !placed; depth += body.radius)
            {
                const Walk front = walk(nav, door, threshold.centre - in * depth);
                if (front.blocked)
                    break;
                const Walk move = walk(nav, front.end, front.end.position + way * out);
                if (move.blocked)
                    continue;
                plan.stack.push_back({move.end.position, move.end.polygon, yaw_of(threshold.centre - move.end.position),
                                      side, static_cast<int>(i)});
                placed = true;
            }
            if (!placed)
                break;
        }
    }

    // The pie: around the frame from one side to the other, each step no wider than a body.
    std::vector<int> seen(looks.size(), 0);
    const float ring = std::max(settings.pie_distance, half + back);
    const float turn_step = std::max(2 * body.radius / ring * 180.0f / kPi, 1.0f);
    // It starts on the side the team comes from.
    const float start_sign = dot_2d(from - threshold.centre, left) >= 0 ? 1.0f : -1.0f;
    for (float angle = 80; angle >= -80; angle -= turn_step)
    {
        if (!go_on(more))
        {
            plan.open = true;
            break;
        }
        const Vec3 way = from_yaw(yaw_of(in * -1.0f) - angle * start_sign);
        const Walk move = walk(nav, door, threshold.centre + way * ring);
        // Close to the wall the ring is cut short. A place in the opening itself is no place to look from.
        if (dot_2d(threshold.centre - move.end.position, in) < back)
            continue;
        PiePoint point;
        point.position = move.end.position;
        point.polygon = move.end.polygon;
        for (std::size_t i = 0; i < looks.size(); ++i)
            if (!seen[i] && sees(point.position, looks[i]))
            {
                seen[i] = 1;
                point.reveals.push_back(i);
            }
        if (point.reveals.empty())
            continue;
        Vec3 aim;
        for (const std::size_t i : point.reveals)
            aim = aim + normalized(flat(looks[i] - point.position));
        point.yaw = yaw_of(aim);
        plan.pie.push_back(std::move(point));
    }

    // Corners in the order of danger: the ones the pie could not show, the nearest first, and then by the turn away
    // from the line of entry, because the wide turn is what an entering person forgets.
    std::vector<std::size_t> order(looks.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    const auto away = [&](std::size_t i) { return distance(looks[i], threshold.centre); };
    const auto turn = [&](std::size_t i) {
        return std::abs(yaw_delta(yaw_of(looks[i] - threshold.centre), yaw_of(in)));
    };
    std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        if (seen[a] != seen[b])
            return seen[a] < seen[b];
        if (away(a) != away(b))
            return away(a) < away(b);
        return turn(a) != turn(b) ? turn(a) > turn(b) : a < b;
    });
    std::vector<std::size_t> renamed(looks.size());
    for (std::size_t i = 0; i < order.size(); ++i)
    {
        renamed[order[i]] = i;
        plan.corners.push_back({looks[order[i]], seen[order[i]] == 0, away(order[i])});
    }
    for (PiePoint& point : plan.pie)
        for (std::size_t& index : point.reveals)
            index = renamed[index];

    // Inside: places off the line of the door from which everything is seen, chosen greedily.
    struct Stand
    {
        Vec3 position;
        PolyKey polygon;
        std::vector<char> sees;
    };
    std::vector<Stand> stands;
    const auto add_stand = [&](PolyKey key, const Vec3& at) {
        const Vec3 way = at - threshold.centre;
        const bool in_funnel = std::abs(dot_2d(way, left)) < half;
        if (dot_2d(way, in) < back || in_funnel)
            return;
        for (const Stand& known : stands)
            if (distance(known.position, at) < body.radius * 2)
                return;
        stands.push_back({at, key, {}});
    };
    for (const PolyKey key : plan.room.polygons)
    {
        const NavPolygon& polygon = *nav.polygon(key);
        add_stand(key, polygon.centre);
        // Just inside each corner of the ground: this is where a person hugs the wall.
        for (const Vec3& corner : polygon.outline)
            add_stand(key, lerp(corner, polygon.centre,
                                std::min(body.radius / std::max(distance(corner, polygon.centre), body.radius), 1.0f)));
    }
    std::sort(stands.begin(), stands.end(), [&](const Stand& a, const Stand& b) {
        return distance(a.position, threshold.centre) < distance(b.position, threshold.centre);
    });
    for (Stand& stand : stands)
    {
        if (!go_on(more))
        {
            plan.open = true;
            break;
        }
        for (const HiddenCorner& corner : plan.corners)
            stand.sees.push_back(sees(stand.position, corner.position) ? 1 : 0);
    }
    stands.erase(std::remove_if(stands.begin(), stands.end(),
                                [&](const Stand& stand) { return stand.sees.size() != plan.corners.size(); }),
                 stands.end());
    std::vector<char> covered(plan.corners.size(), 0);
    std::vector<const Stand*> chosen;
    int last_side = 0;
    while (chosen.size() < people)
    {
        const Stand* best = nullptr;
        float best_score = -kForever;
        for (const Stand& stand : stands)
        {
            if (std::find(chosen.begin(), chosen.end(), &stand) != chosen.end())
                continue;
            float gain = 0;
            for (std::size_t i = 0; i < covered.size(); ++i)
                if (stand.sees[i] && !covered[i])
                    gain += plan.corners[i].after_pie ? 2.0f : 1.0f;
            const int side = dot_2d(stand.position - threshold.centre, left) >= 0 ? 1 : -1;
            // People go in to alternating sides, and nobody walks deeper than needed.
            const float score = gain + (side != last_side ? 1.0f : 0.0f) -
                                distance(stand.position, threshold.centre) / std::max(settings.room_radius, 1.0f);
            if (score > best_score)
            {
                best_score = score;
                best = &stand;
            }
        }
        if (!best)
            break;
        chosen.push_back(best);
        last_side = dot_2d(best->position - threshold.centre, left) >= 0 ? 1 : -1;
        for (std::size_t i = 0; i < covered.size(); ++i)
            covered[i] = static_cast<char>(covered[i] | best->sees[i]);
    }

    // Sectors: the half circle ahead is shared out in the order people stand, right to left, so that no 2 sectors
    // cross and nobody aims over a teammate.
    std::vector<std::size_t> by_side(chosen.size());
    std::iota(by_side.begin(), by_side.end(), std::size_t{0});
    std::sort(by_side.begin(), by_side.end(), [&](std::size_t a, std::size_t b) {
        return dot_2d(chosen[a]->position - threshold.centre, left) <
               dot_2d(chosen[b]->position - threshold.centre, left);
    });
    const float forward = yaw_of(in);
    const float width = chosen.empty() ? 0.0f : 180.0f / static_cast<float>(chosen.size());
    plan.interior.resize(chosen.size());
    for (std::size_t rank = 0; rank < by_side.size(); ++rank)
    {
        const std::size_t i = by_side[rank];
        InteriorPoint& point = plan.interior[i];
        point.position = chosen[i]->position;
        point.polygon = chosen[i]->polygon;
        const float start = forward - 90 + width * static_cast<float>(rank);
        point.sector_from = start - settings.sector_overlap * 0.5f;
        point.sector_to = start + width + settings.sector_overlap * 0.5f;
        point.yaw = start + width * 0.5f;
    }
    for (std::size_t c = 0; c < plan.corners.size(); ++c)
    {
        // A corner belongs to the one whose sector it lies in, or else to the first who sees it.
        std::size_t owner = chosen.size();
        float least = kForever;
        for (std::size_t i = 0; i < chosen.size(); ++i)
        {
            if (!chosen[i]->sees[c])
                continue;
            const float off = std::abs(
                yaw_delta(yaw_of(plan.corners[c].position - chosen[i]->position), plan.interior[i].yaw));
            if (off < least)
            {
                least = off;
                owner = i;
            }
        }
        if (owner < chosen.size())
            plan.interior[owner].corners.push_back(c);
    }
    return plan;
}
} // namespace npci::spatial
