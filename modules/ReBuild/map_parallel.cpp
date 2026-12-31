// Original bounded CPU task execution for the authoring/compiler pipeline.
#include "foundation/map_parallel.hpp"
#include <algorithm>
#include <bit>
#include <chrono>
#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <condition_variable>
#include <deque>
#include <exception>
#include <memory>
#include <limits>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <typeindex>
#include <typeinfo>
#include <unordered_set>
#include <vector>
#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <psapi.h>
#elif defined(__linux__)
#include <sched.h>
#endif

namespace rsr::map
{
namespace
{
// One running map_parallel_for call at the gate; every field is guarded by the gate mutex. It holds permits for its
// caller and its helper tickets, takes permits other callers free, and gives some back to callers that hold fewer.
struct Member
{
    unsigned held{}, wanted{}, tickets{};
    unsigned parted{}; // helpers that left and gave their ticket and permit back
    bool nested{}; // made inside a job: `held` counts the permit of that job, which stays with the outer call
    std::size_t scratch{}, budget{}; // of a nested call: bytes each helper may use, and the budget it declared
    unsigned slots{};                // claim slots handed out so far, at most `wanted`
    std::vector<unsigned> free_slots; // slots of helpers that left
    std::function<void(unsigned)> start; // queues helper tickets
    std::function<bool()> hungry;         // jobs nobody claimed yet
};
struct Gate
{
    std::mutex mutex;
    std::condition_variable changed;
    unsigned used{}, waiting{};
    std::vector<Member *> members;
    std::atomic_bool contested{}; // some caller waits for a permit or holds fewer than another: helpers look closer
    // Both written under the mutex and read without it as a first look by calls made inside a job.
    std::atomic_uint idle{};                 // permits nobody holds or waits for, as last counted
    std::atomic<std::size_t> nested_scratch{}; // scratch bytes of every helper that calls inside jobs added
};
// Gate mutex held, after `used` or `waiting` changed.
void count_idle(Gate &g, unsigned limit)
{
    const auto busy = g.used + g.waiting;
    g.idle.store(busy < limit ? limit - busy : 0u, std::memory_order_relaxed);
}
Gate &gate()
{
    static Gate value;
    return value;
}
// A call made inside a job counts its scratch budget across every such call: the loops of sibling jobs run at the same
// time, so the helpers they add stay inside one declared budget together. Exact under the gate mutex; without it a
// first look that the gate confirms.
bool nested_scratch_fits(const Gate &g, std::size_t scratch, std::size_t budget)
{
    const auto used = g.nested_scratch.load(std::memory_order_relaxed);
    return used < budget && budget - used >= scratch;
}
// Call sites whose last loop inside a job ended before a helper could join it. Such a loop gains nothing from helpers
// and would only pay for waking them, so the next loop from that site starts on its own thread and takes helpers once
// it has run for as long as a hand-off takes. The type of the callable names the call site: every lambda has its own.
class BriefLoops
{
    std::shared_mutex mutex;
    std::unordered_set<std::type_index> sites;

  public:
    static BriefLoops &get()
    {
        static auto *loops = new BriefLoops;
        return *loops;
    } // never destroyed: detached helpers outlive static destruction
    bool brief(std::type_index site)
    {
        std::shared_lock lock(mutex);
        return sites.contains(site);
    }
    void record(std::type_index site, bool ended_early)
    {
        {
            std::shared_lock lock(mutex);
            if (sites.contains(site) == ended_early)
                return;
        }
        std::lock_guard lock(mutex);
        if (ended_early)
            sites.insert(site);
        else
            sites.erase(site);
    }
};
thread_local unsigned parallel_depth{};
struct Depth
{
    Depth() { ++parallel_depth; }
    ~Depth() { --parallel_depth; }
};
bool cancelled(const ParallelOptions &options)
{
    return options.cancel && options.cancel->load(std::memory_order_acquire);
}
// Persistent helper threads for map_parallel_for, replacing one std::jthread create/join per worker per call.
// The permit gate bounds concurrency: every caller holds one permit for itself while it works and one per helper
// ticket, so open tickets never exceed worker_limit and the pool grows on demand to the open ticket count, never
// further.
// A ticket runs the caller's work only while its batch is open; the caller closes the batch after its own work and
// waits for running helpers, so no helper touches caller stack state after map_parallel_for returns or throws.
struct HelperBatch
{
    std::mutex mutex;
    std::condition_variable drained;
    unsigned active{};
    unsigned started{}; // tickets a helper took up; the rest wait in the queue or were skipped after the close
    bool closed{};
    const std::function<void()> *work{};
};
class HelperPool
{
    using Clock = std::chrono::steady_clock;
    struct Ticket
    {
        std::shared_ptr<HelperBatch> batch;
        Clock::time_point posted;
    };
    std::mutex mutex;
    std::condition_variable wake;
    std::deque<Ticket> queue;
    unsigned threads{}, open{};
    // Time from posting a ticket to a helper starting on it, summed over every ticket that still had work. Until one
    // did, the time the latest ticket without work took stands in.
    std::atomic<std::int64_t> handoff_total{}, handoff_count{}, handoff_late{};
    void loop()
    {
        for (;;)
        {
            Ticket ticket;
            {
                std::unique_lock lock(mutex);
                wake.wait(lock, [&] { return !queue.empty(); });
                ticket = std::move(queue.front());
                queue.pop_front();
            }
            const auto &batch = ticket.batch;
            const auto waited =
                std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - ticket.posted).count();
            {
                std::lock_guard lock(batch->mutex);
                if (batch->closed)
                {
                    handoff_late.store(waited, std::memory_order_relaxed);
                    continue;
                }
                ++batch->active;
                ++batch->started;
            }
            handoff_total.fetch_add(waited, std::memory_order_relaxed);
            handoff_count.fetch_add(1, std::memory_order_relaxed);
            (*batch->work)(); // the work wrapper records callback exceptions itself and never throws
            bool last;
            {
                std::lock_guard lock(batch->mutex);
                last = --batch->active == 0 && batch->closed;
            }
            if (last)
                batch->drained.notify_all();
        }
    }

