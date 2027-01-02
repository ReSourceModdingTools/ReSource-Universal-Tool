#pragma once
#include "job_log.hpp"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <future>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <source_location>
#include <stop_token>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace rsr
{
std::uint64_t available_physical_memory();
}
namespace rsr::map
{
unsigned map_available_cpus();
// Installed physical memory (GlobalMemoryStatusEx); 0 only if Windows cannot report it.
std::size_t map_physical_memory_bytes();
// Device-derived bounds: workers up to the CPUs this process may run on, scratch up to installed memory.
inline const unsigned map_worker_hard_limit = map_available_cpus();
inline constexpr std::size_t map_parallel_min_memory = 1024 * 1024; // one worker's smallest scratch page
inline const std::size_t map_parallel_max_memory = map_physical_memory_bytes();
// Memory budget of a map stage: the caller's explicit bytes, else the RAM available right now.
inline std::size_t map_memory_budget(std::size_t requested)
{
    if (requested)
        return requested;
    const auto available = rsr::available_physical_memory();
    return available > (std::numeric_limits<std::size_t>::max)() ? (std::numeric_limits<std::size_t>::max)()
                                                                 : static_cast<std::size_t>(available);
}
struct ParallelOptions
{
    unsigned workers{}; // zero selects the bounded affinity-aware default
    std::size_t memory_budget_bytes{64 * 1024 * 1024};
    std::size_t bytes_per_worker{1024 * 1024};
    const std::atomic_bool *cancel{};
    // The picture on the screen waits for this loop. It starts at once with every thread of this process, without a
    // look at the cores other programs have; the other loops of this process give theirs back until it is over. Such a
    // loop takes less time than the account of cores needs to answer.
    bool prompt{};
};
struct ParallelStats
{
    unsigned allowed_cpus{}, worker_limit{}, requested_workers{}, workers{};
    std::size_t jobs{}, completed{};
    bool cancelled{}, nested_serial{}, clamped{};
    double milliseconds{};
};
// CPU availability respects affinity and the inherited worker budget.
// The caller participates in the pool and counts toward that budget.
unsigned map_available_cpus();
// Job indices are unique. Callbacks must write disjoint staged outputs only.
// Caller participates; all helper callbacks finish before return/throw (helpers are persistent pool threads).
// Concurrent callers share a process-local permit cap rather than each spawning a full worker group.
// A call made inside a job runs on the permit its thread already holds and adds helpers only from permits nobody
// holds or waits for, at its start or as soon as they come free: it never waits for a permit and never exceeds the
// cap. It stays on its own thread (nested_serial) while every permit is in use, and while its loop is over sooner
// than a helper can be woken (measured per call site). Its callbacks may therefore run on other threads than the job
// that made the call, like those of any other call. The helpers that such calls add count their scratch
// (bytes_per_worker) together against memory_budget_bytes, because the loops of sibling jobs run at the same time.
// The job log calls a loop by the function it stands in (where), counts its jobs and measures each of them.
ParallelStats map_parallel_for(std::size_t jobs, const ParallelOptions &options,
                               const std::function<void(std::size_t)> &job,
                               const std::source_location &where = std::source_location::current());
// The same loop for jobs that may fail: it reports what a serial loop would. The exception of the lowest failing index
// is rethrown, every job before that index has run, and jobs after it may be skipped.
ParallelStats map_parallel_for_ordered(std::size_t jobs, const ParallelOptions &options,
                                       const std::function<void(std::size_t)> &job,
                                       const std::source_location &where = std::source_location::current());
// fn(item) for every item of a range (a container of any kind, also a map or a set), side by side on the shared pool.
template <class Items, class F>
void map_parallel_each(Items &&items, F &&fn, bool prompt = false,
                       const std::source_location &where = std::source_location::current())
{
    std::vector<decltype(&*items.begin())> all;
    for (auto &item : items)
        all.push_back(&item);
    ParallelOptions options;
    options.memory_budget_bytes = map_parallel_max_memory; // what the items need is their caller's to count
    options.bytes_per_worker = 1;
    options.prompt = prompt;
    map_parallel_for(all.size(), options, [&](std::size_t at) { fn(*all[at]); }, where);
}
// Hands one job to the shared pool and returns. It starts as soon as there is a permit for it (prompt: at once), and a
// loop inside it takes helpers like one inside any other job. The job reports its own failures: an exception that
// leaves it is only traced. background: it runs below normal priority, so that the window keeps its core.
void map_parallel_post(std::function<void()> job, bool prompt = false, bool background = false);
// Posted jobs that end before their owner does: the destructor waits for them. What they work on is declared before.
class PostedJobs
{
    struct State
    {
        std::mutex mutex;
        std::condition_variable ended;
        std::size_t open{};
    };
    std::shared_ptr<State> state_ = std::make_shared<State>();

