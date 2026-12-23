#pragma once
// Original bounded move-only render-history cache. No document snapshots,
// selection state, GPU resources, or geometry reconstruction are required here.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <iterator>
#include <optional>
#include <type_traits>
#include <utility>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace rsr::map
{
inline std::size_t scene_geometry_history_default_budget() noexcept
{
    constexpr std::size_t fallback = 64u * 1024u * 1024u;
#ifdef _WIN32
    MEMORYSTATUSEX memory{};
    memory.dwLength = sizeof(memory);
    if (GlobalMemoryStatusEx(&memory))
        return static_cast<std::size_t>(std::min<std::uint64_t>(memory.ullAvailPhys / 8, 1024ull * 1024ull * 1024ull));
#endif
    return fallback;
}

// Keep one cache per Editor: document_state_id is unique within that Editor,
// not across independent documents/editors. Cache only completed geometry.
template <class Snapshot> class SceneGeometryHistory
{
    static_assert(std::is_nothrow_move_constructible_v<Snapshot>, "Geometry restoration must move without throwing");

  public:
    struct Key
    {
        std::uint64_t state_id{}, render_settings{}, asset_geometry_revision{};
        bool operator==(const Key &) const = default;
    };
    struct Stats
    {
        std::size_t bytes{}, entries{}, budget{};
        std::uint64_t hits{}, misses{}, evictions{};
    };
    explicit SceneGeometryHistory(std::size_t budget = scene_geometry_history_default_budget(),
                                  std::size_t max_entries = 32)
        : budget_(budget), max_entries_(std::min<std::size_t>(max_entries, 256))
    {
    }
    SceneGeometryHistory(const SceneGeometryHistory &) = delete;
    SceneGeometryHistory &operator=(const SceneGeometryHistory &) = delete;

    // Caller supplies sizeof(Snapshot) plus retained allocation capacities
    // (including nested vectors/strings), not just live lengths. Rejected
    // snapshots are not moved. Include entry/list-node overhead conservatively.
    bool store(Key key, Snapshot &&snapshot, std::size_t retained_bytes)
    {
        retained_bytes = std::max(retained_bytes, sizeof(Snapshot));
        constexpr auto overhead = sizeof(Entry) - sizeof(Snapshot) + 2 * sizeof(void *);
        if (overhead > budget_ || retained_bytes > budget_ - overhead)
            return false;
        retained_bytes += overhead;
        if (!max_entries_ || retained_bytes > budget_)
            return false;
        for (auto it = entries_.begin(); it != entries_.end(); ++it)
            if (it->key == key)
            {
                erase(it);
                break;
            }
        while (!entries_.empty() && (entries_.size() >= max_entries_ || bytes_ > budget_ - retained_bytes))
        {
            erase(std::prev(entries_.end()));
            ++evictions_;
        }
        entries_.emplace_front(key, std::move(snapshot), retained_bytes);
        bytes_ += retained_bytes;
        return true;
    }
    // Transfer ownership back to the renderer. The restored snapshot is removed
    // from the cache, so selection overlays may change without copying geometry.
    std::optional<Snapshot> take(Key key)
    {
        for (auto it = entries_.begin(); it != entries_.end(); ++it)
            if (it->key == key)
            {
                std::optional<Snapshot> result(std::in_place, std::move(it->snapshot));
                erase(it);
                ++hits_;
                return result;
            }
        ++misses_;
        return std::nullopt;
    }
    void clear() noexcept
    {
        while (!entries_.empty())
            erase(entries_.begin());
        bytes_ = 0;
    }
    // Evicted/cleared snapshots are handed to `sink` (e.g. to release them off the UI thread) instead of destroyed
    // here.
    void set_discard(std::function<void(Snapshot &&)> sink) { discard_ = std::move(sink); }
    void set_budget(std::size_t bytes)
    {
        budget_ = bytes;
        while (!entries_.empty() && bytes_ > budget_)
        {
            erase(std::prev(entries_.end()));
            ++evictions_;
        }
    }
    Stats stats() const noexcept { return {bytes_, entries_.size(), budget_, hits_, misses_, evictions_}; }

  private:
    struct Entry
    {
        Key key;
        Snapshot snapshot;
        std::size_t bytes;
        Entry(Key k, Snapshot &&value, std::size_t n) : key(k), snapshot(std::move(value)), bytes(n) {}
    };
    std::list<Entry> entries_;
    std::size_t bytes_{}, budget_{}, max_entries_{};
    std::uint64_t hits_{}, misses_{}, evictions_{};
    std::function<void(Snapshot &&)> discard_;
    void erase(typename std::list<Entry>::iterator it) noexcept
    {
        bytes_ -= it->bytes;
        if (discard_)
            try
            {
                discard_(std::move(it->snapshot));
            }
            catch (...)
            {
            }
        entries_.erase(it);
    }
};
}
