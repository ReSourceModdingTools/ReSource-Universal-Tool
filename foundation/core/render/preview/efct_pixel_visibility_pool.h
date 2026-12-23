// Bounded local query lifecycle. Frame, submit and completion are distinct events.
// Reference: S3 pixel visibility pool.
// Unreferenced research API; it does not reproduce the engine job scheduler.
#pragma once
#include <array>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <stdexcept>
#include <vector>
namespace EfctPixelVisibilityPool
{
inline void Need(bool value, const char *text)
{
    if (!value)
        throw std::runtime_error(text);
}
struct Handle
{
    uint32_t value = 0;
};
struct Parameters
{
    float radius = 1, aspect = 1, fadeSeconds = 1;
    bool pixelUnits = false, alternateProjection = false, direct = false;
};
inline void Validate(const Parameters &p)
{
    Need(std::isfinite(p.radius) && p.radius >= 0 && std::isfinite(p.aspect) && p.aspect > 0 &&
             std::isfinite(p.fadeSeconds) && p.fadeSeconds > 0 && std::isfinite(1.f / p.fadeSeconds),
         "Invalid bounded visibility query parameters");
}
struct Prepared
{
    uint16_t query = 0, view = 0, generation = 0;
    uint64_t identity = 0, epoch = 0;
    std::array<float, 3> point{};
    Parameters parameters;
};
struct Completion
{
    uint64_t identity = 0, epoch = 0;
};
class Pool
{
    struct Query
    {
        bool live = false;
        uint16_t generation = 0;
        Parameters parameters;
        std::vector<uint16_t> views;
    };
    struct View
    {
        bool live = false, requested = false, retained = false;
        uint16_t owner = 0, key = 0;
        uint32_t pending = 0;
        float cached = 0;
        std::array<float, 3> point{};
        uint64_t prepared = 0;
    };
    struct Pending
    {
        uint16_t query, view, generation;
        float clipped;
    };
    std::vector<Query> queries_;
    std::vector<View> views_;
    std::vector<uint16_t> freeQueries_, freeViews_, active_;
    std::map<uint64_t, Pending> pending_;
    uint64_t serial_ = 0, epoch_ = 1;
    static uint16_t Key(uint16_t key) { return key & uint16_t(~0x100u); }
    uint64_t Next()
    {
        Need(serial_ != UINT64_MAX, "Visibility event identity exhausted");
        return ++serial_;
    }
    bool Valid(Handle h) const
    {
        if (!h.value)
            return false;
        const uint32_t index = (h.value - 1u) & 0xffffu;
        return index < queries_.size() && queries_[index].live && queries_[index].generation == uint16_t(h.value >> 16);
    }
    View &PreparedView(const Prepared &p)
    {
        Need(p.epoch == epoch_ && p.query < queries_.size() && p.view < views_.size(),
             "Invalid prepared visibility event");
        auto &q = queries_[p.query];
        auto &v = views_[p.view];
        Need(q.live && q.generation == p.generation && v.live && v.owner == p.query && v.prepared == p.identity &&
                 p.identity != 0,
             "Stale or duplicate prepared visibility event");
        return v;
    }
    void ReleaseView(uint16_t index)
    {
        auto &v = views_[index];
        Need(v.pending == 0, "Cannot release a pending visibility view");
        auto &list = queries_[v.owner].views;
        list.erase(std::find(list.begin(), list.end(), index));
        v = View{};
        freeViews_.push_back(index);
    }
    void ReleaseQuery(uint16_t index)
    {
        auto &q = queries_[index];
        Need(q.views.empty(), "Visibility query still owns views");
        active_.erase(std::find(active_.begin(), active_.end(), index));
        q.live = false;
        q.generation = uint16_t(q.generation + 1u);
        freeQueries_.push_back(index);
    }

