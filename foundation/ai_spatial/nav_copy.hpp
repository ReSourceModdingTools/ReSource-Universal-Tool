// A copy of a navigation mesh that no longer needs the game, so a way can be searched on another thread while the game
// goes on. Engine-free.
#pragma once

#include <cstdint>
#include <limits>
#include <unordered_map>
#include <utility>
#include <vector>

#include "navigation.hpp"

namespace npci::spatial
{
class NavCopy final : public NavSource
{
  public:
    explicit NavCopy(const NavSource& from) : NavCopy(from, {}, std::numeric_limits<float>::infinity())
    {
    }
    // Only the ground around a point: a copy costs time where it is made.
    NavCopy(const NavSource& from, const Vec3& centre, float radius) : revision_(from.revision())
    {
        std::vector<PolyKey> keys;
        from.around(centre, radius, keys);
        polygons_.reserve(keys.size());
        for (const PolyKey key : keys)
            if (const NavPolygon* const polygon = from.polygon(key))
                polygons_.emplace(key, *polygon);
    }
    // Empty, to be filled with add() a few polygons at a time.
    explicit NavCopy(std::uint64_t revision) : revision_(revision)
    {
    }
    void add(const NavPolygon& polygon)
    {
        polygons_.insert_or_assign(polygon.key, polygon);
    }
    const NavPolygon* polygon(PolyKey key) const override
    {
        const auto found = polygons_.find(key);
        return found == polygons_.end() ? nullptr : &found->second;
    }
    void around(const Vec3& centre, float radius, std::vector<PolyKey>& out) const override
    {
        for (const auto& [key, polygon] : polygons_)
            if (distance_2d(polygon.centre, centre) <= radius + polygon.radius)
                out.push_back(key);
    }
    std::uint64_t revision() const override
    {
        return revision_;
    }

  private:
    std::unordered_map<PolyKey, NavPolygon> polygons_;
    std::uint64_t revision_;
};
} // namespace npci::spatial
