#include "clip_places.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace npci::spatial
{
namespace
{
struct Pose
{
    Vec3 at;
    float yaw;
};

Vec3 placed(const Vec3& local, const Vec3& feet, const Vec3& ahead)
{
    return feet + ahead * local.x + left_of(ahead) * local.y + Vec3{0, 0, local.z};
}

// Every pose worth probing on 1 polygon.
std::vector<Pose> poses_on(const NavPolygon& polygon, const PlaceKind& kind)
{
    std::vector<Pose> result;
    if (kind.source == PlaceSource::ground)
    {
        for (float turn = 0; turn < 360; turn += kind.step)
            result.push_back({polygon.centre, turn});
        return result;
    }
    for (const NavEdge& edge : polygon.edges)
    {
        if (edge.to != kNoPolygon)
            continue;
        const Vec3 along = flat(edge.b - edge.a);
        const float wide = length(along);
        if (wide <= 0)
            continue;
        const Vec3 way = along * (1 / wide);
        if (kind.source == PlaceSource::wall_end)
        {
            result.push_back({edge.b - way * kind.off, yaw_of(way)});
            result.push_back({edge.a + way * kind.off, yaw_of(way * -1.0f)});
            continue;
        }
        Vec3 out = left_of(way);
        if (dot_2d(out, polygon.centre - edge.a) > 0)
            out = out * -1.0f;
        // Evenly over the edge, a short one has its middle.
        const int count = std::max(1, static_cast<int>(wide / kind.step));
        for (int i = 0; i < count; ++i)
        {
            const float share = (static_cast<float>(i) + 0.5f) / static_cast<float>(count);
            result.push_back({edge.a + (edge.b - edge.a) * share - out * kind.off, yaw_of(out)});
        }
    }
    return result;
}
} // namespace

bool fits(TraceSource& rays, const PlaceKind& kind, const Vec3& feet, float yaw)
{
    const Vec3 ahead = from_yaw(yaw);
    for (const Probe& probe : kind.probes)
    {
        const Vec3 from = placed(probe.from, feet, ahead), to = placed(probe.to, feet, ahead);
        const Vec3 half{probe.size, probe.size, probe.size};
        const Hit hit =
            probe.size > 0 ? rays.hull(from, to, half * -1.0f, half, Ray::body) : rays.line(from, to, Ray::body);
        if (!probe.hits)
        {
            if (hit.hit || hit.inside)
                return false;
            continue;
        }
        const float away = hit.fraction * distance(from, to);
        if (!hit.hit || hit.inside || away < probe.least || (probe.most > 0 && away > probe.most))
            return false;
    }
    return true;
}

std::vector<ClipPlace> find_clip_places(const NavSource& nav, TraceSource& rays, const Flood& travel,
                                        const Body& body, const PlaceKind& kind, const ClipQuery& query,
                                        std::size_t wanted, const More& more, bool& open)
{
    std::vector<std::pair<float, PolyKey>> order;
    for (const auto& [key, reached] : travel)
        if (const NavPolygon* const polygon = nav.polygon(key);
            polygon && distance_2d(polygon->centre, query.around) <= query.within + polygon->radius)
            order.push_back({reached.seconds, key});
    std::sort(order.begin(), order.end());

    std::vector<ClipPlace> result;
    const auto free = [&](const Vec3& at) {
        const auto apart = [&](const Vec3& other) { return distance(at, other) >= kind.spacing; };
        return distance(at, query.around) <= query.within &&
               std::all_of(query.taken.begin(), query.taken.end(), apart) &&
               std::all_of(result.begin(), result.end(),
                           [&](const ClipPlace& other) { return apart(other.position); });
    };
    for (const auto& [seconds, key] : order)
    {
        const NavPolygon& polygon = *nav.polygon(key);
        std::vector<Pose> poses;
        if (kind.source != PlaceSource::opening)
            poses = poses_on(polygon, kind);
        else
            for (const Threshold& opening : query.openings)
                if (opening.polygon == key)
                    for (const float side : {1.0f, -1.0f})
                        poses.push_back({opening.centre - opening.through * (side * kind.off),
                                         yaw_of(opening.through * side)});
        for (const Pose& pose : poses)
        {
            if (result.size() >= wanted)
                return result;
            if (!go_on(more))
            {
                open = true;
                return result;
            }
            Place stand;
            // Stepping back from an edge can lead off the ground or to a part nobody reaches.
            if (!locate(nav, pose.at, body.radius, body.step, stand) || travel.count(stand.polygon) == 0 ||
                !free(stand.position))
                continue;
            const float yaw = yaw_of(from_yaw(pose.yaw + kind.yaw));
            if (fits(rays, kind, stand.position, yaw))
                result.push_back({stand.polygon, stand.position, yaw, seconds});
        }
    }
    return result;
}
} // namespace npci::spatial
