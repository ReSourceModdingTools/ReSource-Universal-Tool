// Answers of rays, for a search on a thread that may not cast any itself. What it was not told yet it notes down and
// takes for a free line, so such a search is only good once missing() is empty. Engine-free.
#pragma once

#include <cmath>
#include <map>
#include <tuple>
#include <vector>

#include "sources.hpp"

namespace npci::spatial
{
class TraceCopy final : public TraceSource
{
  public:
    struct Line
    {
        Vec3 from, to;
        Ray kind = Ray::shot;
    };

    // Points closer than `grid` share an answer, as they do in an ExposureTracer. 0: only equal points do.
    explicit TraceCopy(float grid = 0) : grid_(grid)
    {
    }
    Hit line(const Vec3& from, const Vec3& to, Ray kind, Handle ignore = kNoHandle) override
    {
        static_cast<void>(ignore);
        Hit hit;
        hit.position = to;
        const auto [known, fresh] = answers_.try_emplace(key_of(from, to, kind), Answer{});
        if (fresh)
            missing_.push_back({from, to, kind});
        else if (known->second.known && !known->second.clear)
        {
            hit.hit = true;
            hit.fraction = 0;
            hit.position = from;
        }
        return hit;
    }
    // No search that works on a copy moves a body. Solid, so one that would do so finds nothing instead of a wrong way.
    Hit hull(const Vec3& from, const Vec3&, const Vec3&, const Vec3&, Ray, Handle = kNoHandle) override
    {
        Hit hit;
        hit.hit = true;
        hit.fraction = 0;
        hit.position = from;
        return hit;
    }
    // Lines to cast. Take one off the end once it is answered.
    std::vector<Line>& missing()
    {
        return missing_;
    }
    void answer(const Line& line, bool clear)
    {
        answers_[key_of(line.from, line.to, line.kind)] = {true, clear};
    }

  private:
    struct Answer
    {
        bool known = false, clear = false;
    };
    using Key = std::tuple<float, float, float, float, float, float, int>;
    Key key_of(const Vec3& from, const Vec3& to, Ray kind) const
    {
        const auto cell = [&](float value) { return grid_ > 0 ? std::floor(value / grid_) : value; };
        return {cell(from.x), cell(from.y), cell(from.z), cell(to.x), cell(to.y), cell(to.z), static_cast<int>(kind)};
    }

    float grid_ = 0;
    std::map<Key, Answer> answers_;
    std::vector<Line> missing_;
};
} // namespace npci::spatial
