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
#include <atomic>
#include <chrono>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <future>
#include <memory>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>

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
    Item(std::string_view kind, std::string_view name, bool counted = false, bool alike = true);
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
void beat();                                           // something finished that uses no CPU time here, such as GPU work
std::string folder();                                  // of the job this thread works for
// Work that is done once for everybody, such as the index of the game files, is a job of its own. It hands out its
// pulse, and a thread that waits for it says so at least once a second: then the wait is not taken for a stuck job.
std::shared_ptr<const Pulse> pulse();
void waits_for(const std::shared_ptr<const Pulse> &other);
// The result of a task of the same job: the item that waits for it is not taken for a stuck one.
template <class T> T result_of(std::future<T> &task)
{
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
    explicit Bind(const Place &place) : before(here)
    {
        if (place.job != here.job || place.item != here.item)
            sit(place);
        else
            same = true;
    }
    ~Bind()
    {
        if (!same)
            sit(before);
    }
    Bind(const Bind &) = delete;
    Bind &operator=(const Bind &) = delete;

  private:
    static void sit(const Place &place);
    Place before;
    bool same = false;
};
// f for a thread of its own: std::async(std::launch::async, carried(f)) works for the job and item of this thread.
template <class F> auto carried(F f)
{
    return [place = here, f = std::move(f)](auto &&...given) mutable -> decltype(auto)
               requires std::invocable<F &, decltype(given)...>
    {
        const Bind bound(place);
        return f(std::forward<decltype(given)>(given)...);
    };
}
// A loop whose counter somebody else keeps: the status shows how far it is, and that it moves.
class Loop
{
  public:
    Loop(const std::atomic<std::size_t> &at, std::size_t total) : core(here.job)
    {
        if (core)
            begin(at, total);
    }
    ~Loop()
    {
        if (core)
            end();
    }
    Loop(const Loop &) = delete;
    Loop &operator=(const Loop &) = delete;

  private:
    void begin(const std::atomic<std::size_t> &at, std::size_t total);
    void end();
    Core *core;
    std::uint64_t id = 0;
};
// A program that works for the job: its CPU time and bytes count as movement.
class Program
{
  public:
    Program(unsigned long pid, std::string_view command);
    ~Program();
    void ended(unsigned long code) { result = long(code); }
    Program(const Program &) = delete;
    Program &operator=(const Program &) = delete;

  private:
    Core *core;
    unsigned long pid;
    long result = -1;
};
template <class F> decltype(auto) item(std::string_view kind, std::string_view name, F &&work, bool counted = true)
{
    Item it(kind, name, counted);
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
