// ReBuild shared job state and stall watch (header only).
//
// JobState + run(): every background job ends Done, Failed or Cancelled, whatever its body throws.
// Watch: decides that a pending load is stalled from evidence of no progress, never from a fixed time or count cap.
// A source is stalled when
//   (a) its progress signature has stayed unchanged for longer than the longest gap between progress changes seen in
//       this load (an adaptive baseline taken from the load's own cadence), and
//   (b) for at least that long the process has been quiet: no file reads and, outside the UI thread, less than one
//       busy core, measured over intervals no shorter than the OS CPU-time resolution.
// A slow but working step keeps the process busy and is never flagged; a stranded one is flagged once the system goes
// quiet. Stalls are reported, not acted on: callers offer the user a way out and keep the work running.
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "foundation/job_log.hpp"
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <exception>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <string_view>

namespace rb_jobs
{
enum class Phase : int
{
    Idle,
    Running,
    Done,
    Failed,
    Cancelled
};
struct JobState
{
    std::atomic<int> phase{int(Phase::Idle)};
    std::atomic<std::uint64_t> progress{0};
    std::atomic<bool> cancel{false};
    Phase get() const { return Phase(phase.load()); }
    bool terminal() const
    {
        const auto p = get();
        return p == Phase::Done || p == Phase::Failed || p == Phase::Cancelled;
    }
    void step(std::uint64_t n = 1) { progress += n; }
    std::string error() const
    {
        std::lock_guard lock(mutex);
        return message;
    }
    void fail(const char *why) noexcept
    {
        try
        {
            std::lock_guard lock(mutex);
            message = why ? why : "";
        }
        catch (...)
        {
        }
        phase = int(cancel.load() ? Phase::Cancelled : Phase::Failed);
    }

  private:
    mutable std::mutex mutex;
    std::string message;
};
// Runs body(state) on the calling thread and always leaves the state terminal: exceptions of any type are failures,
// a requested cancel ends Cancelled.
// what: the name of the job in the job log.
template <class F> void run(JobState &state, std::string_view what, F &&body) noexcept
{
    state.phase = int(Phase::Running);
    try
    {
        rsr::job_log::run("rebuild", what, &state.cancel, [&] { body(state); });
        state.phase = int(state.cancel.load() ? Phase::Cancelled : Phase::Done);
    }
    catch (const std::exception &e)
    {
        state.fail(e.what());
    }
    catch (...)
    {
        state.fail("unknown error");
    }
}
// Work of the process outside the calling (UI) thread: CPU time of all other threads and bytes read from files.
struct Activity
{
    std::uint64_t cpu_100ns{}, read_bytes{};
    double wall{};
    static Activity sample(double now)
    {
        Activity a;
        a.wall = now;
        FILETIME created{}, exited{}, kernel{}, user{};
        auto ticks = [](const FILETIME &t) { return (std::uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
        std::uint64_t process = 0, self = 0;
        if (GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user))
            process = ticks(kernel) + ticks(user);
        if (GetThreadTimes(GetCurrentThread(), &created, &exited, &kernel, &user))
            self = ticks(kernel) + ticks(user);
        a.cpu_100ns = process > self ? process - self : 0;
        IO_COUNTERS io{};
        if (GetProcessIoCounters(GetCurrentProcess(), &io))
            a.read_bytes = io.ReadTransferCount;
        return a;
    }
    // No file reads and under one core-second of CPU per wall second between `from` and this sample.
    bool quiet_since(const Activity &from) const
    {
        const double wall_s = wall - from.wall;
        return wall_s > 0 && read_bytes == from.read_bytes && double(cpu_100ns - from.cpu_100ns) / 1e7 < wall_s;
    }
    // Shortest interval over which thread CPU times are meaningful (the OS clock interrupt period).
    static double resolution()
    {
        static const double seconds = [] {
            DWORD adjustment = 0, increment = 0;
            BOOL disabled = FALSE;
            return GetSystemTimeAdjustment(&adjustment, &increment, &disabled) && increment ? double(increment) / 1e7
                                                                                             : 0.;
        }();
        return seconds;
    }
};
class Watch
{
  public:
    void reset() { *this = Watch{}; }
    // Once per frame, before observe().
    void begin(double now)
    {
        const auto sample = Activity::sample(now);
        if (!have_checkpoint)
        {
            checkpoint = sample;
            last_busy = started = now;
            have_checkpoint = true;
        }
        else if (now - checkpoint.wall >= Activity::resolution())
        {
            if (!sample.quiet_since(checkpoint))
                last_busy = now;
            checkpoint = sample;
        }
        current = now;
        frame_open = true;
        for (auto &[name, src] : sources)
            src.seen = false;
    }
    // A pending source this frame; signature is any value that changes whenever the source makes progress (counts,
    // revisions, bytes). Sources not observed in a frame are finished and leave the watch.
    void observe(std::string_view name, std::uint64_t signature)
    {
        if (!frame_open)
            return;
        auto [it, fresh] = sources.try_emplace(std::string(name));
        auto &src = it->second;
        src.seen = true;
        if (fresh || src.signature != signature)
        {
            if (!fresh)
                longest_gap = std::max(longest_gap, current - src.since);
            src.signature = signature;
            src.since = current;
        }
    }
    // After the frame's observe() calls: drops finished sources and returns the first stalled one (empty when none).
    std::string end()
    {
        frame_open = false;
        std::string stalled;
        const double quiet = current - last_busy;
        // Before any progress gap is known, the baseline is how long the process has worked on this load so far: a
        // load must sit quiet for longer than it was ever busy.
        const double baseline = longest_gap > 0 ? longest_gap : last_busy - started;
        for (auto it = sources.begin(); it != sources.end();)
        {
            if (!it->second.seen)
            {
                longest_gap = std::max(longest_gap, current - it->second.since);
                it = sources.erase(it);
                continue;
            }
            const double silence = current - it->second.since;
            if (stalled.empty() && silence > baseline && quiet > baseline && quiet > Activity::resolution())
                stalled = it->first;
            ++it;
        }
        return stalled;
    }
    bool empty() const { return sources.empty(); }

  private:
    struct Source
    {
        std::uint64_t signature{};
        double since{};
        bool seen{};
    };
    std::map<std::string, Source, std::less<>> sources;
    Activity checkpoint;
    double current = 0, last_busy = 0, started = 0, longest_gap = 0;
    bool frame_open = false, have_checkpoint = false;
};
// Order-dependent mix of progress values into one signature.
inline std::uint64_t mix(std::uint64_t h, std::uint64_t v)
{
    return h ^ (v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2));
}
} // namespace rb_jobs
