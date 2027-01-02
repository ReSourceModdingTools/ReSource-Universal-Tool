#pragma once
// The log of RUT's native jobs: the same <workspace>/logs/<job>/job.log and status.json that the Python workers write
// (foundation/scripts/rut_job_log.py), shown by the same view (engine/ui_job_log.cpp).
//
//   rsr::job_log::run("atlas", "build " + name, &cancel, [&] {       // the job; its error is logged and thrown on
//       rsr::job_log::step("Read images", paths.size());
//       for (const auto &path : paths)
//           rsr::job_log::item("texture", path_text(path), [&] { read(path); });
//   });
//
// A module only names its job, steps and items; without a job every call here does nothing, so shared code may report
// wherever it runs. A job inside another belongs to the outer one. A log is only kept for work that has an item, fails
// or takes longer than 2 looks. In a program that a worker started the lines go to the log of that worker's job.
// Loops of map_parallel_for report themselves by counter: nothing is written per pass.
// While nothing else writes a line, the log says every few seconds what is at work and how many are ready. Everything is
// measured: steps, items, passes of loops, parts and programs. A job ends with a table per type, also as times.json: how
// many, average, standard deviation, and how far each of the slowest is above the average of its type.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <source_location>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rsr::job_log
{
struct Core; // 1 job
struct Seat; // what 1 thread does for a job
struct Pulse; // when a job moved last, for the jobs that wait for it
struct Place // where a thread works: the job, and the item everything in it belongs to
{
    Core *job = nullptr;
    std::uint64_t item = 0;
};
inline thread_local Place here;

// How the user stops a job.
class Stop
{
  public:
    Stop(const std::atomic_bool *flag = nullptr) : flag(flag) {}
    Stop(std::stop_token token) : token(std::move(token)) {}
    bool asked() const { return (flag && flag->load(std::memory_order_relaxed)) || token.stop_requested(); }

  private:
    const std::atomic_bool *flag = nullptr;
    std::stop_token token;
};

class Job
{
  public:
    // tool: the module or command. title: what the lists call this job.
    Job(std::string_view tool, std::string_view title, Stop stop = {});
    ~Job(); // left by an exception: failed
    void fail(std::string_view error); // the reason, with every detail; the first one counts
    Job(const Job &) = delete;
    Job &operator=(const Job &) = delete;

  private:
    std::shared_ptr<Core> core; // empty inside another job
    int exceptions;
};
class Item
{
  public:
    // counted: 1 of the total of the step. alike: items of this kind take about as long as each other, so 1 that
    // takes far longer than the finished ones is reported as slow.
    Item(std::string_view kind, std::string_view name, bool counted = false, bool alike = true,
         const std::source_location &where = std::source_location::current());
    ~Item();
    void note(std::string_view text);  // said at its end
    void fail(std::string_view error); // ends it
    Item(const Item &) = delete;
    Item &operator=(const Item &) = delete;

  private:
    Core *core;
    std::uint64_t id = 0, outer = 0;
    int exceptions = 0;
    std::string notes;
    bool open = false;
};
void step(std::string_view name, std::size_t total = 0, std::size_t done = 0);
void info(std::string_view text);
void warn(std::string_view text);
void error(std::string_view text);
void part(std::string_view name, double milliseconds); // a measured part of the item that ended
// The durations of 1 type of work: the numbers are of all, and the slowest ones are named.
struct Times
{
    static constexpr std::size_t kSlowest = 5;
    struct Slow
    {
        double seconds = 0;
        std::string name;
        std::size_t number = 0; // stands for the name of a pass of a loop
    };
    std::size_t count = 0;
    double sum = 0, squares = 0;
    std::vector<Slow> slowest; // in order, the slowest first
    void add(double seconds, std::string_view name, std::size_t number = 0)
    {
        ++count;
        sum += seconds;
        squares += seconds * seconds;
        rank(seconds, name, number);
    }
    void merge(const Times &other)
    {
        count += other.count;
        sum += other.sum;
        squares += other.squares;
        for (const auto &row : other.slowest)
            rank(row.seconds, row.name, row.number);
    }

  private:
    void rank(double seconds, std::string_view name, std::size_t number)
    {
        if (slowest.size() == kSlowest && seconds <= slowest.back().seconds)
            return;
        if (slowest.size() == kSlowest)
            slowest.pop_back();
        const auto at = std::find_if(slowest.begin(), slowest.end(), [&](const Slow &s) { return s.seconds < seconds; });
        slowest.insert(at, {seconds, std::string(name), number});
    }
};
// A duration for the table of the job.
void measured(std::string_view kind, double seconds, std::string_view name = {});
void measured(std::string_view kind, const Times &times);
// Measures the part of a step or item that this object lives for.
class Timed
{
  public:
    Timed(std::string_view kind, std::string_view name = {}) : kind(kind), name(name) {}
    ~Timed()
    {
        if (here.job)
            measured(kind, std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count(), name);
    }
    Timed(const Timed &) = delete;
    Timed &operator=(const Timed &) = delete;

  private:
    std::string kind, name;
    std::chrono::steady_clock::time_point began = std::chrono::steady_clock::now();
};
// The function that a place in the code belongs to, in words: what a loop there does.
std::string work_name(const std::source_location &where);
void beat();                                           // something finished that uses no CPU time here, such as GPU work
std::string folder();                                  // of the job this thread works for
// Work that is done once for everybody, such as the index of the game files, is a job of its own. It hands out its
// pulse, and a thread that waits for it says so at least once a second: then the wait is not taken for a stuck job.
std::shared_ptr<const Pulse> pulse();
void waits_for(const std::shared_ptr<const Pulse> &other);
// The time in which this thread waits, for the report of where the time of the job went. cause: memory, core, lock, disk,
// result, sleep, gpu or start. Only the outermost of a thread counts.
class Waited
{
  public:
    Waited(std::string_view cause, std::string_view what, const std::source_location &where = std::source_location::current());
    ~Waited();
    void held_by(std::string_view who) { holder = who; }
    // Bytes, and jobs that run now; below 0: not known. Of several looks the one counts that promised most.
    void facts(double need, double promised, double used, double jobs);
    Waited(const Waited &) = delete;
    Waited &operator=(const Waited &) = delete;

  private:
    Core *core;
    std::string cause, what, holder;
    std::source_location where;
    double began = 0, need = -1, promised = -1, used = -1, jobs = -1;
};
// The program that starts a report: after each job of this process, with the name of its log folder. False: it could not.
void reports_with(bool (*start)(const std::string &id));
// The result of a task of the same job: the item that waits for it is not taken for a stuck one.
template <class Future>
auto result_of(Future &task, const std::source_location &where = std::source_location::current())
{
    const Waited waited("result", "the result of a task", where);
    while (task.wait_for(std::chrono::seconds(1)) != std::future_status::ready)
        waits_for(pulse());
    return task.get();
}
// A status.json and the state it tells, or "cancelled" or "crashed" when its process is gone and never wrote an end.
struct StatusFile
{
    std::string text, state;
};
StatusFile read_status_file(const std::filesystem::path &log_folder);
void close(); // the program ends on purpose: work that still runs in it is cancelled, not lost

// A thread that helps with the work of another: use the Place of that one.
class Bind
{
  public:
    explicit Bind(const Place &place, const std::source_location &where = std::source_location::current())
        : before(here)
    {
        if (place.job != here.job || place.item != here.item)
            sit(place), help(where);
        else
            same = true;
    }
    ~Bind()
    {
        if (!same)
            leave(), sit(before);
    }
    Bind(const Bind &) = delete;
    Bind &operator=(const Bind &) = delete;

  private:
    static void sit(const Place &place);
    void help(const std::source_location &where);
    void leave();
    Place before;
    std::uint64_t id = 0;
    bool same = false;
};
// f for a thread of its own: rsr::map::map_async(carried(f)) works for the job and item of this thread.
template <class F> auto carried(F f, const std::source_location &where = std::source_location::current())
{
    return [place = here, where, f = std::move(f)](auto &&...given) mutable -> decltype(auto)
               requires std::invocable<F &, decltype(given)...>
    {
        const Bind bound(place, where);
        return f(std::forward<decltype(given)>(given)...);
    };
}
// A loop whose counter somebody else keeps: the status shows how far it is, and that it moves.
class Loop
{
  public:
    // at: passes that began. workers: threads that may take passes, 0 when that is not known. ready: how many are done,
    // where the counter runs ahead of that; the log asks for it as long as this object lives.
    Loop(const std::atomic<std::size_t> &at, std::size_t total, unsigned workers = 0,
         std::function<std::size_t()> ready = {}, const std::source_location &where = std::source_location::current())
        : core(here.job)
    {
        if (core)
            begin(at, total, workers, std::move(ready), where);
    }
    ~Loop()
    {
        if (core)
            end();
    }
    Loop(const Loop &) = delete;
    Loop &operator=(const Loop &) = delete;

  private:
    void begin(const std::atomic<std::size_t> &at, std::size_t total, unsigned workers,
               std::function<std::size_t()> ready, const std::source_location &where);
    void end();
    Core *core;
    std::uint64_t id = 0;
};
// A program that works for the job: its CPU time and bytes count as movement.
class Program
{
  public:
    Program(unsigned long pid, std::string_view command,
            const std::source_location &where = std::source_location::current());
    ~Program();
    void ended(unsigned long code) { result = long(code); }
    Program(const Program &) = delete;
    Program &operator=(const Program &) = delete;

  private:
    Core *core;
    unsigned long pid;
    long result = -1;
    std::string works_on; // the first file or name in the command
    std::string command, name;
    std::source_location where;
    std::uint64_t id = 0;
    double clock = 0, cpu = 0;
    std::chrono::steady_clock::time_point began = std::chrono::steady_clock::now();
};
template <class F> decltype(auto) item(std::string_view kind, std::string_view name, F &&work, bool counted = true,
                                       const std::source_location &where = std::source_location::current())
{
    Item it(kind, name, counted, true, where);
    try
    {
        return std::forward<F>(work)();
    }
    catch (const std::exception &e)
    {
        it.fail(e.what());
        throw;
    }
}
template <class F>
decltype(auto) run(std::string_view tool, std::string_view title, Stop stop, F &&work)
{
    Job job(tool, title, std::move(stop));
    try
    {
        return std::forward<F>(work)();
    }
    catch (const std::exception &e)
    {
        job.fail(e.what());
        throw;
    }
}
// The view hears of jobs that begin and end: folder name below logs.
void listen(void (*heard)(const std::string &id, bool begins));
}
