#include "opponent_watch.hpp"

#include <algorithm>
#include <cmath>

namespace npci
{
using namespace spatial;

namespace
{
Threat threat_of(Handle viewer, const Vec3& at)
{
    Threat out;
    out.who = viewer;
    out.position = at;
    out.certainty = 1;
    return out;
}

bool at_spot(const CoverSpot& spot, const Vec3& where, float reach, const Body& body)
{
    return distance_2d(spot.position, where) <= reach && std::abs(spot.position.z - where.z) <= body.height;
}

// The nearest spot that hides from the viewer. What stops no bullet is no cover he can be expected behind.
const CoverSpot* spot_near(const std::vector<CoverSpot>& spots, const Vec3& where, const Threat& viewer, float reach,
                           const Body& body)
{
    const CoverSpot* best = nullptr;
    for (const CoverSpot& spot : spots)
        if (spot.kind != CoverKind::concealment && at_spot(spot, where, reach, body) && protected_from(spot, viewer) &&
            (!best || distance_2d(spot.position, where) < distance_2d(best->position, where)))
            best = &spot;
    return best;
}
} // namespace

const char* name_of(PeekSide side)
{
    switch (side)
    {
    case PeekSide::left:
        return "left";
    case PeekSide::right:
        return "right";
    case PeekSide::none:
        break;
    }
    return "none";
}

float reach_of_use(const CoverSettings& cover, const Body& body)
{
    return cover.step_out + body.radius;
}

std::vector<CoverNews> OpponentWatch::note(const OpponentSettings& settings, const CoverSettings& cover,
                                           const Body& body, Handle viewer, const Vec3& viewer_at,
                                           const Contact& contact, const std::vector<CoverSpot>& spots, double now)
{
    std::vector<CoverNews> news;
    if (contact.last_seen < 0)
        return news;
    const Pair pair{viewer, contact.who};
    const Threat threat = threat_of(viewer, viewer_at);
    const float reach = reach_of_use(cover, body);
    auto found = uses_.find(pair);
    const bool fresh = found == uses_.end() || contact.last_seen > found->second.seen;

    if (found != uses_.end() && fresh && !at_spot(found->second.spot, contact.position, reach, body))
    {
        // Seen elsewhere.
        if (found->second.held)
            news.push_back({CoverChange::left, found->second, true});
        uses_.erase(found);
        found = uses_.end();
    }
    if (found == uses_.end())
    {
        const CoverSpot* const spot = spot_near(spots, contact.position, threat, reach, body);
        // Somebody who went out of sight long ago can be anywhere.
        if (!spot || now - contact.last_seen > settings.forget_seconds)
            return news;
        CoverUse use;
        use.spot = *spot;
        use.since = use.seen = contact.last_seen;
        use.speed = length(contact.velocity);
        found = uses_.emplace(pair, use).first;
    }

    CoverUse& use = found->second;
    const auto hold = [&](bool seen) {
        if (use.held)
            return;
        use.held = true;
        news.push_back({CoverChange::held, use, seen});
    };
    if (fresh)
    {
        use.seen = contact.last_seen;
        use.speed = length(contact.velocity);
        const bool came_out = use.hidden;
        use.hidden = false;
        if (came_out)
        {
            // Whoever was hidden and shows up at the same spot was there all the time.
            hold(true);
            // A soldier who walked around the wall sees him without any peek.
            const float side = dot_2d(contact.position - use.spot.position, left_of(from_yaw(use.spot.yaw)));
            // Straight up over the wall is no side, and an uncertain place does not tell one.
            if (std::abs(side) > body.radius + contact.error_radius && protected_from(use.spot, threat))
            {
                use.peek = side > 0 ? PeekSide::left : PeekSide::right;
                news.push_back({CoverChange::peeked, use, true});
            }
        }
        else if (use.speed > settings.steady_speed)
            use.since = use.seen;
        else if (use.seen - use.since >= settings.stay_seconds)
            hold(true);
    }
    else if (!use.hidden && now - use.seen >= settings.hidden_seconds)
    {
        use.hidden = true;
        // A runner may be past the wall by now. He counts when he shows up here again.
        if (use.speed <= settings.steady_speed)
            hold(false);
    }

    const bool uncovered = !protected_from(use.spot, threat);
    if (uncovered && !use.uncovered && use.held)
    {
        use.uncovered = true;
        news.push_back({CoverChange::uncovered, use, fresh});
    }
    else if (!uncovered)
        use.uncovered = false;
    return news;
}

void OpponentWatch::prune(const OpponentSettings& settings, double now)
{
    std::erase_if(uses_, [&](const auto& entry) {
        return now < entry.second.seen || now - entry.second.seen > settings.forget_seconds;
    });
}

void OpponentWatch::forget(Handle who)
{
    std::erase_if(uses_, [&](const auto& entry) { return entry.first.first == who || entry.first.second == who; });
}

void OpponentWatch::clear()
{
    uses_.clear();
}

const std::map<OpponentWatch::Pair, CoverUse>& OpponentWatch::uses() const
{
    return uses_;
}

void OpponentWatch::set(const Pair& pair, const CoverUse& use)
{
    uses_[pair] = use;
}

void OpponentWatch::drop_viewer(Handle viewer)
{
    std::erase_if(uses_, [&](const auto& entry) { return entry.first.first == viewer; });
}
} // namespace npci
