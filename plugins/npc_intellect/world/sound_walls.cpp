#include "sound_walls.hpp"

#include <algorithm>

namespace npci
{
namespace
{
struct Face
{
    float at = 0; // units from where the line begins
    int surface = -1;
};

// Every surface the line meets from its front.
std::vector<Face> faces(spatial::TraceSource& traces, const Vec3& from, const Vec3& to)
{
    std::vector<Face> out;
    const float whole = distance(from, to);
    const Vec3 way = normalized(to - from);
    constexpr float kPast = 1; // behind a surface, so that the next line does not meet it again
    for (float begun = 0; begun < whole;)
    {
        const spatial::Hit hit = traces.line(from + way * begun, to, spatial::Ray::shot);
        const float at = distance(from, hit.position);
        // Begun inside something solid without a surface further on: the line ends in there or in the open.
        if (!hit.hit || (hit.inside && at <= begun))
            break;
        if (dot(hit.normal, way) <= 0)
            out.push_back({at, hit.surface});
        begun = std::max(at, begun) + kPast;
    }
    return out;
}
} // namespace

std::vector<Wall> walls_between(spatial::TraceSource& traces, const Vec3& from, const Vec3& to)
{
    std::vector<Wall> out;
    const float whole = distance(from, to);
    const std::vector<Face> there = faces(traces, from, to);
    if (there.empty())
        return out;
    std::vector<float> ends;
    for (const Face& face : faces(traces, to, from))
        ends.push_back(whole - face.at);
    std::sort(ends.begin(), ends.end());
    float begin = 0, end = -1;
    for (std::size_t i = 0; i < there.size(); ++i)
    {
        const Face& face = there[i];
        constexpr float kSame = 0.5f; // a sheet has both faces in 1 place, but for rounding
        const auto leaves = std::lower_bound(ends.begin(), ends.end(), face.at - kSame);
        const float until = leaves != ends.end() ? std::max(*leaves, face.at) : face.at;
        if (!out.empty() && face.at <= end)
        {
            // The end found belongs to the one begun first, this one ends at the next, unless that is behind a gap.
            const auto next = std::upper_bound(ends.begin(), ends.end(), end + kSame);
            if (until > end)
                end = until;
            else if (next != ends.end() && (i + 1 == there.size() || there[i + 1].at <= end || *next < there[i + 1].at))
                end = *next;
            out.back().thickness = end - begin;
            continue;
        }
        begin = face.at;
        end = until;
        out.push_back({end - begin, traces.surface_name(face.surface)});
    }
    return out;
}
} // namespace npci