  public:
    static HelperPool &get()
    {
        static auto *pool = new HelperPool;
        return *pool;
    } // never destroyed: detached helpers outlive static destruction
    // How long handing work to a helper takes on this machine: the mean of the times measured so far, and zero before
    // the first helper woke.
    std::chrono::nanoseconds handoff() const
    {
        const auto count = handoff_count.load(std::memory_order_relaxed);
        return std::chrono::nanoseconds(count ? handoff_total.load(std::memory_order_relaxed) / count
                                              : handoff_late.load(std::memory_order_relaxed));
    }
    void post(const std::shared_ptr<HelperBatch> &batch, unsigned helpers)
    {
        const auto posted = Clock::now();
        {
            std::lock_guard lock(mutex);
            while (threads < open + helpers)
            {
                std::thread([this] {
#ifdef _WIN32
                    SetThreadDescription(GetCurrentThread(), L"rut-map-parallel");
#endif
                    loop();
                }).detach();
                ++threads;
            }
            open += helpers;
            for (unsigned i = 0; i < helpers; ++i)
                queue.push_back({batch, posted});
        }
        if (helpers == 1)
            wake.notify_one();
        else
            wake.notify_all();
    }
    void close(const std::shared_ptr<HelperBatch> &batch)
    {
        std::unique_lock lock(batch->mutex);
        batch->closed = true;
        batch->drained.wait(lock, [&] { return batch->active == 0; });
    }
    void retire(unsigned helpers)
    {
        std::lock_guard lock(mutex);
        open -= helpers;
    }
};
// Another running call that could use a permit and holds at least 2 fewer than `held` (1 moved permit narrows the gap).
// A call made inside a job is never the one others give way to: it only takes permits that are free.
bool smaller_member(const Gate &g, unsigned held)
{
    return std::any_of(g.members.begin(), g.members.end(), [&](const Member *m) {
        return !m->nested && m->held < m->wanted && m->held + 1 < held && m->hungry();
    });
}
// Gate mutex held. Hands free permits to running calls that asked for more, the smallest holder first and calls made
// inside a job after the others; each caller waiting at the gate keeps 1 of them.
void share_permits(Gate &g, unsigned limit)
{
    while (g.used + g.waiting < limit)
    {
        Member *least = nullptr;
        for (const bool nested : {false, true})
        {
            for (auto *m : g.members)
                if (m->nested == nested && m->held < m->wanted && (!least || m->held < least->held) && m->hungry() &&
                    (!nested || nested_scratch_fits(g, m->scratch, m->budget)))
                    least = m;
            if (least)
                break;
        }
        if (!least)
            break;
        try
        {
            least->start(1);
        }
        catch (...)
        {
            break; // no thread available: the running calls finish with the workers they have
        }
        ++least->held;
        ++least->tickets;
        ++g.used;
        if (least->nested)
            g.nested_scratch.fetch_add(least->scratch, std::memory_order_relaxed);
    }
    unsigned most = 0;
    for (const auto *m : g.members)
        most = std::max(most, m->held);
    g.contested.store(g.waiting || smaller_member(g, most), std::memory_order_relaxed);
    count_idle(g, limit);
}
}
std::size_t map_physical_memory_bytes()
{
    MEMORYSTATUSEX memory{sizeof(memory)};
    return GlobalMemoryStatusEx(&memory)
               ? static_cast<std::size_t>(std::min<std::uint64_t>(memory.ullTotalPhys, SIZE_MAX))
               : 0;
}
double map_process_cpu_ms()
{
#ifdef _WIN32
    FILETIME created, exited, kernel, user;
    if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user))
        return 0;
    const auto ticks = [](const FILETIME &t) { return (std::uint64_t(t.dwHighDateTime) << 32) + t.dwLowDateTime; };
    return double(ticks(kernel) + ticks(user)) / 1e4; // FILETIME counts 100 ns
#else
    return double(std::clock()) * 1000 / CLOCKS_PER_SEC;
#endif
}
ProcessMemory map_process_memory()
{
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS_EX memory{};
    if (K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&memory), sizeof(memory)))
        return {memory.PrivateUsage, memory.PeakPagefileUsage};