  public:
    PostedJobs() = default;
    ~PostedJobs() { wait(); }
    PostedJobs(const PostedJobs &) = delete;
    PostedJobs &operator=(const PostedJobs &) = delete;
    void post(std::function<void()> job, bool prompt = false, bool background = false);
    void wait();
    std::size_t open() const; // posted and not ended yet
};
// A queue whose owner decides what runs next (by priority, newest first, only while there is room for results). The
// owner keeps the jobs and says how many of them could start (ready); each turn on the shared pool asks it for 1 job
// (take, empty: none). No thread belongs to the queue, and a core goes back after every job.
class PoolQueue
{
  public:
    using Job = std::function<void()>;
    // limit: jobs of this queue at the same time, for what something else than the processor bounds (0: none).
    explicit PoolQueue(std::function<Job()> take, bool background = false, std::size_t limit = 0);
    ~PoolQueue() { close(); }
    PoolQueue(const PoolQueue &) = delete;
    PoolQueue &operator=(const PoolQueue &) = delete;
    // To be called whenever that number changed, also by take. May be called with the owner's lock held. prompt: one
    // more turn that waits for no other job.
    void ready(std::size_t jobs, bool prompt = false);
    void limit(std::size_t jobs);
    // Nothing starts any more; returns when the jobs that run have ended.
    void close();
    std::size_t running() const;

  private:
    struct State;
    static void pump(const std::shared_ptr<State> &state, bool prompt);
    static void turn(const std::shared_ptr<State> &state);
    std::shared_ptr<State> state_;
};
// The thread that draws the window calls this once; the loops it starts are prompt where they ask for it.
void map_drawing_thread();
bool map_on_drawing_thread();
// Gives the permit of this thread to others while it only waits (for memory, a file, a program), and takes it back
// after that. Does nothing outside a job.
class PermitPause
{
    bool paused_{};

