// Ziplines as links of the ground: where a person on foot gets on and off, and a mesh that has those links besides its
// own. Engine-free.
#pragma once

#include <algorithm>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "navigation.hpp"

namespace npci::spatial
{
struct Line
{
    Handle id = kNoHandle;
    std::vector<Vec3> points; // the rope from its start to its end, 2 at least
    bool forward = true, backward = true; // the ways it can be ridden
    float speed_scale = 1;
};

struct LineSettings
{
    float speed = 0;        // units per second along the rope
    float link_seconds = 0; // getting on and off
    float reach = 0;        // from the head of a standing person to the rope, to get on
    float drop = 0;         // how far above the ground he may let go
    float step = 0;         // along the rope between 2 places that are looked at
};

using LineLink = std::pair<PolyKey, NavEdge>; // from where, and the link

// The links 1 line gives, 0 to 2. Of the places where the rope can be reached the one nearest to its start is taken,
// and to let go the one nearest to its end.
inline std::vector<LineLink> links_of(const Line& line, const NavSource& nav, TraceSource& rays, const Body& body,
                                      const LineSettings& settings)
{
    std::vector<LineLink> result;
    const float speed = settings.speed * line.speed_scale;
    if (line.points.size() < 2 || !(speed > 0) || !(settings.step > 0))
        return result;
    std::vector<float> along{0};
    for (std::size_t i = 1; i < line.points.size(); ++i)
        along.push_back(along.back() + distance(line.points[i - 1], line.points[i]));
    const float whole = along.back();
    if (!(whole > 0))
        return result;
    const auto rope = [&](float at) {
        std::size_t i = 1;
        while (i + 1 < along.size() && along[i] < at)
            ++i;
        const float size = along[i] - along[i - 1];
        const float part = size > 0 ? std::clamp((at - along[i - 1]) / size, 0.0f, 1.0f) : 0.0f;
        return lerp(line.points[i - 1], line.points[i], part);
    };
    struct Stand
    {
        Place place;
        float at; // along the rope
    };
    const Vec3 head{0, 0, body.height};
    // `back`: looked for from the end of the rope on.
    const auto stand = [&](bool back, bool letting_go) -> std::optional<Stand> {
        for (float gone = 0; gone < whole + settings.step; gone += settings.step)
        {
            const float at = back ? std::max(whole - gone, 0.0f) : std::min(gone, whole);
            const Vec3 hold = rope(at);
            Place place;
            const float height = letting_go ? std::max(settings.drop, settings.reach) : settings.reach;
            if (!locate(nav, hold, settings.reach, height + body.height, place) || place.position.z > hold.z)
                continue;
            const Vec3 top = place.position + head;
            const bool near_enough = letting_go ? hold.z - place.position.z <= height + body.height
                                                : distance(top, hold) <= settings.reach;
            // A wall or a floor between him and the rope.
            if (near_enough && !rays.line(top, hold, Ray::ground).hit)
                return Stand{place, at};
        }
        return std::nullopt;
    };
    const auto add = [&](bool back) {
        const std::optional<Stand> on = stand(back, false), off = stand(!back, true);
        if (!on || !off || on->place.polygon == off->place.polygon || (back ? off->at >= on->at : off->at <= on->at))
            return;
        const auto ride = std::make_shared<Ride>();
        ride->line = line.id;
        ride->on = on->place.position;
        ride->off = off->place.position;
        ride->seconds = settings.link_seconds + std::abs(off->at - on->at) / speed;
        // Where his feet are on the way.
        for (const float part : {0.0f, 0.5f, 1.0f})
            ride->way.push_back(rope(on->at + (off->at - on->at) * part) - head);
        NavEdge edge;
        edge.to = off->place.polygon;
        edge.a = edge.b = ride->on;
        edge.traverse = kRide;
        edge.ride = ride;
        result.emplace_back(on->place.polygon, std::move(edge));
    };
    if (line.forward)
        add(false);
    if (line.backward)
        add(true);
    return result;
}

// Another mesh with links added to it.
class LinkedNav final : public NavSource
{
  public:
    explicit LinkedNav(const NavSource& ground) : ground_(ground)
    {
    }
    void set_links(std::vector<LineLink> links)
    {
        links_.clear();
        built_.clear();
        fastest_ = 0;
        for (LineLink& link : links)
        {
            const Ride& ride = *link.second.ride;
            if (ride.seconds > 0)
                fastest_ = std::max(fastest_, distance(ride.on, ride.off) / ride.seconds);
            links_[link.first].push_back(std::move(link.second));
        }
        ++own_;
    }
    const std::map<PolyKey, std::vector<NavEdge>>& links() const
    {
        return links_;
    }
    // The most ground any ride makes good in a second.
    float fastest() const
    {
        return fastest_;
    }
    const NavPolygon* polygon(PolyKey key) const override
    {
        const NavPolygon* const plain = ground_.polygon(key);
        const auto more = plain ? links_.find(key) : links_.end();
        if (more == links_.end())
            return plain;
        if (const std::uint64_t now = ground_.revision(); now != built_from_)
        {
            built_.clear();
            built_from_ = now;
        }
        const auto [known, fresh] = built_.try_emplace(key);
        if (fresh)
        {
            known->second = *plain;
            known->second.edges.insert(known->second.edges.end(), more->second.begin(), more->second.end());
        }
        return &known->second;
    }
    void around(const Vec3& centre, float radius, std::vector<PolyKey>& out) const override
    {
        ground_.around(centre, radius, out);
    }
    std::uint64_t revision() const override
    {
        return ground_.revision() + own_;
    }
    // Of the mesh without the links.
    std::uint64_t ground_revision() const
    {
        return ground_.revision();
    }

  private:
    const NavSource& ground_;
    std::map<PolyKey, std::vector<NavEdge>> links_;
    mutable std::map<PolyKey, NavPolygon> built_;
    mutable std::uint64_t built_from_ = 0;
    std::uint64_t own_ = 0;
    float fastest_ = 0;
};
} // namespace npci::spatial
