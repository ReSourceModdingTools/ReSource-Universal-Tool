#pragma once
#include "job_log.hpp"
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <source_location>
#include <string>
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
