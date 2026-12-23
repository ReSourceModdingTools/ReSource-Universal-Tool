// Central hibernation gate (user rule 2026-12-13: "the other modules MUST NOT DETRACT from ReBuild's
// resources"). The shell (universal.cpp switch_module and the ReBuild host) calls set_rebuild_active.
// While ReBuild is the active module every other registered service stops its per-frame work, parks its
// worker threads on a condition variable, releases the GPU resources it owns and stops its own uploads and
// disk I/O. On leaving ReBuild services resume lazily (resume callbacks only clear the parked state).
//
// Usage from a module or shared service (once, e.g. on first use):
//   static const int id=rsr::ui::hibernate::register_service("Thumbnails",
//     []{ /* park workers, drop textures */ }, []{ /* allow lazy restart */ },
//     []{ return rsr::ui::hibernate::Usage{threads,vram_bytes}; });
// Worker loops:   rsr::ui::hibernate::wait_while_suspended();   // blocks on a condition variable, never spins
// Per-frame/polling work: if(rsr::ui::hibernate::rebuild_active()) return;
// A job the user already started keeps running, demoted:  rsr::ui::hibernate::demote_current_thread("Atlas export");
// ("register" is a C++ keyword, so the entry point is register_service.)
// Header only: no build file change; the state lives in inline variables shared by the whole executable.
#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <mutex>
#include <string>
#include <vector>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace rsr::ui::hibernate
{
struct Usage
{
    unsigned threads = 0;
    std::uint64_t vram_bytes = 0;
};
struct Service
{
    std::string name;
    std::function<void()> suspend, resume;
    std::function<Usage()> usage;
    bool suspended = false;
};
namespace detail
{
inline std::mutex mutex;             // guards services and the condition variable
inline std::condition_variable wake; // parked workers wait here
inline std::atomic<bool> active{false};
inline std::vector<Service> &services()
{
    static std::vector<Service> list;
    return list;
}
inline void log(const char *text)
{
    std::fputs(text, stderr);
    std::fflush(stderr);
    OutputDebugStringA(text);
}
}
// True while ReBuild is the active module. Cheap, callable from any thread.
inline bool rebuild_active()
{
    return detail::active.load(std::memory_order_acquire);
}
// Registers a service; if ReBuild is already active it is suspended immediately. Returns its index.
inline int register_service(std::string name, std::function<void()> on_suspend, std::function<void()> on_resume,
                            std::function<Usage()> usage = {})
{
    std::unique_lock lock(detail::mutex);
    auto &list = detail::services();
    list.push_back({std::move(name), std::move(on_suspend), std::move(on_resume), std::move(usage)});
    const int index = int(list.size()) - 1;
    if (rebuild_active())
    {
        // Copy the callback: a concurrent register_service may reallocate the list while it is unlocked.
        const auto suspend = list.back().suspend;
        lock.unlock();
        if (suspend)
            suspend();
        lock.lock();
        detail::services()[index].suspended = true;
    }
    return index;
}
// Worker loops call this between jobs: blocks (condition variable) while ReBuild is active.
inline void wait_while_suspended()
{
    if (!rebuild_active())
        return;
    std::unique_lock lock(detail::mutex);
    detail::wake.wait(lock, [] { return !rebuild_active(); });
}
// Keeps an already running, user-started job alive without competing with ReBuild: idle priority, one core
// (the highest logical processor), and a log line. The job must not use the GPU while demoted.
inline void demote_current_thread(const char *job)
{
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_IDLE);
    DWORD_PTR process = 0, system = 0;
    if (GetProcessAffinityMask(GetCurrentProcess(), &process, &system) && process)
    {
        DWORD_PTR bit = DWORD_PTR(1) << (sizeof(DWORD_PTR) * 8 - 1);
        while (bit && !(bit & process))
            bit >>= 1;
        if (bit)
            SetThreadAffinityMask(GetCurrentThread(), bit);
    }
    char text[200];
    std::snprintf(text, sizeof text, "[hibernate] running user job kept at idle priority on one core: %s\n",
                  job ? job : "job");
    detail::log(text);
}
inline void restore_current_thread()
{
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL);
    DWORD_PTR process = 0, system = 0;
    if (GetProcessAffinityMask(GetCurrentProcess(), &process, &system) && process)
        SetThreadAffinityMask(GetCurrentThread(), process);
}
// Called by the shell when the active module changes. Suspends or resumes every service in registration
// order and logs one line listing each service with its thread and VRAM counts.
inline void set_rebuild_active(bool on)
{
    if (detail::active.load() == on)
        return;
    std::vector<Service> snapshot;
    {
        std::lock_guard lock(detail::mutex);
        detail::active.store(on, std::memory_order_release);
        snapshot = detail::services();
    }
    if (!on)
        detail::wake.notify_all();
    std::string line = on ? "[hibernate] ReBuild active, suspended:" : "[hibernate] ReBuild inactive, resumed:";
    // Suspend newest first: a later service (e.g. Material preview) may own waiters that an earlier one
    // (Thumbnails) joins. Resume oldest first.
    for (std::size_t k = 0; k < snapshot.size(); ++k)
    {
        auto &s = snapshot[on ? snapshot.size() - 1 - k : k];
        Usage before = s.usage ? s.usage() : Usage{};
        if (on && s.suspend)
            s.suspend();
        else if (!on && s.resume)
            s.resume();
        Usage after = s.usage ? s.usage() : Usage{};
        char part[200];
        std::snprintf(part, sizeof part, " %s(threads %u to %u, VRAM %.1f to %.1f MiB)", s.name.c_str(), before.threads,
                      after.threads, double(before.vram_bytes) / 1048576.0, double(after.vram_bytes) / 1048576.0);
        line += part;
    }
    {
        std::lock_guard lock(detail::mutex);
        for (auto &s : detail::services())
            s.suspended = on;
    }
    if (snapshot.empty())
        line += " none registered";
    line += '\n';
    detail::log(line.c_str());
}
}
