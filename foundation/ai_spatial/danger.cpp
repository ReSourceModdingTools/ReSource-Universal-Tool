#include "danger.hpp"

#include <limits>

namespace npci::spatial
{
namespace
{
constexpr float kForever = std::numeric_limits<float>::infinity();

float zone_distance(const Zone& zone, const Vec3& point)
{
    const Vec3 way = zone.end - zone.centre;
    const float size = dot(way, way);
    const float t = size > 0 ? std::clamp(dot(point - zone.centre, way) / size, 0.0f, 1.0f) : 0.0f;
    return distance(point, zone.centre + way * t);
}

// The point of a standing body closest to a height.
Vec3 body_at(const Vec3& feet, const Body& body, float height)
{
    return {feet.x, feet.y, std::clamp(height, feet.z, feet.z + body.height)};
}
} // namespace

const char* name_of(EscapeAction action)
{
    switch (action)
    {
    case EscapeAction::none:
        return "none";
    case EscapeAction::relocate:
        return "relocate";
    case EscapeAction::cover:
        return "cover";
    case EscapeAction::dodge:
        return "dodge";
    case EscapeAction::brace:
        return "brace";
    }
    return "unknown";
}

float zone_reach(const Zone& zone, const Vec3& point)
{
    if (zone.shape == ZoneShape::cone)
        return distance(point, zone.centre) - distance(zone.end, zone.centre) - zone.error;
    if (zone.shape == ZoneShape::cylinder)
        return distance_2d(point, zone.centre) - zone.outer_radius - zone.error;
    return zone_distance(zone, point) - zone.outer_radius - zone.error;
}

float zone_share(const Zone& zone, const Vec3& feet, const Body& body, double at)
{
    if (at < zone.starts || (zone.ends > 0 && at > zone.ends))
        return 0;
    const Vec3 point = body_at(feet, body, zone.centre.z);
    float away = 0;
    switch (zone.shape)
    {
    case ZoneShape::cylinder:
        if (feet.z + body.height < zone.centre.z || feet.z > zone.centre.z + zone.height)
            return 0;
        away = distance_2d(feet, zone.centre);
        break;
    case ZoneShape::cone:
    {
        const Vec3 axis = zone.end - zone.centre;
        const Vec3 way = body_at(feet, body, zone.centre.z + axis.z * 0.5f) - zone.centre;
        const float reach = length(axis), far_off = length(way);
        if (reach <= 0 || far_off - body.radius > reach + zone.error)
            return 0;
        if (far_off <= body.radius)
            return 1;
        const float turn = std::acos(std::clamp(dot(axis, way) / (reach * far_off), -1.0f, 1.0f)) * 180.0f / kPi;
        const float wide = std::atan2(body.radius + zone.error, far_off) * 180.0f / kPi;
        return turn <= zone.half_angle + wide ? 1.0f : 0.0f;
    }
    case ZoneShape::sphere:
        away = distance(point, zone.centre);
        break;
    case ZoneShape::capsule:
    {
        const Vec3 low = body_at(feet, body, zone.centre.z), high = body_at(feet, body, zone.end.z);
        away = std::min(zone_distance(zone, low), zone_distance(zone, high));
        break;
    }
    }
    away = std::max(away - body.radius, 0.0f);
    const float outer = zone.outer_radius + zone.error, inner = std::min(zone.inner_radius + zone.error, outer);
    if (away >= outer)
        return 0;
    return away <= inner || outer <= inner ? 1.0f : (outer - away) / (outer - inner);
}

void DangerMap::set(Zone zone)
{
    ++revision_;
    for (Zone& known : zones_)
        if (known.id == zone.id)
        {
            known = std::move(zone);
            return;
        }
    zones_.push_back(std::move(zone));
}

bool DangerMap::remove(const std::string& id)
{
    const auto gone = std::remove_if(zones_.begin(), zones_.end(), [&](const Zone& zone) { return zone.id == id; });
    if (gone == zones_.end())
        return false;
    zones_.erase(gone, zones_.end());
    ++revision_;
    return true;
}

void DangerMap::expire(double now)
{
    const auto gone = std::remove_if(zones_.begin(), zones_.end(),
                                     [&](const Zone& zone) { return zone.ends > 0 && zone.ends < now; });
    if (gone == zones_.end())
        return;
    zones_.erase(gone, zones_.end());
    ++revision_;
}

void DangerMap::clear()
{
    zones_.clear();
    ++revision_;
}

const std::vector<Zone>& DangerMap::zones() const
{
    return zones_;
}

std::uint64_t DangerMap::revision() const
{
    return revision_;
}

float DangerMap::damage(const Vec3& feet, const Body& body, int team, double from, double until) const
{
    float total = 0;
    for (const Zone& zone : zones_)
    {
        if (zone.team != 0 && zone.team == team)
            continue;
        const double start = std::max(from, zone.starts);
        const double end = zone.ends > 0 ? std::min(until, zone.ends) : until;
        if (start > end)
            continue;
        const float share = zone_share(zone, feet, body, start);
        total += share * zone.damage * (zone.lasting ? static_cast<float>(end - start) : 1.0f);
    }
    return total;
}

bool DangerMap::inside(const Vec3& feet, const Body& body, int team, double from, double until) const
{
    for (const Zone& zone : zones_)
    {
        if (zone.team != 0 && zone.team == team)
            continue;
        const double start = std::max(from, zone.starts);
        if (start <= (zone.ends > 0 ? std::min(until, zone.ends) : until) && zone_share(zone, feet, body, start) > 0)
            return true;
    }
    return false;
}

bool DangerMap::blocks_sight(const Vec3& a, const Vec3& b, double at) const
{
    return blocks(&Zone::blocks_sight, a, b, at);
}

bool DangerMap::blocks_shots(const Vec3& a, const Vec3& b, double at) const
{
    return blocks(&Zone::blocks_shots, a, b, at);
}

bool DangerMap::blocks(bool Zone::*what, const Vec3& a, const Vec3& b, double at) const
{
    for (const Zone& zone : zones_)
    {
        if (!(zone.*what) || at < zone.starts || (zone.ends > 0 && at > zone.ends))
            continue;
        const Vec3 way = b - a;
        const float size = dot(way, way);
        const float t = size > 0 ? std::clamp(dot(zone.centre - a, way) / size, 0.0f, 1.0f) : 0.0f;
        const Vec3 closest = a + way * t;
        const bool level = zone.shape != ZoneShape::cylinder ||
                           (closest.z >= zone.centre.z && closest.z <= zone.centre.z + zone.height);
        const float away = zone.shape == ZoneShape::cylinder ? distance_2d(closest, zone.centre)
                                                             : distance(closest, zone.centre);
        if (level && away < zone.outer_radius)
            return true;
    }
    return false;
}

Escape find_escape(const NavSource& nav, TraceSource& traces, ExposureTracer& exposure, const DangerMap& danger,
                   const std::vector<CoverSpot>& spots, const Flood& travel, const Mover& mover, const Body& body,
                   const EscapeQuery& query, const EscapeWeights& weights, const More& more)
{
    Escape best;
    const double until = query.now + query.horizon;
    std::vector<const Zone*> active;
    double first = std::numeric_limits<double>::infinity();
    for (const Zone& zone : danger.zones())
    {
        if ((zone.team != 0 && zone.team == query.team) || zone.starts > until ||
            (zone.ends > 0 && zone.ends < query.now))
            continue;
        active.push_back(&zone);
        const double start = std::max(zone.starts, query.now);
        if (zone_share(zone, query.from, body, start) > 0 && start < first)
        {
            first = start;
            best.zone = zone.id;
        }
    }
    if (best.zone.empty() || mover.speed <= 0)
        return best;

    // What a person at a place still takes. A wall counts only against what a wall stops.
    const auto taken = [&](const Vec3& feet, double arrival) {
        float sum = 0;
        for (const Zone* const zone : active)
        {
            const double start = std::max(zone->starts, query.now);
            const double end = zone->ends > 0 ? std::min(until, zone->ends) : until;
            // Before the arrival the person is still inside or on the way out: that part counts at the start point.
            const bool late = start < arrival;
            const Vec3& at = late && !zone->lasting ? query.from : feet;
            float share = zone_share(*zone, at, body, start);
            if (share > 0 && zone->walls_stop_it)
            {
                Projectile blast;
                blast.inner_radius = zone->inner_radius + zone->error;
                blast.outer_radius = zone->outer_radius + zone->error + body.radius;
                share = std::min(share, burst_share(traces, zone->centre, at, body, blast));
            }
            float time = 1;
            if (zone->lasting)
            {
                time = static_cast<float>(std::max(end - std::max(start, arrival), 0.0));
                const float on_way = static_cast<float>(std::max(std::min(arrival, end) - start, 0.0));
                sum += zone_share(*zone, query.from, body, start) * zone->damage * on_way;
            }
            sum += share * zone->damage * time;
        }
        return sum;
    };
    const auto scale = [&](float damage) { return query.health > 0 ? damage / query.health : damage; };
    const float stay = taken(query.from, query.now);
    best.action = EscapeAction::brace;
    best.position = query.from;
    best.damage = stay;
    best.slack = static_cast<float>(first - query.now);
    const auto ground = [&](PolyKey polygon) { return query.ground ? std::max(query.ground(polygon), 0.0f) : 0.0f; };
    Place start;
    const bool on_ground = locate(nav, query.from, body.radius * 2, body.height, start);
    best.score = -weights.damage * scale(stay) - (on_ground ? ground(start.polygon) : 0.0f);

    struct Candidate
    {
        PolyKey polygon;
        Vec3 position;
        float seconds;
        bool wall;
        float bound;
    };
    std::vector<Candidate> candidates;
    const auto add = [&](PolyKey polygon, const Vec3& position, float seconds, bool wall) {
        candidates.push_back({polygon, position, seconds, wall, -weights.seconds * seconds - ground(polygon)});
    };
    for (const auto& [key, reached] : travel)
    {
        const NavPolygon* const polygon = nav.polygon(key);
        if (!polygon)
            continue;
        add(key, polygon->centre,
            query.reaction + reached.seconds + distance(reached.at, polygon->centre) / mover.speed, false);
        // The far rim of a big polygon can be safe while its middle is not.
        for (const Vec3& corner : polygon->outline)
            add(key, corner, query.reaction + reached.seconds + distance(reached.at, corner) / mover.speed, false);
    }
    for (const CoverSpot& spot : spots)
    {
        const auto reached = travel.find(spot.polygon);
        if (reached != travel.end())
            add(spot.polygon, spot.position,
                query.reaction + reached->second.seconds +
                    distance(reached->second.at, spot.position) / mover.speed,
                true);
    }
    std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
        if (a.bound != b.bound)
            return a.bound > b.bound;
        return a.polygon != b.polygon ? a.polygon < b.polygon
                                      : (a.position.x != b.position.x ? a.position.x < b.position.x
                                                                      : a.position.y < b.position.y);
    });
    for (const Candidate& candidate : candidates)
    {
        // The rest is further away than what is known is worth.
        if (candidate.bound <= best.score || !go_on(more))
            break;
        float room = kForever;
        for (const Vec3& other : query.taken)
            room = std::min(room, distance(other, candidate.position));
        if (room < body.radius * 2)
            continue;
        const float damage = taken(candidate.position, query.now + candidate.seconds);
        float score = candidate.bound - weights.damage * scale(damage);
        if (score <= best.score)
            continue;
        const Exposure seen =
            exposure.at(candidate.position, candidate.wall ? Stance::crouched : Stance::standing, query.threats);
        score -= weights.exposure * seen.hittable;
        if (room < body.radius * 4)
            score -= weights.spacing;
        if (score <= best.score)
            continue;
        best.action = candidate.wall ? EscapeAction::cover : EscapeAction::relocate;
        best.polygon = candidate.polygon;
        best.position = candidate.position;
        best.seconds = candidate.seconds;
        best.slack = static_cast<float>(first - query.now) - candidate.seconds;
        best.damage = damage;
        best.score = score;
    }
    // Running is no use when the burst comes first. A dodge covers its distance at once.
    if (best.action == EscapeAction::brace && query.dodge_distance > 0)
    {
        if (on_ground)
            for (int i = 0; i < 8 && go_on(more); ++i)
            {
                const Walk move =
                    walk(nav, start, query.from + from_yaw(static_cast<float>(i) * 45.0f) * query.dodge_distance);
                const float damage = taken(move.end.position, query.now);
                const float score = -weights.damage * scale(damage) - weights.seconds * query.reaction -
                                    ground(move.end.polygon);
                if (score <= best.score)
                    continue;
                best.action = EscapeAction::dodge;
                best.polygon = move.end.polygon;
                best.position = move.end.position;
                best.seconds = query.reaction;
                best.slack = static_cast<float>(first - query.now) - query.reaction;
                best.damage = damage;
                best.score = score;
            }
    }
    return best;
}
} // namespace npci::spatial
