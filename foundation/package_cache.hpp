#pragma once
// One derived value per loaded package image, built once and shared by every thread that needs it.
#include "foundation/core.hpp"
#include <cstddef>
#include <map>
#include <memory>
#include <mutex>
#include <utility>

namespace rsr
{
// What a parser derives from a whole package (an index, a table) costs the same on every thread, so a cache per thread
// builds it once per worker and a parallel loop gains nothing from its workers. This cache is shared instead: the first
// thread that asks builds the value, threads asking for the same package meanwhile wait for it, and all later ones
// read it. A value belongs to 1 package image (its storage and asset count) and is dropped when that image is
// unloaded. A build that throws keeps nothing, so the next caller builds again and reports the same error.
// Storage a test fixture edits in place is never kept: its value is built for the call alone.
template <class T> class PackageCache
{
    struct Entry
    {
        std::weak_ptr<const ByteStorage> storage;
        std::size_t assets{};
        std::mutex building;
        std::shared_ptr<const T> value;
    };
    std::mutex mutex_;
    std::map<const ByteStorage *, std::shared_ptr<Entry>> entries_;

  public:
    // `build(p)` returns the value of `p`. It runs outside the cache lock, at most once at a time per package.
    template <class Build> std::shared_ptr<const T> get(const Package &p, Build &&build)
    {
        if (!p.storage || p.storage->fixture())
            return std::make_shared<const T>(build(p));
        std::shared_ptr<Entry> entry;
        {
            std::lock_guard lock(mutex_);
            auto found = entries_.find(p.storage.get());
            if (found == entries_.end() || found->second->storage.lock() != p.storage ||
                found->second->assets != p.assets.size())
            {
                // A package image seen for the first time: forget the images unloaded since the last one.
                std::erase_if(entries_, [](const auto &kept) { return kept.second->storage.expired(); });
                auto fresh = std::make_shared<Entry>();
                fresh->storage = p.storage;
                fresh->assets = p.assets.size();
                found = entries_.insert_or_assign(p.storage.get(), std::move(fresh)).first;
            }
            entry = found->second;
        }
        std::lock_guard building(entry->building);
        if (!entry->value)
            entry->value = std::make_shared<const T>(build(p));
        return entry->value;
    }
};
}
