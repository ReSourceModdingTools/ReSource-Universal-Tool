#pragma once
// UI/back-end decoupling (user directive 2026-12-17: "untie UI rendering from the actual back-end processes").
// BackgroundLoad runs a loader (disk reads, parses, hashes, directory scans) on its own worker thread and
// publishes the finished result. The UI thread only polls an atomic flag per frame, draws its last-known
// state and never waits: no future destructor joins, no blocking get(). The worker owns its slot through a
// shared pointer, so a page that stops drawing, or the process exiting, never waits for it either.
//
//   static rsr::ui::BackgroundLoad<Key,Value> load;
//   if(auto done=load.take()){ /* apply done->value or done->error on the UI thread */ }
//   if(!load.busy()&&stale) load.start(key,[captured=...](const Key& key){ return Value{...}; });
//
// Header only: no build file change.
#include <atomic>
#include "foundation/map_parallel.hpp"
#include <exception>
#include <memory>
#include <optional>
#include <thread>
#include <utility>
namespace rsr::ui
{
template <class Key, class Value> class BackgroundLoad
{
  public:
    struct Result
    {
        Key key;
        std::optional<Value> value;
        std::exception_ptr error;
    };
    // True while a load runs; callers start a new one only after taking the previous result.
    bool busy() const { return bool(slot); }
    // Starts loader(key) on a worker thread unless a load already runs. Never blocks.
    template <class Loader> bool start(Key key, Loader loader)
    {
        if (slot)
            return false;
        auto next = std::make_shared<Slot>();
        next->result.key = std::move(key);
        rsr::map::Worker([next, loader = std::move(loader)]() mutable {
            try
            {
                next->result.value.emplace(loader(std::as_const(next->result.key)));
            }
            catch (...)
            {
                next->result.error = std::current_exception();
            }
            next->done.store(true, std::memory_order_release);
        }).detach();
        slot = std::move(next);
        return true;
    }
    // Takes a finished result, if any, without waiting.
    std::optional<Result> take()
    {
        if (!slot || !slot->done.load(std::memory_order_acquire))
            return std::nullopt;
        auto finished = std::move(slot); // leaves slot empty
        return std::move(finished->result);
    }

  private:
    struct Slot
    {
        std::atomic_bool done{false};
        Result result;
    };
    std::shared_ptr<Slot> slot;
};
}
