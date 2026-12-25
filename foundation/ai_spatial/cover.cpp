#include "cover.hpp"

#include <limits>

namespace npci::spatial
{
namespace
{
constexpr float kForever = std::numeric_limits<float>::infinity();

// How far a wall goes on from an edge's end before it opens or turns, along the edge's own direction.
float wall_beyond(const NavSource& nav, const WallEdge& start, bool forward, const Vec3& along, float wanted,
                  const CoverSettings& settings)
{
    float total = 0;
    WallEdge at = start, next;
    while (total < wanted && next_wall(nav, at, forward, settings.corner_slack, next))
    {
        if (next.polygon == start.polygon && next.edge == start.edge)
            break;
        const NavPolygon* const polygon = nav.polygon(next.polygon);
        const NavEdge& edge = polygon->edges[next.edge];
        const Vec3 way = normalized(flat(edge.b - edge.a));
        if (dot(way, along) < std::cos(radians(settings.bend)))
            break;
        const float size = distance_2d(edge.a, edge.b);
        if (size <= 0)
            break;
        total += size;
        at = next;
    }
    return std::min(total, wanted);
}

std::uint64_t spot_id(PolyKey polygon, std::size_t edge, std::size_t sample, CoverKind kind)
{
    // Mixes the parts so that equal places give equal numbers and different ones practically never do.
    std::uint64_t value = polygon;
    for (const std::uint64_t part : {static_cast<std::uint64_t>(edge), static_cast<std::uint64_t>(sample),
                                     static_cast<std::uint64_t>(kind) + 1})
    {
        value ^= part + 0x9e3779b97f4a7c15ull + (value << 6) + (value >> 2);
        value *= 0xff51afd7ed558ccdull;
        value ^= value >> 33;
    }
    return value ? value : 1;
}
} // namespace

const char* name_of(CoverKind kind)
{
    switch (kind)
    {
    case CoverKind::low:
        return "low";
    case CoverKind::high:
        return "high";
    case CoverKind::corner_left:
        return "corner_left";
    case CoverKind::corner_right:
        return "corner_right";
    case CoverKind::window:
        return "window";
    case CoverKind::crest:
        return "crest";
    case CoverKind::concealment:
        return "concealment";
    }
    return "unknown";
}

const char* name_of(CoverState state)
{
    switch (state)
    {
    case CoverState::good:
        return "good";
    case CoverState::turned:
        return "turned";
    case CoverState::exposed:
        return "exposed";
    case CoverState::gone:
        return "gone";
    }
    return "unknown";
}

// Where the feet are after the step out around a corner. The clip always travels the whole step, so all of it needs
// room and ground, and only its end counts for the shot.
static bool step_out(const NavSource& nav, TraceSource& traces, const Vec3& foot, const Vec3& toward, const Vec3& way,
                     const Body& body, const CoverSettings& settings, Vec3& out)
{
    Place place;
    if (!locate(nav, foot + way * settings.step_out, body.radius, body.height, place))
        return false;
    const Vec3 feet = place.position;
    const Hit past = traces.line(raised(feet, body.muzzle), raised(feet, body.muzzle) + toward * settings.open_beyond,
                                 Ray::shot);
    if (past.hit || past.inside)
        return false;
    const Vec3 mins{-body.radius, -body.radius, body.step};
    const Vec3 maxs{body.radius, body.radius, body.height};
    const Hit room = traces.hull(foot, feet, mins, maxs, Ray::body);
    if (room.hit || room.inside)
        return false;
    out = feet;
    return true;
}

void derive_cover(const NavSource& nav, TraceSource& traces, const NavPolygon& polygon, const Body& body,
                  const CoverSettings& settings, std::vector<CoverSpot>& out)
{
    if (settings.pitch <= 0)
        return;
    const bool against_clock = signed_area(polygon.outline) > 0;
    for (std::size_t e = 0; e < polygon.edges.size(); ++e)
    {
        const NavEdge& edge = polygon.edges[e];
        const float size = distance_2d(edge.a, edge.b);
        if (edge.to != kNoPolygon || edge.traverse != kWalk || size <= 0)
            continue;
        const Vec3 along = normalized(flat(edge.b - edge.a));
        // Away from the polygon, toward what stopped the mesh.
        const Vec3 toward = left_of(along) * (against_clock ? -1.0f : 1.0f);
        const Vec3 left = left_of(toward);
        const float to_left = dot(along, left) > 0 ? 1.0f : -1.0f;
        const std::size_t count = static_cast<std::size_t>(size / settings.pitch) + 1;
        for (std::size_t i = 0; i < count; ++i)
        {
            // Samples sit in the middle of equal parts, so a short edge gets its middle and no 2 edges share one.
            const float at = (static_cast<float>(i) + 0.5f) * size / static_cast<float>(count);
            const Vec3 foot = lerp(edge.a, edge.b, at / size);
            const auto probe = [&](const Vec3& feet, float height, Ray kind) {
                return traces.line(raised(feet, height), raised(feet, height) + toward * settings.reach, kind);
            };
            const Hit low = probe(foot, body.crouched_eye, Ray::shot);
            if (low.inside)
                continue;

            CoverSpot spot;
            spot.polygon = polygon.key;
            spot.position = foot;
            spot.yaw = yaw_of(toward);
            spot.fire_from = foot;
            spot.entity = low.hit ? low.entity : kNoHandle;
            spot.distance = low.hit ? distance_2d(foot, low.position) : settings.reach;

            if (!low.hit)
            {
                const Hit look = probe(foot, body.crouched_eye, Ray::sight);
                if (look.hit)
                {
                    spot.kind = CoverKind::concealment;
                    spot.distance = distance_2d(foot, look.position);
                    spot.entity = look.entity;
                }
                else
                {
                    // Nothing in the way: either the ground falls off here or the mesh ends for another reason.
                    const Vec3 past = foot + toward * settings.reach;
                    const Hit down = traces.line(raised(past, body.crouched_eye),
                                                 raised(past, -settings.crest_drop), Ray::shot);
                    if (down.hit)
                        continue;
                    spot.kind = CoverKind::crest;
                }
            }
            else if (!probe(foot, body.muzzle, Ray::shot).hit)
            {
                spot.kind = CoverKind::low;
                // High parts close by on both sides make it a window.
                bool sides[2] = {false, false};
                for (int side = 0; side < 2; ++side)
                {
                    const float sign = side == 0 ? 1.0f : -1.0f;
                    for (float away = body.radius; away <= settings.window_half && !sides[side]; away += body.radius)
                    {
                        const Hit beside = probe(foot + left * (sign * away), body.muzzle, Ray::shot);
                        sides[side] = beside.hit || beside.inside;
                    }
                    if (!sides[side])
                        break;
                }
                if (sides[0] && sides[1])
                    spot.kind = CoverKind::window;
            }
            else
                spot.kind = CoverKind::high;

            // The arc a wall protects follows from how far it goes on to each side.
            const float wide = settings.reach * 8;
            const float start_side =
                at + (at < wide ? wall_beyond(nav, {polygon.key, e}, false, along, wide, settings) : 0.0f);
            const float end_side = (size - at) +
                                   (size - at < wide ? wall_beyond(nav, {polygon.key, e}, true, along, wide, settings)
                                                     : 0.0f);
            const float run_left = to_left > 0 ? end_side : start_side;
            const float run_right = to_left > 0 ? start_side : end_side;
            const float depth = std::max(spot.distance, 1.0f);
            // The body is as wide as its radius, so the last bit of the wall does not protect all of it.
            const auto arc = [&](float run) {
                return std::atan2(std::max(run - body.radius, 0.0f), depth) * 180.0f / kPi;
            };
            spot.arc_left = arc(run_left);
            spot.arc_right = arc(run_right);

            if (spot.kind == CoverKind::high)
            {
                // Around which end can this person fire? Only ends within 1 side step are worth rays.
                bool corner = false;
                for (int side = 0; side < 2; ++side)
                {
                    const float run = side == 0 ? run_left : run_right;
                    if (run > settings.step_out)
                        continue;
                    CoverSpot out_spot = spot;
                    if (!step_out(nav, traces, foot, toward, left * (side == 0 ? 1.0f : -1.0f), body, settings,
                                  out_spot.fire_from))
                        continue;
                    out_spot.kind = side == 0 ? CoverKind::corner_left : CoverKind::corner_right;
                    out_spot.id = spot_id(polygon.key, e, i, out_spot.kind);
                    out.push_back(out_spot);
                    corner = true;
                }
                if (corner)
                    continue;
            }
            spot.id = spot_id(polygon.key, e, i, spot.kind);
            out.push_back(spot);
        }
    }
}

bool cover_behind_object(const NavSource& nav, TraceSource& traces, const Vec3& near_point, const Threat& threat,
                         float search, const Body& body, const CoverSettings& settings, CoverSpot& out)
{
    const Vec3 eye = raised(threat.position, body.standing_eye);
    const Vec3 low = raised(near_point, body.crouched_eye);
    const Vec3 away = normalized(flat(near_point - threat.position));
    if (dot(away, away) <= 0)
        return false;
    const Hit front = traces.line(eye, low + away * search, Ray::shot);
    if (!front.hit || front.entity == kNoHandle || distance_2d(front.position, near_point) > search)
        return false;
    // Looking back finds the far side of the same object.
    const Vec3 behind{front.position.x + away.x * search, front.position.y + away.y * search, low.z};
    const Hit back = traces.line(behind, {front.position.x, front.position.y, low.z}, Ray::shot);
    if (!back.hit || back.inside || back.entity != front.entity)
        return false;
    Place place;
    const Vec3 feet = back.position + away * (body.radius + body.mesh_voxel);
    if (!locate(nav, {feet.x, feet.y, near_point.z}, body.radius, body.height, place))
        return false;
    if (traces.clear(eye, raised(place.position, body.crouched_eye), Ray::shot))
        return false;
    out = {};
    out.polygon = place.polygon;
    out.position = place.position;
    out.fire_from = place.position;
    out.yaw = yaw_of(away * -1.0f);
    out.entity = front.entity;
    out.distance = distance_2d(place.position, back.position);
    const Hit over =
        traces.line(raised(place.position, body.muzzle), raised(place.position, body.muzzle) - away * search,
                    Ray::shot);
    out.kind = over.hit ? CoverKind::high : CoverKind::low;
    // How wide the object is, felt out to each side.
    const Vec3 toward = away * -1.0f;
    for (int side = 0; side < 2; ++side)
    {
        const Vec3 way = left_of(toward) * (side == 0 ? 1.0f : -1.0f);
        float run = 0;
        for (float step = body.radius; step <= search; step += body.radius)
        {
            const Vec3 at = raised(place.position + way * step, body.crouched_eye);
            const Hit wall = traces.line(at, at + toward * settings.reach, Ray::shot);
            if (!wall.hit || wall.entity != front.entity)
                break;
            run = step;
        }
        const float arc =
            std::atan2(std::max(run - body.radius, 0.0f), std::max(out.distance, 1.0f)) * 180.0f / kPi;
        (side == 0 ? out.arc_left : out.arc_right) = arc;
        if (out.kind == CoverKind::high && run <= settings.step_out &&
            step_out(nav, traces, place.position, toward, way, body, settings, out.fire_from))
            out.kind = side == 0 ? CoverKind::corner_left : CoverKind::corner_right;
    }
    out.id = spot_id(place.polygon, static_cast<std::size_t>(front.entity), 0, out.kind);
    return true;
}

bool protected_from(const CoverSpot& spot, const Threat& threat)
{
    const Vec3 way = threat.position - spot.position;
    const float reach = length(flat(way));
    if (reach <= 0)
        return false;
    // An uncertain place is only covered when its whole width is.
    const float slack = std::atan2(threat.error_radius, reach) * 180.0f / kPi;
    const float turn = yaw_delta(yaw_of(way), spot.yaw);
    return turn >= 0 ? turn + slack <= spot.arc_left : -turn + slack <= spot.arc_right;
}

bool in_front(const CoverSpot& spot, const Threat& threat)
{
    const Vec3 way = flat(threat.position - spot.position);
    return length(way) > 0 && dot(way, from_yaw(spot.yaw)) > 0;
}

bool corner_serves(const CoverSpot& spot, const std::vector<Threat>& threats)
{
    if (spot.kind != CoverKind::corner_left && spot.kind != CoverKind::corner_right)
        return true;
    return threats.empty() ||
           std::any_of(threats.begin(), threats.end(), [&](const Threat& threat) { return in_front(spot, threat); });
}

CoverAnswer choose_cover(const std::vector<CoverSpot>& spots, const Flood& travel, const Mover& mover,
                         ExposureTracer& exposure, const Body& body, const CoverQuery& query,
                         const CoverWeights& weights, float switch_margin, std::size_t wanted, const More& more)
{
    struct Candidate
    {
        const CoverSpot* spot;
        float seconds;
        float known; // the part of the score that needs no ray
        float bound;
    };
    CoverAnswer answer;
    const float bold = static_cast<float>(std::clamp(query.aggression, 0.0, 1.0));
    // Boldness moves weight from staying hidden to having the shot. The sum stays the same.
    const float w_hidden = weights.hidden * (1.5f - bold);
    const float w_line = query.threats.empty() ? 0.0f : weights.line * (0.5f + bold);
    const bool banded = query.distance_low > 0 || query.distance_high > 0;
    const float w_prior = query.prior ? std::max(query.prior_weight, 0.0f) : 0.0f;
    const float total = w_hidden + w_line + weights.height + weights.travel + w_prior +
                        (query.has_goal ? weights.goal : 0.0f) + (query.taken.empty() ? 0.0f : weights.spacing) +
                        (banded ? weights.distance : 0.0f);
    if (total <= 0)
        return answer;
    float slowest = query.max_seconds;
    if (slowest <= 0)
        for (const auto& [key, reached] : travel)
            slowest = std::max(slowest, reached.seconds);

    std::vector<Candidate> candidates;
    for (const CoverSpot& spot : spots)
    {
        if (!query.kinds.empty() && std::find(query.kinds.begin(), query.kinds.end(), spot.kind) == query.kinds.end())
            continue;
        if (distance_2d(spot.position, query.centre) > query.radius || (query.must_fire && !spot.can_fire()))
            continue;
        // It would be left again at once.
        if (!corner_serves(spot, query.threats))
            continue;
        const auto reached = travel.find(spot.polygon);
        if (reached == travel.end() || mover.speed <= 0)
            continue;
        const float seconds = reached->second.seconds + distance(reached->second.at, spot.position) / mover.speed;
        if (query.max_seconds > 0 && seconds > query.max_seconds)
            continue;
        float room = kForever;
        for (const Vec3& taken : query.taken)
            room = std::min(room, distance(taken, spot.position));
        // 2 people do not fit into 1 place.
        if (room < body.radius * 2)
            continue;

        float known = weights.travel * (slowest > 0 ? 1 - std::min(seconds / slowest, 1.0f) : 1.0f);
        if (query.has_goal)
        {
            const float whole = distance(query.from, query.goal);
            const float left = distance(spot.position, query.goal);
            known += weights.goal * (whole > 0 ? std::clamp(1 - left / whole, 0.0f, 1.0f) : left <= body.radius);
        }
        if (!query.taken.empty())
            known += weights.spacing * (query.spacing > 0 ? std::min(room / query.spacing, 1.0f) : 1.0f);
        if (w_prior > 0)
            known += w_prior * std::clamp(query.prior(spot), 0.0f, 1.0f);
        float nearest = kForever, lowest = kForever;
        bool arc = true;
        for (const Threat& threat : query.threats)
        {
            nearest = std::min(nearest, distance(threat.position, spot.position));
            lowest = std::min(lowest, spot.position.z - threat.position.z);
            arc = arc && protected_from(spot, threat);
        }
        if (!query.threats.empty() && weights.height_full > 0 && lowest > body.step)
            known += weights.height * std::min(lowest / weights.height_full, 1.0f);
        if (banded && !query.threats.empty())
        {
            const float off = nearest < query.distance_low
                                  ? query.distance_low - nearest
                                  : (query.distance_high > 0 ? std::max(nearest - query.distance_high, 0.0f) : 0.0f);
            const float scale = std::max(query.distance_high, query.distance_low);
            known += weights.distance * std::max(1 - off / scale, 0.0f);
        }
        // The arc is a first answer. A wall further away can still hide what this one does not, but that is the
        // smaller part of the hope.
        const float hope = w_hidden * (arc ? 1.0f : 0.5f) + (spot.can_fire() ? w_line : 0.0f);
        const float loss = spot.kind == CoverKind::concealment ? weights.concealment : 0.0f;
        candidates.push_back({&spot, seconds, known - loss, (known - loss + hope) / total});
    }
    const float extra = switch_margin;
    const auto held = [&](const CoverSpot& spot) { return query.current != 0 && spot.id == query.current; };
    for (Candidate& candidate : candidates)
        if (held(*candidate.spot))
            candidate.bound += extra;
    std::stable_sort(candidates.begin(), candidates.end(),
                     [](const Candidate& a, const Candidate& b) { return a.bound > b.bound; });

    for (const Candidate& candidate : candidates)
    {
        // Nothing left can beat the last one wanted: the answer is exact without looking at the rest.
        if (wanted > 0 && answer.best.size() >= wanted && candidate.bound <= answer.best[wanted - 1].score)
            break;
        if (!go_on(more))
        {
            answer.open = true;
            answer.bound = candidate.bound;
            break;
        }
        ++answer.tested;
        const CoverSpot& spot = *candidate.spot;
        CoverChoice choice;
        choice.spot = spot;
        choice.seconds = candidate.seconds;
        choice.hidden = exposure.at(spot.position, spot.hidden_stance(), query.threats);
        if (spot.can_fire())
            for (const Threat& threat : query.threats)
                if (exposure.clear_line(raised(spot.fire_from, body.muzzle),
                                        raised(threat.position, body.crouched_eye), Ray::shot))
                {
                    choice.line = true;
                    choice.target = threat.who;
                    break;
                }
        if (query.must_fire && !query.threats.empty() && !choice.line)
            continue;
        bool arc = true;
        for (const Threat& threat : query.threats)
            arc = arc && protected_from(spot, threat);
        // Hidden now by a wall far away is worth less than hidden by the wall in front.
        const float worst = std::max(choice.hidden.hittable, choice.hidden.seen);
        float score = candidate.known + w_hidden * (1 - worst) * (arc ? 1.0f : 0.5f) + (choice.line ? w_line : 0.0f);
        score = score / total + (held(spot) ? extra : 0.0f);
        choice.score = score;
        const auto place = std::upper_bound(answer.best.begin(), answer.best.end(), score,
                                            [](float value, const CoverChoice& other) { return value > other.score; });
        answer.best.insert(place, std::move(choice));
        if (wanted > 0 && answer.best.size() > wanted)
            answer.best.resize(wanted);
    }
    for (CoverChoice& choice : answer.best)
    {
        const bool could_fire = choice.spot.can_fire();
        choice.firing =
            could_fire ? exposure.at(choice.spot.fire_from, Stance::standing, query.threats) : choice.hidden;
    }
    return answer;
}

CoverState CoverWatch::test(const CoverSpot& spot, const std::vector<Threat>& threats, ExposureTracer& exposure,
                            const Body& body, Handle& by)
{
    if (spot.id != spot_)
    {
        reset();
        spot_ = spot.id;
    }
    by = kNoHandle;
    for (const Threat& threat : threats)
    {
        const bool arc = protected_from(spot, threat);
        const auto known = tested_.find(threat.who);
        if (arc && known != tested_.end() && distance(known->second, threat.position) < body.radius)
            continue;
        // Outside the arc something else may still stand in between, so a ray decides, not the angle.
        const Exposure seen = exposure.to(spot.position, spot.hidden_stance(), threat);
        if (seen.hittable > 0 || seen.seen > 0)
        {
            tested_.erase(threat.who);
            by = threat.who;
            return arc ? CoverState::exposed : CoverState::turned;
        }
        tested_[threat.who] = threat.position;
    }
    if (!corner_serves(spot, threats))
    {
        by = threats.front().who;
        return CoverState::turned;
    }
    return CoverState::good;
}

void CoverWatch::reset()
{
    spot_ = 0;
    tested_.clear();
}
} // namespace npci::spatial
