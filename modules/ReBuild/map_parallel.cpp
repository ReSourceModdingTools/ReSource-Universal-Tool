// Original bounded CPU task execution for the authoring/compiler pipeline.
#include "foundation/part_version.hpp"
#include "foundation/map_parallel.hpp"
#include "foundation/load_trace.hpp"
#include "foundation/resource_pool.hpp"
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

RUT_ASIDE_FROM_PARTS(map_parallel);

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
    unsigned prompt{};                    // permits taken at the start because the picture waits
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
    // The share of this process in the cores of the PC (hold_cores). Callers always run; helpers stay inside it.
    unsigned cores{};
    bool asking{}, watched{};
    unsigned prompt{}; // permits of the loops the picture waits for, whatever the share is
    // Helpers that loops inside jobs could use while no permit is free: they are no members, so they count here.
    std::atomic<std::size_t> nested_wanted{};
    std::condition_variable busy; // wakes the thread that keeps the share up to date
    std::chrono::steady_clock::time_point asked{};
};
// Gate mutex held: the permits there are now.
unsigned permits(const Gate &g, unsigned limit)
{
    return std::min(limit, std::max({1u, g.cores, g.prompt}));
}
unsigned free_permits(const Gate &g, unsigned limit)
{
    const auto all = permits(g, limit);
    return g.used < all ? all - g.used : 0u;
}
// Gate mutex held, after `used` or `waiting` changed.
void count_idle(Gate &g, unsigned limit)
{
    const auto busy = g.used + g.waiting, all = permits(g, limit);
    g.idle.store(busy < all ? all - busy : 0u, std::memory_order_relaxed);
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
    while (g.used + g.waiting < permits(g, limit))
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
    g.contested.store(g.waiting || g.used > permits(g, limit) || smaller_member(g, most), std::memory_order_relaxed);
    count_idle(g, limit);
}
std::atomic<unsigned (*)(unsigned)> core_account{hold_cores}; // its test gives every core, whatever else runs
// Asks the account of this PC for as many cores as the running calls can use, and `more` for a call about to start.
// The gate is open meanwhile, because other programs may hold the account.
void ask_for_cores(Gate &g, std::unique_lock<std::mutex> &lock, unsigned limit, unsigned more = 0)
{
    std::size_t wanted =
        std::size_t(g.used) + g.waiting + more + g.nested_wanted.load(std::memory_order_relaxed);
    for (const auto *m : g.members)
        if (m->held < m->wanted && m->hungry())
            wanted += m->wanted - m->held;
    g.asking = true;
    lock.unlock();
    const auto have = core_account.load()(unsigned(std::min<std::size_t>(wanted, limit)));
    lock.lock();
    g.asking = false;
    g.cores = have;
    g.asked = std::chrono::steady_clock::now();
    share_permits(g, limit);
    g.changed.notify_all();
}
// Keeps the share of this process up to date while calls run: more as soon as there are any, none
// soon after the last call.
void watch_cores(Gate &g, unsigned limit)
{
    std::unique_lock lock(g.mutex);
    for (;;)
    {
        g.busy.wait(lock, [&] { return g.used || g.waiting || g.cores; });
        g.changed.wait_for(lock, cores_ask_again, [] { return false; });
        if (!g.asking)
            ask_for_cores(g, lock, limit);
    }
}
// Gate mutex held. Starts that thread with the first call that can use more than 1 core.
void start_watch(Gate &g)
{
    if (!g.watched)
    {
        std::thread([&g] {
#ifdef _WIN32
            SetThreadDescription(GetCurrentThread(), L"rut-cores");
#endif
            watch_cores(g, map_worker_hard_limit);
        }).detach();
        g.watched = true;
    }
    g.busy.notify_one();
}
// A loop inside a job that runs on 1 thread because no permit is free tells the account so, or this process would only
// ever ask for as many cores as it has outer jobs.
struct NestedWant
{
    Gate &gate;
    std::size_t helpers{};
    ~NestedWant() { drop(); }
    void drop()
    {
        if (helpers)
            gate.nested_wanted.fetch_sub(helpers, std::memory_order_relaxed);
        helpers = 0;
    }
    void ask(std::size_t more, unsigned limit)
    {
        helpers = more;
        gate.nested_wanted.fetch_add(more, std::memory_order_relaxed);
        std::unique_lock lock(gate.mutex);
        if (!gate.asking && std::chrono::steady_clock::now() - gate.asked >= cores_ask_again)
            ask_for_cores(gate, lock, limit);
        start_watch(gate);
    }
};
thread_local bool drawing_thread{};
thread_local unsigned paused_permits{}; // this thread has given its permit to others for now
}
PermitPause::PermitPause()
{
    if (!parallel_depth || paused_permits)
        return;
    auto &g = gate();
    {
        std::lock_guard lock(g.mutex);
        if (!g.used)
            return;
        --g.used;
        share_permits(g, map_worker_hard_limit);
    }
    g.changed.notify_all();
    paused_ = true;
    ++paused_permits;
}
PermitPause::~PermitPause()
{
    if (!paused_)
        return;
    --paused_permits;
    auto &g = gate();
    std::lock_guard lock(g.mutex);
    ++g.used; // never waits: a helper beyond the limit leaves after its job
    share_permits(g, map_worker_hard_limit);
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
            if (first < look || desired < 2 || jobs - first < 2 ||
                (!options.prompt && !g.idle.load(std::memory_order_relaxed)) ||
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
        NestedWant want{g};
        const auto next_job = [&] {
            job(first++);
            // The clock is read after 1, 2, 4... jobs here as well.
            if (!want.helpers && desired > 1 && std::has_single_bit(first) && jobs - first > 1 &&
                std::chrono::steady_clock::now() - began >= HelperPool::get().handoff())
                want.ask(std::min<std::size_t>(desired, jobs - first) - 1, stats.worker_limit);
        };
        for (;;)
        {
            while (first < jobs && !cancelled(options) && !engage())
                next_job();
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
                const auto all = permits(g, stats.worker_limit);
                const std::size_t spare = options.prompt ? stats.worker_limit - std::min(stats.worker_limit, g.prompt)
                                          : busy < all   ? all - busy
                                                         : 0u;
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
                    if (options.prompt)
                        g.prompt += member.prompt = extra;
                    want.drop();
                    g.nested_scratch.store(scratch + extra * member.scratch, std::memory_order_relaxed);
                    count_idle(g, stats.worker_limit);
                    break;
                }
                count_idle(g, stats.worker_limit);
            }
            if (!cancelled(options))
                next_job(); // another call took the permits meanwhile
        }
    }
    else
    {
        std::unique_lock lock(g.mutex);
        if (!options.prompt && g.used >= stats.worker_limit)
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
        if (desired > 1 && !options.prompt)
        {
            g.changed.wait(lock, [&] { return !g.asking; });
            if (free_permits(g, stats.worker_limit) < desired &&
                (!g.cores || std::chrono::steady_clock::now() - g.asked >= cores_ask_again))
                ask_for_cores(g, lock, stats.worker_limit, desired);
        }
        if (desired > 1)
            start_watch(g);
        member.held = std::clamp(options.prompt ? stats.worker_limit - std::min(stats.worker_limit, g.prompt)
                                                : free_permits(g, stats.worker_limit),
                                 1u, desired);
        if (options.prompt)
        {
            g.prompt += member.prompt = member.held;
            g.contested.store(true, std::memory_order_relaxed); // the helpers of other loops look after their job
        }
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
                gate.prompt -= member.prompt;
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
            if (g.used <= permits(g, stats.worker_limit) && g.waiting <= free_permits(g, stats.worker_limit) &&
                !smaller_member(g, member.held))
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
            const rsr::job_log::Bind bound(place, where);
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
                if (helper && !member.prompt && g.contested.load(std::memory_order_relaxed) && leave(slot))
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
        std::optional<rsr::job_log::Waited> waited; // from the end of the caller's own work until the last helper is done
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
        if (desired > 1 && measures)
            waited.emplace("result", "the last jobs of the loop", where);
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
namespace
{
// A pool thread is back at its own priority after a job, whatever the job set.
struct JobPriority
{
#ifdef _WIN32
    const int before = GetThreadPriority(GetCurrentThread());
    explicit JobPriority(bool background)
    {
        if (background)
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    }
    ~JobPriority() { SetThreadPriority(GetCurrentThread(), before); }
#else
    explicit JobPriority(bool) {}
#endif
};
} // namespace
void map_parallel_post(std::function<void()> job, bool prompt, bool background)
{
    if (!job)
        throw std::runtime_error("Parallel task function is missing");
    struct Posted
    {
        HelperBatch batch;
        std::function<void()> work;
    };
    const auto posted = std::make_shared<Posted>();
    posted->work = [job = std::move(job), prompt, background, place = rsr::job_log::here] {
        const rsr::job_log::Bind bound(place);
        ParallelOptions options;
        options.prompt = prompt;
        try
        {
            map_parallel_for(1, options, [&](std::size_t) {
                const JobPriority priority(background);
                job();
            });
        }
        catch (const std::exception &e)
        {
            rsr::load_trace(std::string("A posted job failed: ") + e.what());
        }
        catch (...)
        {
            rsr::load_trace("A posted job failed");
        }
        HelperPool::get().retire(1);
    };
    posted->batch.work = &posted->work;
    HelperPool::get().post({posted, &posted->batch}, 1);
}
void PostedJobs::post(std::function<void()> job, bool prompt, bool background)
{
    struct End
    {
        std::shared_ptr<State> state;
        ~End()
        {
            if (!state)
                return;
            std::lock_guard lock(state->mutex);
            if (!--state->open)
                state->ended.notify_all();
        }
    };
    {
        std::lock_guard lock(state_->mutex);
        ++state_->open;
    }
    auto end = std::make_shared<End>(state_);
    map_parallel_post(
        [job = std::move(job), end = std::move(end)]() mutable {
            const auto last = std::move(end);
            const auto work = std::move(job); // what it holds goes before the owner hears of the end
            work();
        },
        prompt, background);
}
void PostedJobs::wait()
{
    std::unique_lock lock(state_->mutex);
    if (!state_->open)
        return;
    lock.unlock(); // never held while the pool is asked for anything
    const PermitPause pause;
    lock.lock();
    state_->ended.wait(lock, [&] { return !state_->open; });
}
std::size_t PostedJobs::open() const
{
    std::lock_guard lock(state_->mutex);
    return state_->open;
}
struct PoolQueue::State
{
    std::function<Job()> take;
    bool background{};
    std::mutex mutex;
    std::condition_variable ended;
    std::size_t limit{};
    std::size_t wanted{};                 // jobs that could start, as the owner said last
    std::size_t asked{}, prompt_asked{};  // turns posted and not begun
    std::size_t running{};                // turns begun and not ended
    std::uint64_t told{};
    bool closed{};
};
PoolQueue::PoolQueue(std::function<Job()> take, bool background, std::size_t limit) : state_(std::make_shared<State>())
{
    state_->take = std::move(take);
    state_->background = background;
    state_->limit = limit;
}
void PoolQueue::pump(const std::shared_ptr<State> &state, bool prompt)
{
    std::size_t turns = 0;
    {
        std::lock_guard lock(state->mutex);
        if (state->closed || !state->wanted)
            return;
        const auto taken = state->asked + state->running;
        const auto room = !state->limit ? SIZE_MAX : state->limit - std::min(state->limit, taken);
        const std::size_t cpus = map_available_cpus(); // more turns than that cannot begin at once: later ones follow
        const auto most = std::min(state->wanted, cpus);
        turns = std::min(room, most - std::min(most, state->asked));
        if (prompt && state->wanted && !turns && room && state->prompt_asked < cpus)
            turns = 1;
        prompt = prompt && turns;
        state->asked += turns;
        state->prompt_asked += prompt;
    }
    for (std::size_t i = 0; i < turns; ++i)
    {
        const bool first = prompt && !i;
        try
        {
            map_parallel_post(
                [state, first] {
                    {
                        std::lock_guard lock(state->mutex);
                        --state->asked;
                        state->prompt_asked -= first;
                        if (state->closed)
                            return;
                        ++state->running;
                    }
                    turn(state);
                },
                first, state->background);
        }
        catch (...)
        {
            std::lock_guard lock(state->mutex);
            state->asked -= turns - i;
            state->prompt_asked -= first;
            throw;
        }
    }
}
void PoolQueue::turn(const std::shared_ptr<State> &state)
{
    struct End
    {
        const std::shared_ptr<State> &state;
        ~End()
        {
            {
                std::lock_guard lock(state->mutex);
                --state->running;
                if (state->closed && !state->running)
                    state->ended.notify_all();
            }
            try
            {
                pump(state, false);
            }
            catch (const std::exception &e)
            {
                rsr::load_trace(std::string("A queue could not ask for its next job: ") + e.what());
            }
        }
    } end{state};
    std::uint64_t told;
    {
        std::lock_guard lock(state->mutex);
        told = state->told;
    }
    if (const Job job = state->take())
        job();
    else
    {
        std::lock_guard lock(state->mutex);
        if (told == state->told)
            state->wanted = 0;
    }
}
void PoolQueue::ready(std::size_t jobs, bool prompt)
{
    {
        std::lock_guard lock(state_->mutex);
        state_->wanted = jobs;
        ++state_->told;
    }
    pump(state_, prompt);
}
void PoolQueue::limit(std::size_t jobs)
{
    {
        std::lock_guard lock(state_->mutex);
        state_->limit = jobs;
    }
    pump(state_, false);
}
void PoolQueue::close()
{
    {
        std::lock_guard lock(state_->mutex);
        state_->closed = true;
        if (!state_->running)
            return;
    }
    const PermitPause pause;
    std::unique_lock lock(state_->mutex);
    state_->ended.wait(lock, [&] { return !state_->running; });
}
std::size_t PoolQueue::running() const
{
    std::lock_guard lock(state_->mutex);
    return state_->running;
}
void map_drawing_thread() { drawing_thread = true; }
bool map_on_drawing_thread() { return drawing_thread; }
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
    // A program that a test started uses the account of that test, never the one of this PC's work.
    {
        std::wstring before(32768, L'\0');
        before.resize(GetEnvironmentVariableW(L"RUT_ACCOUNT", before.data(), DWORD(before.size())));
        SetEnvironmentVariableW(L"RUT_ACCOUNT", nullptr);
        const auto shared = core_account_name();
        SetEnvironmentVariableW(L"RUT_ACCOUNT", L"-test-1");
        const auto own = core_account_name();
        SetEnvironmentVariableW(L"RUT_ACCOUNT", before.empty() ? nullptr : before.c_str());
        need(shared == L"Local\\rut-cores-1" && own == shared + L"-test-1", "RUT_ACCOUNT does not name the account of cores");
    }
    test_core_account();
    // What the loops do with the cores they have is checked here, not how many the PC has left at this moment.
    struct EveryCore
    {
        EveryCore() { core_account = [](unsigned wanted) { return wanted; }; }
        ~EveryCore() { core_account = hold_cores; }
    } every_core;
    // Results and threads of the shared pool: each starts at once, also when all wait for each other.
    {
        const auto many = map_available_cpus() + 3;
        std::atomic<unsigned> begun{};
        std::vector<Task<unsigned>> jobs;
        for (unsigned n = 0; n < many; ++n)
            jobs.push_back(map_async([&, n] {
                ++begun;
                while (begun < many)
                    std::this_thread::yield();
                return n;
            }));
        for (unsigned n = 0; n < many; ++n)
            need(jobs[n].get() == n && !jobs[n].valid(), "a job of map_async gave another result");

        auto held = std::make_shared<int>(7);
        const std::weak_ptr<int> seen = held;
        auto gone = map_async([held = std::move(held)] { return *held; }).share();
        gone.wait();
        need(seen.expired() && gone.get() == 7 && gone.get() == 7, "a job of map_async holds its data after its result");

        auto failed = map_async_later([]() -> int { throw std::runtime_error("meant"); });
        bool threw = false;
        try
        {
            failed.get();
        }
        catch (const std::runtime_error &e)
        {
            threw = std::string_view(e.what()) == "meant";
        }
        need(threw, "the error of a job of map_async is lost");

        std::atomic<bool> ended{};
        {
            const auto left = map_async([&] {
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
                ended = true;
            });
        }
        need(ended, "a Task ended before its job");
        ended = false;
        {
            const StopWorker worker([&](std::stop_token stop) {
                while (!stop.stop_requested())
                    std::this_thread::yield();
                ended = true;
            });
        }
        need(ended, "a StopWorker ended without its job");
        Worker worker([](std::atomic<bool> &to) { to = false; }, std::ref(ended));
        need(worker.joinable(), "a Worker has no job");
        worker.join();
        need(!worker.joinable() && worker.ended() && !ended, "join returned before the job of a Worker");
    }
#ifdef _WIN32
    // A job that changes the priority of its thread leaves no trace for the next one.
    for (int n = 0; n < 8; ++n)
    {
        map_async([] { SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST); }).get();
        need(map_async([] { return GetThreadPriority(GetCurrentThread()); }).get() == THREAD_PRIORITY_NORMAL,
             "a job left its priority to the next one");
    }