  public:
    explicit Pool(uint16_t queries = 64, uint16_t views = 256) : queries_(queries), views_(views)
    {
        Need(queries > 0 && queries <= 1024 && views > 0 && views <= 1024,
             "Visibility pool exceeds complete per-frame native query budget");
        for (unsigned i = queries; i > 0; --i)
            freeQueries_.push_back(uint16_t(i - 1));
        for (unsigned i = views; i > 0; --i)
            freeViews_.push_back(uint16_t(i - 1));
    }
    // Native handle freezes descriptor metadata on allocation; only point changes.
    float Request(Handle &h, uint16_t key, const std::array<float, 3> &point, const Parameters &p)
    {
        Validate(p);
        for (float x : point)
            Need(std::isfinite(x), "Nonfinite visibility query point");
        if (!Valid(h))
        {
            Need(!freeQueries_.empty() && !freeViews_.empty(), "Bounded visibility query pool exhausted");
            const auto index = freeQueries_.back();
            freeQueries_.pop_back();
            auto &q = queries_[index];
            q.live = true;
            q.parameters = p;
            active_.insert(active_.begin(), index);
            h.value = (uint32_t(q.generation) << 16) | (uint32_t(index) + 1u);
        }
        const auto index = uint16_t((h.value - 1u) & 0xffffu);
        auto &q = queries_[index];
        View *selected = nullptr;
        for (auto vi : q.views)
            if (views_[vi].key == Key(key))
            {
                selected = &views_[vi];
                break;
            }
        if (!selected)
        {
            Need(!freeViews_.empty(), "Bounded visibility view pool exhausted");
            const auto vi = freeViews_.back();
            freeViews_.pop_back();
            auto &v = views_[vi];
            v = View{};
            v.live = true;
            v.owner = index;
            v.key = Key(key);
            q.views.insert(q.views.begin(), vi);
            selected = &v;
        }
        selected->point = point;
        selected->requested = true;
        return selected->cached;
    }
    // Invoke exactly at the selected local frame boundary, independently of draws.
    // Native cleanup retains a used view for one sweep and retains pending work.
    void BeginFrame()
    {
        const auto active = active_;
        for (auto qi : active)
        {
            const auto list = queries_[qi].views;
            for (auto i : list)
            {
                auto &v = views_[i];
                if (!v.retained && v.pending == 0)
                    ReleaseView(i);
                else
                    v.retained = false;
            }
            if (queries_[qi].views.empty())
                ReleaseQuery(qi);
        }
    }
    std::vector<Prepared> Collect(uint16_t key)
    {
        std::vector<Prepared> out;
        for (auto qi : active_)
            for (auto i : queries_[qi].views)
            {
                auto &v = views_[i];
                if (v.key != Key(key) || !v.requested)
                    continue;
                Need(v.prepared == 0, "Visibility projection event was not resolved");
                v.retained = true;
                v.requested = false;
                v.prepared = Next();
                auto &q = queries_[v.owner];
                out.push_back({v.owner, i, q.generation, v.prepared, epoch_, v.point, q.parameters});
            }
        return out;
    }
    // A rejected projection writes zero immediately without a pending GPU callback.
    void RejectProjection(const Prepared &p)
    {
        auto &v = PreparedView(p);
        v.cached = 0;
        v.prepared = 0;
    }
    Completion Submit(const Prepared &p, float clippedArea)
    {
        Need(std::isfinite(clippedArea) && clippedArea > 0 && clippedArea <= 1, "Invalid clipped visibility area");
        auto &v = PreparedView(p);
        Need(pending_.size() < 4096 && v.pending < 4096, "Visibility completion budget exceeded");
        pending_.emplace(p.identity, Pending{p.query, p.view, p.generation, clippedArea});
        ++v.pending;
        v.prepared = 0;
        return {p.identity, p.epoch};
    }
    // Caller delivers actual GPU completion in observed order; no frame delay guess.
    bool Complete(Completion token, float gpuFraction, float frameSeconds)
    {
        if (token.epoch != epoch_)
            return false;
        auto found = pending_.find(token.identity);
        if (found == pending_.end())
            return false;
        Need(std::isfinite(gpuFraction) && gpuFraction >= 0 && gpuFraction <= 2 && std::isfinite(frameSeconds) &&
                 frameSeconds >= 0,
             "Invalid visibility readback input");
        const auto item = found->second;
        auto &q = queries_[item.query];
        auto &v = views_[item.view];
        Need(q.live && q.generation == item.generation && v.live && v.owner == item.query && v.pending > 0,
             "Visibility completion ownership changed");
        float value = gpuFraction * item.clipped;
        if (!q.parameters.direct)
        {
            if (value < .95f)
            {
                if (value < 0)
                    value = 0;
            }
            else
                value = 1;
            const float limit = frameSeconds * (1.f / q.parameters.fadeSeconds);
            Need(std::isfinite(limit), "Visibility fade delta overflows");
            const float difference = value - v.cached;
            if (difference <= limit)
            {
                if (difference < -limit)
                    value = v.cached - limit;
            }
            else
                value = v.cached + limit;
        }
        --v.pending;
        v.cached = value;
        pending_.erase(found);
        return true;
    }
    // Scope/device invalidation cancels callbacks before recycling storage.
    void Invalidate()
    {
        Need(epoch_ != UINT64_MAX, "Visibility epoch exhausted");
        ++epoch_;
        pending_.clear();
        for (auto &v : views_)
            v.pending = 0;
        const auto active = active_;
        for (auto qi : active)
        {
            const auto list = queries_[qi].views;
            for (auto vi : list)
                ReleaseView(vi);
            ReleaseQuery(qi);
        }
    }
    size_t PendingCount() const { return pending_.size(); }
};
}