  public:
    PermitPause();
    ~PermitPause();
    PermitPause(const PermitPause &) = delete;
    PermitPause &operator=(const PermitPause &) = delete;
};
// Waits for the result of another thread; a job lends its permit to others meanwhile.
template <class Future> void map_wait(const Future &future)
{
    if (!future.valid() || future.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
        return;
    const PermitPause pause;
    future.wait();
}
template <class Future, class Rep, class Period>
std::future_status map_wait(const Future &future, const std::chrono::duration<Rep, Period> &duration)
{
    const auto now = future.wait_for(std::chrono::seconds(0));
    if (now != std::future_status::timeout || duration <= duration.zero())
        return now;
    const PermitPause pause;
    return future.wait_for(duration);
}
template <class T> class SharedTask;
// The result of map_async. Like the future of std::async: get() gives the result or throws what the job threw, and the
// end of its last owner waits until the job and all it holds are gone. A job that waits for it lends its permit.
template <class T> class Task
{
  protected:
    struct State
    {
        std::shared_future<T> shared; // set by share()
        std::future<T> result;
        PostedJobs posted;
    };
    std::shared_ptr<State> state_;
    friend class SharedTask<T>;

  public:
    Task() = default;
    // job gives the result; empty: somebody else does.
    Task(std::future<T> result, std::function<void()> job, bool at_once = true) : state_(std::make_shared<State>())
    {
        state_->result = std::move(result);
        if (job)
            state_->posted.post(std::move(job), at_once);
    }
    Task(Task &&) noexcept = default;
    Task &operator=(Task &&) noexcept = default;
    bool valid() const { return state_ && state_->result.valid(); }
    void wait() const { map_wait(state_->result); }
    template <class Rep, class Period>
    std::future_status wait_for(const std::chrono::duration<Rep, Period> &duration) const
    {
        return map_wait(state_->result, duration);
    }
    T get()
    {
        const auto last = std::move(state_);
        if (!last)
            throw std::future_error(std::future_errc::no_state);
        map_wait(last->result);
        return last->result.get();
    }
    SharedTask<T> share() { return SharedTask<T>(std::move(*this)); }
};
// The same result for several owners.
template <class T> class SharedTask
{
    std::shared_ptr<typename Task<T>::State> state_;

  public:
    SharedTask() = default;
    SharedTask(Task<T> &&task) : state_(std::move(task.state_))
    {
        if (state_)
            state_->shared = state_->result.share();
    }
    bool valid() const { return state_ && state_->shared.valid(); }
    void wait() const { map_wait(state_->shared); }
    template <class Rep, class Period>
    std::future_status wait_for(const std::chrono::duration<Rep, Period> &duration) const
    {
        return map_wait(state_->shared, duration);
    }
    decltype(auto) get() const
    {
        if (!state_)
            throw std::future_error(std::future_errc::no_state);
        map_wait(state_->shared);
        return state_->shared.get();
    }
};
template <bool at_once, class F, class... Args> auto map_start(F &&fn, Args &&...args)
{
    using T = std::invoke_result_t<std::decay_t<F>, std::decay_t<Args>...>;
    struct Call
    {
        std::optional<std::tuple<std::decay_t<F>, std::decay_t<Args>...>> work;
        std::promise<T> result;
    };
    auto call = std::make_shared<Call>();
    call->work.emplace(std::forward<F>(fn), std::forward<Args>(args)...);
    auto result = call->result.get_future();
    return Task<T>(
        std::move(result),
        [call = std::move(call)] {
            const auto run = [&]() -> T {
                return std::apply(
                    [](auto &&f, auto &&...a) -> T {
                        return std::invoke(std::forward<decltype(f)>(f), std::forward<decltype(a)>(a)...);
                    },
                    std::move(*call->work));
            };
            try
            {
                if constexpr (std::is_void_v<T>)
                {
                    run();
                    call->work.reset();
                    call->result.set_value();
                }
                else if constexpr (std::is_reference_v<T>)
                {
                    auto &made = run();
                    call->work.reset();
                    call->result.set_value(made);
                }
                else
                {
                    T made = run();
                    call->work.reset();
                    call->result.set_value(std::move(made));
                }
            }
            catch (...)
            {
                const auto error = std::current_exception();
                call->work.reset();
                call->result.set_exception(error);
            }
        },
        at_once);
}
// Runs fn(args...) on the shared pool and returns its result later; it starts at once. What it holds is gone before
// the result is there.
template <class F, class... Args> auto map_async(F &&fn, Args &&...args)
{
    return map_start<true>(std::forward<F>(fn), std::forward<Args>(args)...);
}
// The same for 1 of many: it starts when a core is free for it.
template <class F, class... Args> auto map_async_later(F &&fn, Args &&...args)
{
    return map_start<false>(std::forward<F>(fn), std::forward<Args>(args)...);
}
// A thread of the shared pool for 1 job that starts at once: joinable, join and detach as with std::thread, but its end
// waits for the job. What the job holds is gone before join returns.
class Worker
{
    std::shared_future<void> ended_;

  public:
    Worker() = default;
    template <class F, class... Args>
        requires(!std::is_same_v<std::decay_t<F>, Worker>)
    explicit Worker(F &&fn, Args &&...args)
    {
        struct Call
        {
            std::optional<std::tuple<std::decay_t<F>, std::decay_t<Args>...>> work;
            std::promise<void> ended;
            ~Call()
            {
                work.reset();
                ended.set_value();
            }
        };
        auto call = std::make_unique<Call>();
        call->work.emplace(std::forward<F>(fn), std::forward<Args>(args)...);
        ended_ = call->ended.get_future().share();
        map_parallel_post(
            [held = std::make_shared<std::unique_ptr<Call>>(std::move(call))] {
                const auto own = std::move(*held);
                std::apply([](auto &&f, auto &&...a) { std::invoke(std::forward<decltype(f)>(f), std::forward<decltype(a)>(a)...); },
                           std::move(*own->work));
            },
            true);
    }
    Worker(Worker &&) noexcept = default;
    Worker &operator=(Worker &&other) noexcept
    {
        if (this != &other)
        {
            join();
            ended_ = std::move(other.ended_);
        }
        return *this;
    }
    ~Worker() { join(); }
    bool joinable() const { return ended_.valid(); }
    bool ended() const
    {
        return !ended_.valid() || ended_.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
    }
    void join()
    {
        map_wait(ended_);
        ended_ = {};
    }
    void detach() { ended_ = {}; }
};
// The same with a stop token, as std::jthread: its end asks the job to stop.
class StopWorker
{
    std::stop_source stop_{std::nostopstate};
    Worker worker_;

  public:
    StopWorker() = default;
    template <class F, class... Args>
        requires(!std::is_same_v<std::decay_t<F>, StopWorker>)
    explicit StopWorker(F &&fn, Args &&...args) : stop_(std::stop_source{})
    {
        if constexpr (std::is_invocable_v<std::decay_t<F>, std::stop_token, std::decay_t<Args>...>)
            worker_ = Worker(std::forward<F>(fn), stop_.get_token(), std::forward<Args>(args)...);
        else
            worker_ = Worker(std::forward<F>(fn), std::forward<Args>(args)...);
    }
    StopWorker(StopWorker &&) noexcept = default;
    StopWorker &operator=(StopWorker &&other) noexcept
    {
        if (this != &other)
        {
            stop_.request_stop();
            worker_ = std::move(other.worker_);
            stop_ = std::move(other.stop_);
        }
        return *this;
    }
    ~StopWorker() { stop_.request_stop(); }
    bool joinable() const { return worker_.joinable(); }
    bool ended() const { return worker_.ended(); }
    void join() { worker_.join(); }
    void detach()
    {
        worker_.detach();
        stop_ = std::stop_source{std::nostopstate};
    }
    bool request_stop() { return stop_.request_stop(); }
    std::stop_token get_stop_token() const { return stop_.get_token(); }
};
void merge_parallel_stats(ParallelStats &total, const ParallelStats &stage);
// One measured part of a stage. cpu_ms is the CPU time of the whole process (every thread) in that time, so
// cpu_ms / ms is the average number of busy cores. calls: how many runs of the part the entry sums.
struct PhaseTiming
{
    std::string name;
    double ms{}, cpu_ms{};
    std::size_t calls{1};
    std::size_t memory{}, peak_memory{}; // committed bytes of this process when the phase ended, and the most until then
    std::vector<PhaseTiming> parts; // what the phase consists of, where that was measured
};
// Kernel plus user CPU time this process has used so far, in milliseconds; 0 when the system cannot report it.
double map_process_cpu_ms();
// Committed bytes of this process now and the most it had so far; 0 when the system cannot report it.
struct ProcessMemory
{
    std::size_t now{}, peak{};
};
ProcessMemory map_process_memory();
// Adds a timing to the entry of the same name (time, CPU time, calls and parts summed) or appends it.
void add_phase_timing(std::vector<PhaseTiming> &total, const PhaseTiming &timing);
// Times consecutive phases: a mark appends the time since the previous mark (or since the clock was made) under
// the given name and returns that entry, which is valid until the next mark.
struct PhaseClock
{
    std::vector<PhaseTiming> &phases;
    std::chrono::steady_clock::time_point last = std::chrono::steady_clock::now();
    double cpu = map_process_cpu_ms();
    PhaseTiming &mark(std::string name)
    {
        const auto now = std::chrono::steady_clock::now();
        const double used = map_process_cpu_ms();
        PhaseTiming timing;
        timing.name = std::move(name);
        timing.ms = std::chrono::duration<double, std::milli>(now - last).count();
        timing.cpu_ms = used - cpu;
        const auto memory = map_process_memory();
        timing.memory = memory.now;
        timing.peak_memory = memory.peak;
        rsr::job_log::part(timing.name, timing.ms);
        phases.push_back(std::move(timing));
        last = now;
        cpu = used;
        return phases.back();
    }
};
void test_map_parallel();
}