#endif
    // 1 job with a large loop inside: the account gives only as many cores as are asked for, so the inner loop has to
    // ask as well. Waits first until the process has given back every core of earlier loops.
    if (map_available_cpus() > 1)
    {
        auto &g = gate();
        const auto until = [](const auto &done) {
            const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            while (!done() && std::chrono::steady_clock::now() < limit)
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            return done();
        };
        const auto alone = [&] {
            return until([&] {
                std::lock_guard lock(g.mutex);
                return !g.cores && !g.used;
            });
        };
        const auto inner = [&](bool &together) {
            std::atomic_uint active{}, peak{};
            map_parallel_for(4096, {}, [&](std::size_t) {
                const auto now = ++active;
                for (auto most = peak.load(); now > most && !peak.compare_exchange_weak(most, now);)
                    ;
                if (peak.load() < 2)
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                --active;
            });
            together = peak.load() > 1;
        };
        bool together = false;
        need(alone(), "The cores of finished loops were not given back");
        map_parallel_for(1, {}, [&](std::size_t) { inner(together); });
        need(together, "A loop inside a single job never asked for cores and ran on 1 thread");
        need(alone(), "The cores a loop inside a job asked for were not given back");
        need(!g.nested_wanted.load(), "A finished loop inside a job still asks for cores");
        // Posted jobs: all run, a loop inside one spreads, and their owner waits for them.
        std::atomic_uint ran{};
        together = false;
        {
            PostedJobs posted;
            posted.post([&] { inner(together); });
            for (unsigned i = 0; i < 100; ++i)
                posted.post([&] { ++ran; });
            posted.post([] { throw std::runtime_error("expected"); });
        }
        need(ran.load() == 100 && together, "A posted job was lost or its loop ran on 1 thread");
        // The picture on the screen never waits behind other work, not even when every permit is taken.
        {
            const unsigned all = map_available_cpus();
            std::atomic_uint held{};
            std::atomic_bool release{};
            std::jthread other([&] {
                map_parallel_for(all, {}, [&](std::size_t) {
                    ++held;
                    while (!release.load())
                        std::this_thread::sleep_for(std::chrono::milliseconds(1));
                });
            });
            const bool full = until([&] { return held.load() == all; });
            ParallelOptions prompt;
            prompt.prompt = true;
            std::atomic_uint joined{};
            std::atomic_bool picture{};
            std::jthread drawing([&] {
                const auto stats = map_parallel_for(64, prompt, [&](std::size_t) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(2));
                });
                joined = stats.workers;
                picture = true;
            });
            const bool drawn = until([&] { return picture.load(); });
            release = true;
            drawing.join();
            other.join();
            need(full && drawn && joined.load() > 1, "A loop the picture waits for stood behind other work");
        }
        need(alone() && !g.prompt, "Permits of a loop the picture waited for were lost");
    }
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
    std::atomic_bool release_holder{}, waiting_cancel{}, waiter_finished{};
    std::atomic_uint holders{}; // a caller that comes before all of them run finds a free permit and never waits
    std::atomic_uint cancelled_callbacks{};
    std::exception_ptr holder_error, waiter_error;
    ParallelStats waiting_stats;
    std::jthread holder([&] {
        try
        {
            map_parallel_for(limit, options, [&](std::size_t) {
                holders.fetch_add(1, std::memory_order_release);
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
    need(wait_until([&] { return holders.load(std::memory_order_acquire) == limit; }), "Permit holder did not start");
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
    // A queue takes its jobs 1 by 1 in the order its owner decides, never more at once than its limit, asks again only
    // after the owner said so, leaves the threads at the priority it found, and its end waits for what runs and starts
    // nothing more.
    if (limit > 1)
    {
        std::mutex mutex;
        std::vector<int> line, done;
        std::atomic_uint now{}, most{}, empty{}, wrong_priority{};
        const auto take = [&]() -> PoolQueue::Job {
            std::lock_guard lock(mutex);
            if (line.empty())
            {
                ++empty;
                return {};
            }
            const int job = line.back(); // the newest first
            line.pop_back();
            return [&, job] {
                const unsigned at = ++now;
                for (unsigned seen = most.load(); seen < at && !most.compare_exchange_weak(seen, at);)
                    ;
#ifdef _WIN32
                wrong_priority += GetThreadPriority(GetCurrentThread()) != THREAD_PRIORITY_BELOW_NORMAL;
#endif
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                --now;
                std::lock_guard done_lock(mutex);
                done.push_back(job);
            };
        };
        const auto finished = [&](std::size_t count) {
            return wait_until([&] {
                std::lock_guard lock(mutex);
                return done.size() == count;
            });
        };
        {
            PoolQueue queue(take, true, 1);
            {
                std::lock_guard lock(mutex);
                for (int i = 0; i < 64; ++i)
                    line.push_back(i);
                queue.ready(line.size()); // with the owner's lock held
            }
            need(finished(64), "A queue left jobs undone");
            need(most.load() == 1 && std::is_sorted(done.rbegin(), done.rend()),
                 "A queue of 1 job at a time did not keep its owner's order");
            need(wait_until([&] { return queue.running() == 0; }) && empty.load() <= 2,
                 "A queue went on asking without jobs");
            most = 0;
            queue.limit(2);
            {
                std::lock_guard lock(mutex);
                done.clear();
                for (int i = 0; i < 64; ++i)
                    line.push_back(i);
            }
            queue.ready(64, true);
            need(finished(64) && most.load() <= 2, "A queue passed its limit");
            need(!wrong_priority.load(), "A background queue ran at the window's priority");
        }
        std::atomic_bool started{}, go_on{};
        std::atomic_uint ran{};
        PoolQueue closing([&]() -> PoolQueue::Job {
            return [&] {
                ++ran;
                started = true;
                wait_until([&] { return go_on.load(); });
            };
        }, false, 1);
        closing.ready(1000);
        need(wait_until([&] { return started.load(); }), "A queue did not start its first job");
        std::jthread release([&] {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            go_on = true;
        });
        closing.close();
        need(go_on.load() && ran.load() == 1 && !closing.running(), "The end of a queue left a job or began another");
        closing.ready(1000, true);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        need(ran.load() == 1, "A closed queue began a job");
        // Every thread of the pool is back at its own priority.
        std::atomic_uint low{};
        map_parallel_for(limit, options, [&](std::size_t) {
#ifdef _WIN32
            low += GetThreadPriority(GetCurrentThread()) != THREAD_PRIORITY_NORMAL;
#endif
        });
        need(!low.load(), "A background job left its thread below normal priority");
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