#endif
    return {};
}
void add_phase_timing(std::vector<PhaseTiming> &total, const PhaseTiming &timing)
{
    const auto same =
        std::find_if(total.begin(), total.end(), [&](const PhaseTiming &t) { return t.name == timing.name; });
    if (same == total.end())
    {
        total.push_back(timing);
        return;
    }
    same->ms += timing.ms;
    same->cpu_ms += timing.cpu_ms;
    same->calls += timing.calls;
    same->memory = timing.memory;
    same->peak_memory = std::max(same->peak_memory, timing.peak_memory);
    for (const auto &part : timing.parts)
        add_phase_timing(same->parts, part);
}
unsigned map_available_cpus()
{
    unsigned count = std::max(1u, std::thread::hardware_concurrency());
#ifdef _WIN32
    auto active = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    if (active)
        count = std::min(count, unsigned(active));
    DWORD_PTR process{}, system{};
    if (GetProcessAffinityMask(GetCurrentProcess(), &process, &system) && process)
        count = std::min(count, unsigned(std::popcount(static_cast<unsigned long long>(process))));
#elif defined(__linux__)
    cpu_set_t allowed;
    CPU_ZERO(&allowed);
    if (sched_getaffinity(0, sizeof(allowed), &allowed) == 0)
    {
        auto available = CPU_COUNT(&allowed);
        if (available > 0)
            count = std::min(count, unsigned(available));
    }
#endif
    if (const auto inherited = std::getenv("RESOURCE_UNIVERSAL_CPU_LIMIT"))
    {
        const std::string_view text(inherited);
        unsigned limit{};
        const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), limit);
        if (error != std::errc{} || end != text.data() + text.size() || !limit || limit > 64)
            throw std::runtime_error("Invalid inherited Universal CPU budget");
        count = std::min(count, limit);
    }
    return std::max(1u, count);
}
void merge_parallel_stats(ParallelStats &total, const ParallelStats &stage)
{
    total.allowed_cpus = std::max(total.allowed_cpus, stage.allowed_cpus);
    total.worker_limit = std::max(total.worker_limit, stage.worker_limit);
    total.requested_workers = std::max(total.requested_workers, stage.requested_workers);
    total.workers = std::max(total.workers, stage.workers);
    total.jobs += stage.jobs;
    total.completed += stage.completed;
    total.cancelled |= stage.cancelled;
    total.nested_serial |= stage.nested_serial;
    total.clamped |= stage.clamped;
    total.milliseconds += stage.milliseconds;
}
namespace
{
// `site` names the caller's loop (see BriefLoops).
ParallelStats parallel_loop(std::size_t jobs, const ParallelOptions &options,
                            const std::function<void(std::size_t)> &job, std::type_index site,
                            const std::source_location &where)
{
    const auto began = std::chrono::steady_clock::now();
    ParallelStats stats;
    stats.jobs = jobs;
    stats.requested_workers = options.workers;
    if (!job)
        throw std::runtime_error("Parallel task function is missing");
    if (options.memory_budget_bytes < map_parallel_min_memory ||
        options.memory_budget_bytes > map_parallel_max_memory || !options.bytes_per_worker ||
        options.bytes_per_worker > options.memory_budget_bytes)
        throw std::runtime_error("Parallel scratch budget must fit installed memory and admit at least one worker");
    stats.allowed_cpus = map_available_cpus();
    stats.worker_limit = std::min(map_worker_hard_limit, stats.allowed_cpus);
    auto desired = std::min(stats.worker_limit, options.workers ? options.workers : stats.worker_limit);
    desired = std::min<unsigned>(
        desired, unsigned(std::min<std::size_t>(jobs, options.memory_budget_bytes / options.bytes_per_worker)));
    stats.clamped = options.workers && options.workers > desired;
    auto finish = [&]() {
        stats.cancelled = cancelled(options);
        stats.milliseconds =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
        return stats;
    };
    if (!jobs || cancelled(options))
        return finish();
    auto &g = gate();
    Member member;
    // A call made inside a job runs on the permit its thread holds for the outer call. While every permit is in use it
    // runs its jobs on that thread alone, without touching the gate. As soon as permits are free (the outer call has
    // fewer jobs than CPUs, or another call ended) it takes them for the jobs it still has, so no CPU stays idle
    // beside a loop that could use it. It never waits for a permit, so nesting cannot block or exceed the limit.
    const unsigned inherited = parallel_depth ? 1u : 0u;
    std::size_t first = 0; // jobs before this index ran on the calling thread before helpers were engaged
    bool asked = false, brief = false, lasting = false;
    if (inherited)
    {
        std::size_t look = 0; // a brief site's loop does not read the clock again before this many jobs ran
        // Whether to ask the gate for helpers now. The first looks cost 2 loads and no lock.
        const auto engage = [&] {
            if (first < look || desired < 2 || jobs - first < 2 || !g.idle.load(std::memory_order_relaxed) ||
                !nested_scratch_fits(g, options.bytes_per_worker, options.memory_budget_bytes))
                return false;
            if (!asked)
            {
                asked = true;
                brief = BriefLoops::get().brief(site);
            }
            if (!brief)
                return true;
            // The site's last loop was over before a helper could have joined. This one takes helpers once it has run
            // for as long as a hand-off takes; the clock is read after 1, 2, 4... jobs to stay off small jobs.
            if (first && std::chrono::steady_clock::now() - began >= HelperPool::get().handoff())
            {
                brief = false;
                lasting = true;
                return true;
            }
            look = std::max<std::size_t>(1, first * 2);
            return false;
        };
        for (;;)
        {
            while (first < jobs && !cancelled(options) && !engage())
                job(first++);
            if (first == jobs || cancelled(options))
            {
                if (asked && first == jobs)
                    BriefLoops::get().record(site, std::chrono::steady_clock::now() - began <
                                                       HelperPool::get().handoff());
                stats.nested_serial = true;
                stats.workers = 1;
                stats.completed = first;
                return finish();
            }
            {
                std::lock_guard lock(g.mutex);
                const auto busy = g.used + g.waiting;
                const std::size_t spare = busy < stats.worker_limit ? stats.worker_limit - busy : 0u;
                const auto scratch = g.nested_scratch.load(std::memory_order_relaxed);
                const std::size_t room = scratch < options.memory_budget_bytes
                                             ? (options.memory_budget_bytes - scratch) / options.bytes_per_worker
                                             : 0u;
                const auto wanted = std::min<std::size_t>(desired, jobs - first);
                if (const auto extra = unsigned(std::min({wanted - 1, spare, room})))
                {
                    member.nested = true;
                    member.scratch = options.bytes_per_worker;
                    member.budget = options.memory_budget_bytes;
                    member.held = 1 + extra;
                    member.wanted = desired = unsigned(wanted);
                    g.used += extra;
                    g.nested_scratch.store(scratch + extra * member.scratch, std::memory_order_relaxed);
                    count_idle(g, stats.worker_limit);
                    break;
                }
                count_idle(g, stats.worker_limit);
            }
            if (!cancelled(options))
                job(first++); // another call took the permits meanwhile
        }
    }
    else
    {
        std::unique_lock lock(g.mutex);
        if (g.used >= stats.worker_limit)
        {
            ++g.waiting;
            g.contested.store(true, std::memory_order_relaxed);
            count_idle(g, stats.worker_limit);
            struct Waiting
            {
                Gate &owner;
                unsigned limit;
                ~Waiting()
                {
                    --owner.waiting;
                    count_idle(owner, limit);
                }
            } waiting{g, stats.worker_limit};
            while (g.used >= stats.worker_limit && !cancelled(options))
                g.changed.wait_for(lock, std::chrono::milliseconds(20));
        }
        if (cancelled(options))
            return finish();
        member.held = std::min(desired, stats.worker_limit - g.used);
        member.wanted = desired;
        g.used += member.held;
        count_idle(g, stats.worker_limit);
    }
    // Permits return on every exit path, after the helpers finished (declared before everything they use). The permit
    // a call inside a job runs on stays with the outer call.
    struct Release
    {
        Gate &gate;
        Member &member;
        unsigned limit, inherited;
        ~Release()
        {
            {
                std::lock_guard lock(gate.mutex);
                const auto own = member.held - inherited;
                gate.used -= own;
                if (member.nested)
                    gate.nested_scratch.fetch_sub(own * member.scratch, std::memory_order_relaxed);
                share_permits(gate, limit);
            }
            gate.changed.notify_all();
        }
    } release{g, member, stats.worker_limit, inherited};
    std::atomic_size_t next{first}, completed{};
    // The job log shows how far a loop is by its counter, and what its helpers do as the work of this caller.
    const auto place = rsr::job_log::here;
    std::atomic_uint participants{first ? 1u : 0u}; // the caller counts for the jobs it ran before the helpers came
    std::atomic_bool stop{}, joined{};              // joined: a helper ran a job
    std::exception_ptr error;
    std::mutex error_mutex;
    rsr::job_log::Times all_times; // under error_mutex too
    // Guided self-scheduling with stealing. Each claim takes half a fair share of the unclaimed jobs (at least one), so
    // large job counts stay off the shared counter. Jobs differ in cost by orders of magnitude, so a claim is not final:
    // a worker that finds nothing unclaimed takes the later half of the largest claim still waiting, and no job waits
    // behind another while a worker is idle. Stop and cancellation are observed before every job.
    const std::size_t share = std::size_t(desired) * 2;
    struct alignas(64) Claim
    {
        std::mutex mutex;
        std::size_t begin{}, end{};
        bool counted{}; // its worker ran a job; only that worker reads it
        std::atomic<std::size_t> ready{}; // jobs its workers finished, written by the one that has it
    };
    std::vector<Claim> claims(desired);
    // A loop inside a job is part of what that job is measured by.
    const bool measures = place.job && !inherited;
    std::optional<rsr::job_log::Loop> counted;
    if (measures)
        counted.emplace(next, jobs, desired, [&claims] {
            std::size_t ready = 0;
            for (const auto &claim : claims)
                ready += claim.ready.load(std::memory_order_relaxed);
            return ready;
        }, where);
    auto take = [&](Claim &own, std::size_t &index) {
        {
            std::lock_guard lock(own.mutex);
            if (own.begin < own.end)
            {
                index = own.begin++;
                return true;
            }
        }
        auto begin = next.load(std::memory_order_relaxed), end = begin;
        while (begin < jobs)
        {
            end = begin + std::max<std::size_t>(1, (jobs - begin) / share);
            if (next.compare_exchange_weak(begin, end, std::memory_order_relaxed))
                break;
        }
        while (begin >= jobs)
        {
            Claim *largest = nullptr;
            std::size_t most = 0;
            for (auto &claim : claims)
            {
                std::lock_guard lock(claim.mutex);
                if (claim.end - claim.begin > most)
                {
                    most = claim.end - claim.begin;
                    largest = &claim;
                }
            }
            if (!largest)
                return false;
            std::lock_guard lock(largest->mutex);
            const auto left = largest->end - largest->begin;
            if (!left)
                continue; // finished meanwhile; look again
            end = largest->end;
            begin = largest->end -= (left + 1) / 2;
        }
        index = begin;
        std::lock_guard lock(own.mutex);
        own.begin = begin + 1;
        own.end = end;
        return true;
    };
    // Gate mutex held. A helper stops working for this call: its slot and its permit go back.
    auto part = [&](unsigned slot) {
        member.free_slots.push_back(slot); // never allocates: reserved for every slot before the first helper started
        --member.held;
        --member.tickets;
        ++member.parted;
        --g.used;
        if (member.nested)
            g.nested_scratch.fetch_sub(member.scratch, std::memory_order_relaxed);
        HelperPool::get().retire(1);
        share_permits(g, stats.worker_limit);
    };
    // A helper leaves between jobs when another caller waits for a permit or runs with fewer; the jobs it claimed stay
    // in its slot, where the remaining workers and the slot's next owner find them.
    auto leave = [&](unsigned slot) {
        {
            std::lock_guard lock(g.mutex);
            // Permits already free cover that many waiting callers; only the rest need one given back.
            if (g.waiting <= stats.worker_limit - g.used && !smaller_member(g, member.held))
            {
                share_permits(g, stats.worker_limit);
                return false;
            }
            part(slot);
        }
        g.changed.notify_all();
        return true;
    };
    auto run = [&](bool helper) {
        Depth depth;
        std::size_t done = 0, index = 0;
        unsigned slot{};
        bool seated = false, left = false;
        rsr::job_log::Times times;
        try
        {
            const rsr::job_log::Bind bound(place);
            {
                std::lock_guard lock(g.mutex);
                if (member.free_slots.empty())
                    slot = member.slots++;
                else
                {
                    slot = member.free_slots.back();
                    member.free_slots.pop_back();
                }
                seated = true;
            }
            auto &own = claims.at(slot);
            if (!helper && first)
                own.counted = true;
            using Clock = std::chrono::steady_clock;
            auto since = measures ? Clock::now() : Clock::time_point{};
            while (!stop.load(std::memory_order_acquire) && !cancelled(options) && take(own, index))
            {
                if (!own.counted)
                    participants.fetch_add(1, std::memory_order_relaxed);
                own.counted = true;
                job(index);
                ++done;
                if (measures)
                {
                    const auto now = Clock::now();
                    times.add(std::chrono::duration<double>(now - since).count(), {}, index + 1);
                    since = now;
                    own.ready.store(own.ready.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
                }
                if (helper && g.contested.load(std::memory_order_relaxed) && leave(slot))
                {
                    left = true;
                    break;
                }
            }
        }
        catch (...)
        {
            stop.store(true, std::memory_order_release);
            std::lock_guard lock(error_mutex);
            if (!error)
                error = std::current_exception();
        }
        completed.fetch_add(done, std::memory_order_relaxed);
        if (times.count)
        {
            std::lock_guard lock(error_mutex);
            all_times.merge(times);
        }
        if (helper && done)
            joined.store(true, std::memory_order_relaxed);
        // A helper that finds no job left gives its permit back now, not when the call ends: the jobs still running
        // may be long, and a loop inside one of them or another caller can use the permit meanwhile.
        if (helper && seated && !left)
        {
            {
                std::lock_guard lock(g.mutex);
                part(slot);
            }
            g.changed.notify_all();
        }
    };
    {
        const std::function<void()> work = [&] { run(true); };
        auto &pool = HelperPool::get();
        const auto batch = std::make_shared<HelperBatch>();
        batch->work = &work;
        member.start = [&](unsigned helpers) { pool.post(batch, helpers); };
        // A stopped or cancelled call starts no job any more, so no permit is worth handing to it.
        member.hungry = [&] {
            return next.load(std::memory_order_relaxed) < jobs && !stop.load(std::memory_order_acquire) &&
                   !cancelled(options);
        };
        // Leaves the gate, closes the batch and waits for running helpers on every exit path. From here on the call
        // only waits for the jobs its helpers still run, so every permit nobody works with goes back first, for
        // another call to use meanwhile: the caller's own (the permit a call inside a job runs on is not its own and
        // stays) and those of the tickets no helper took up. Every helper that did gives its own back when it ends.
        struct Close
        {
            Gate &gate;
            Member &member;
            HelperPool &pool;
            const std::shared_ptr<HelperBatch> &batch;
            unsigned limit;
            ~Close()
            {
                {
                    std::lock_guard lock(gate.mutex);
                    std::erase(gate.members, &member);
                    unsigned started = 0;
                    {
                        std::lock_guard shut(batch->mutex);
                        batch->closed = true; // no ticket starts after this
                        started = batch->started;
                    }
                    // Every ticket of this call is either still counted or was given back by the helper that had it.
                    const unsigned posted = member.tickets + member.parted,
                                   unstarted = posted > started ? posted - started : 0u,
                                   own = member.nested ? 0u : 1u;
                    member.tickets -= unstarted;
                    member.held -= unstarted + own;
                    gate.used -= unstarted + own;
                    if (member.nested)
                        gate.nested_scratch.fetch_sub(unstarted * member.scratch, std::memory_order_relaxed);
                    pool.retire(unstarted);
                    share_permits(gate, limit);
                }
                gate.changed.notify_all();
                pool.close(batch);
                pool.retire(member.tickets);
            }
        } close{g, member, pool, batch, stats.worker_limit};
        if (desired > 1)
        {
            member.free_slots.reserve(desired);
            std::lock_guard lock(g.mutex);
            g.members.push_back(&member);
            if (member.held > 1)
            {
                pool.post(batch, member.held - 1);
                member.tickets = member.held - 1;
            }
            share_permits(g, stats.worker_limit);
        }
        run(false);
    }
    if (measures)
        rsr::job_log::measured(rsr::job_log::work_name(where), all_times);
    stats.completed = first + completed.load(std::memory_order_relaxed);
    stats.workers = participants.load(std::memory_order_relaxed);
    if (error)
        std::rethrow_exception(error);
    // What this loop showed about its call site: helpers engaged at once found work or came too late.
    if (inherited && !cancelled(options))
        BriefLoops::get().record(site, !lasting && !joined.load(std::memory_order_relaxed));
    return finish();
}
}
ParallelStats map_parallel_for(std::size_t jobs, const ParallelOptions &options,
                               const std::function<void(std::size_t)> &job, const std::source_location &where)
{
    return parallel_loop(jobs, options, job, job.target_type(), where);
}
ParallelStats map_parallel_for_ordered(std::size_t jobs, const ParallelOptions &options,
                                       const std::function<void(std::size_t)> &job,
                                       const std::source_location &where)
{
    if (!job)
        throw std::runtime_error("Parallel task function is missing");
    std::vector<std::exception_ptr> errors(jobs);
    std::atomic_size_t failed{jobs}; // lowest failing index so far
    const std::function<void(std::size_t)> guarded = [&](std::size_t index) {
        if (index > failed.load(std::memory_order_acquire))
            return; // a serial loop would have stopped before this job
        try
        {
            job(index);
        }
        catch (...)
        {
            errors[index] = std::current_exception();
            auto lowest = failed.load(std::memory_order_acquire);
            while (index < lowest && !failed.compare_exchange_weak(lowest, index, std::memory_order_acq_rel))
            {
            }
        }
    };
    const auto stats = parallel_loop(jobs, options, guarded, job.target_type(), where);
    if (const auto lowest = failed.load(std::memory_order_acquire); lowest < jobs)
        std::rethrow_exception(errors[lowest]);
    return stats;
}
void test_map_parallel()
{
    auto need = [](bool pass, const char *why) {
        if (!pass)
            throw std::runtime_error(why);
    };
    ParallelOptions options;
    options.workers = std::numeric_limits<unsigned>::max();
    std::vector<std::atomic_uint> visits(1024);
    auto stats = map_parallel_for(visits.size(), options, [&](std::size_t i) { visits[i].fetch_add(1); });
    need(stats.completed == visits.size() && stats.workers <= stats.worker_limit &&
             stats.worker_limit <= map_worker_hard_limit && stats.clamped,
         "Parallel worker/resource cap failed");
    for (auto &visited : visits)
        need(visited.load() == 1, "Parallel task was omitted or repeated");
    // One slow job must not hold back the jobs claimed with it: job 0 ends only after every other job did.
    if (stats.worker_limit > 1)
    {
        std::atomic_size_t others{};
        std::atomic_bool stranded{};
        map_parallel_for(4096, options, [&](std::size_t i) {
            if (i)
            {
                others.fetch_add(1);
                return;
            }
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            while (others.load() != 4095 && std::chrono::steady_clock::now() < deadline)
                std::this_thread::yield();
            stranded = others.load() != 4095;
        });
        need(!stranded, "Parallel jobs waited behind a slow job while workers were idle");
    }
    std::atomic_bool cancel{true};
    options.cancel = &cancel;
    auto stopped =
        map_parallel_for(16, options, [&](std::size_t) { throw std::runtime_error("Cancelled callback ran"); });
    need(stopped.cancelled && !stopped.completed && !stopped.workers, "Pre-cancelled parallel work was dispatched");
    options.cancel = nullptr;
    bool caught = false;
    try
    {
        map_parallel_for(128, options, [](std::size_t i) {
            if (i == 3)
                throw std::runtime_error("Authored worker exception");
        });
    }
    catch (const std::runtime_error &)
    {
        caught = true;
    }
    need(caught, "Parallel callback exception was lost");
    // A call inside a job runs on its caller's permit and adds helpers only from free permits: every job runs once, and
    // never more callbacks at once than the limit.
    std::atomic_uint nested{}, nested_active{}, nested_peak{};
    auto outer = map_parallel_for(4, options, [&](std::size_t) {
        auto inner = map_parallel_for(16, options, [&](std::size_t) {
            const auto now = nested_active.fetch_add(1) + 1;
            auto previous = nested_peak.load();
            while (previous < now && !nested_peak.compare_exchange_weak(previous, now))
            {
            }
            nested.fetch_add(1);
            nested_active.fetch_sub(1);
        });
        need(inner.completed == 16 && inner.workers >= 1 && inner.workers <= inner.worker_limit &&
                 (!inner.nested_serial || inner.workers == 1),
             "Nested executor lost tasks or miscounted its workers");
    });
    need(outer.completed == 4 && nested.load() == 64, "Nested/joined work failed");
    need(nested_peak.load() <= stats.worker_limit, "Nested executor oversubscribed");
    // The ordered form reports what a serial loop would: the failure of the lowest index, after every job before it.
    {
        std::vector<std::atomic_uint> ran(256);
        std::string reported;
        try
        {
            map_parallel_for_ordered(ran.size(), options, [&](std::size_t i) {
                ran[i].fetch_add(1);
                if (i == 40 || i == 97 || i == 200)
                    throw std::runtime_error(std::to_string(i));
            });
        }
        catch (const std::runtime_error &e)
        {
            reported = e.what();
        }
        bool before = true;
        for (std::size_t i = 0; i < 40; ++i)
            before = before && ran[i].load() == 1;
        need(reported == "40" && before, "Ordered parallel loop did not report its first failing job");
    }
    // Two independent callers must share one process cap, rather than each
    // creating a full hardware-sized group. The first job of each caller waits
    // for the other caller where at least two slots exist; all waits are bounded.
    auto wait_until = [](auto ready) {
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (!ready() && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return ready();
    };
    const auto limit = stats.worker_limit;
    ParallelOptions concurrent = options;
    concurrent.workers = std::max(1u, (limit + 1) / 2);
    std::atomic_uint active{}, peak{}, entered_callers{}, concurrent_done{};
    std::exception_ptr concurrent_error;
    std::mutex concurrent_mutex;
    auto caller = [&](unsigned caller_index) {
        try
        {
            auto result = map_parallel_for(64, concurrent, [&](std::size_t index) {
                auto now = active.fetch_add(1) + 1;
                struct Active
                {
                    std::atomic_uint &count;
                    ~Active() { count.fetch_sub(1); }
                } track{active};
                auto previous = peak.load();
                while (previous < now && !peak.compare_exchange_weak(previous, now))
                {
                }
                if (index == 0)
                {
                    entered_callers.fetch_or(1u << caller_index);
                    if (limit > 1)
                        need(wait_until([&] { return entered_callers.load() == 3; }),
                             "Concurrent executor callers failed to overlap within bounded wait");
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                concurrent_done.fetch_add(1);
            });
            need(result.completed == 64 && result.workers <= result.worker_limit,
                 "Concurrent executor lost tasks or exceeded its limit");
        }
        catch (...)
        {
            std::lock_guard lock(concurrent_mutex);
            if (!concurrent_error)
                concurrent_error = std::current_exception();
        }
    };
    {
        std::jthread first([&] { caller(0); });
        std::jthread second([&] { caller(1); });
    }
    if (concurrent_error)
        std::rethrow_exception(concurrent_error);
    need(concurrent_done.load() == 128 && active.load() == 0 && peak.load() <= limit,
         "Concurrent callers exceeded shared active-callback cap");
    if (limit > 1)
        need(peak.load() > 1 && entered_callers.load() == 3,
             "Concurrent executor test did not exercise overlapping callers");
    // Permits a finished caller frees go to the caller that still runs: a long stage that started beside another one
    // must not stay at the few workers it began with. Its jobs end only when every permit works on them.
    if (limit > 1)
    {
        ParallelOptions most = options;
        most.workers = limit - 1;
        std::atomic_uint first_active{}, second_active{};
        std::atomic_bool second_ran{}, grown{true};
        std::jthread first([&] {
            map_parallel_for(limit - 1, most, [&](std::size_t) {
                ++first_active;
                wait_until([&] { return second_ran.load(); });
            });
        });
        need(wait_until([&] { return first_active.load() == limit - 1; }), "First parallel caller did not start");
        map_parallel_for(limit, options, [&](std::size_t) {
            ++second_active;
            second_ran = true;
            if (!wait_until([&] { return second_active.load() == limit; }))
                grown = false;
        });
        first.join();
        need(grown.load(), "A running parallel caller did not take the workers another caller freed");
    }
    // Permits the outer call cannot use go to the call inside its job: with 1 outer job, the inner jobs end only when
    // every permit works on them.
    if (limit > 1)
    {
        std::atomic_uint inner_active{};
        std::atomic_bool spread{true};
        map_parallel_for(1, options, [&](std::size_t) {
            const auto inner = map_parallel_for(limit, options, [&](std::size_t) {
                ++inner_active;
                if (!wait_until([&] { return inner_active.load() == limit; }))
                    spread = false;
            });
            if (inner.nested_serial || inner.completed != limit)
                spread = false;
        });
        need(spread.load(), "A parallel call inside a job left free permits idle");
    }
    // Loops inside sibling jobs count their scratch together: the helpers they add stay inside one declared budget
    // (3 workers' worth here), whatever each loop could use alone.
    if (limit > 5)
    {
        ParallelOptions pair = options, scratch = options;
        pair.workers = 2;
        scratch.memory_budget_bytes = 3 * map_parallel_min_memory;
        scratch.bytes_per_worker = map_parallel_min_memory;
        std::atomic_uint scratch_active{}, scratch_peak{}, scratch_done{};
        map_parallel_for(2, pair, [&](std::size_t) {
            map_parallel_for(32, scratch, [&](std::size_t) {
                const auto now = scratch_active.fetch_add(1) + 1;
                auto previous = scratch_peak.load();
                while (previous < now && !scratch_peak.compare_exchange_weak(previous, now))
                {
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                scratch_active.fetch_sub(1);
                scratch_done.fetch_add(1);
            });
        });
        need(scratch_done.load() == 64 && scratch_peak.load() <= 2 + 3,
             "Parallel calls inside sibling jobs exceeded their shared scratch budget");
    }
    // Occupy every permit, observe a second caller registered at the gate, then
    // cancel it while the holder is still active. The cancelled callback must
    // never run. RAII release/cancel guards make all failure paths join safely.
    std::atomic_bool release_holder{}, holder_started{}, waiting_cancel{}, waiter_finished{};
    std::atomic_uint cancelled_callbacks{};
    std::exception_ptr holder_error, waiter_error;
    ParallelStats waiting_stats;
    std::jthread holder([&] {
        try
        {
            map_parallel_for(limit, options, [&](std::size_t) {
                holder_started.store(true, std::memory_order_release);
                need(wait_until([&] { return release_holder.load(std::memory_order_acquire); }),
                     "Permit holder exceeded bounded test wait");
            });
        }
        catch (...)
        {
            holder_error = std::current_exception();
        }
    });
    struct ReleaseHolder
    {
        std::atomic_bool &flag;
        ~ReleaseHolder() { flag.store(true, std::memory_order_release); }
    } release_on_exit{release_holder};
    need(wait_until([&] { return holder_started.load(std::memory_order_acquire); }), "Permit holder did not start");
    ParallelOptions waiting_options = options;
    waiting_options.cancel = &waiting_cancel;
    std::jthread waiter([&] {
        try
        {
            waiting_stats =
                map_parallel_for(1, waiting_options, [&](std::size_t) { cancelled_callbacks.fetch_add(1); });
        }
        catch (...)
        {
            waiter_error = std::current_exception();
        }
        waiter_finished.store(true, std::memory_order_release);
    });
    struct CancelWaiter
    {
        std::atomic_bool &flag;
        ~CancelWaiter() { flag.store(true, std::memory_order_release); }
    } cancel_on_exit{waiting_cancel};
    need(wait_until([&] {
             auto &resource = gate();
             std::lock_guard lock(resource.mutex);
             return resource.waiting != 0;
         }),
         "Second caller never reached the occupied permit gate");
    waiting_cancel.store(true, std::memory_order_release);
    need(wait_until([&] { return waiter_finished.load(std::memory_order_acquire); }),
         "Cancellation did not interrupt a waiting caller");
    waiter.join();
    release_holder.store(true, std::memory_order_release);
    holder.join();
    if (holder_error)
        std::rethrow_exception(holder_error);
    if (waiter_error)
        std::rethrow_exception(waiter_error);
    need(waiting_stats.cancelled && !waiting_stats.completed && !waiting_stats.workers && !cancelled_callbacks.load(),
         "Cancelled waiting executor dispatched work");
    auto reused = map_parallel_for(8, options, [](std::size_t) {});
    need(reused.completed == 8, "Cancelled waiter leaked a process permit");
    // A call gives back every permit it has no job for while it still runs: its caller's, those of the helpers that
    // ran out of jobs and those of the helpers that never started. Beside the 1 long job of a first caller a second
    // caller gets every other worker, where it would otherwise wait at the gate until that job ends: its jobs end only
    // when all of them run at once, and the long job only when the second caller is through. Every wait is bounded.
    if (limit > 1)
    {
        const auto crew =
            unsigned(std::min<std::size_t>(limit - 1, options.memory_budget_bytes / options.bytes_per_worker));
        std::atomic_uint beside{};
        std::atomic_bool long_job_runs{}, second_done{}, freed{true};
        std::jthread second([&] {
            wait_until([&] { return long_job_runs.load(); });
            map_parallel_for(crew, options, [&](std::size_t) {
                ++beside;
                if (!wait_until([&] { return beside.load() == crew; }))
                    freed = false;
            });
            second_done = true;
        });
        map_parallel_for(limit, options, [&](std::size_t index) {
            if (index)
                return;
            long_job_runs = true;
            if (!wait_until([&] { return second_done.load(); }))
                freed = false;
        });
        second.join();
        need(freed.load(), "A parallel call kept permits it had no job for while another caller waited");
        auto &resource = gate();
        std::lock_guard lock(resource.mutex);
        need(resource.used == 0, "Permits given back early were lost or counted twice");
    }
    options.memory_budget_bytes = map_parallel_max_memory + 1;
    caught = false;
    try
    {
        map_parallel_for(1, options, [](std::size_t) {});
    }
    catch (const std::runtime_error &)
    {
        caught = true;
    }
    need(caught, "Excessive parallel memory budget admitted");
}
}
