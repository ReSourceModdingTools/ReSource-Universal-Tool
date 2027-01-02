#pragma once
#include "core.hpp"
#include "job_log.hpp"
#include <array>
#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <tuple>
#include <vector>

// Where the time of a job went inside this program: the same records as rut_trace.py writes, in <log folder>/trace/.
// rut_trace_report.py makes the report of the job from them. Inside job_log.cpp only; others use job_log.hpp.
//
// A thread writes into a buffer of its own, which the watcher of the job empties every 2 s: threads never wait for
// each other here. Spans too short for a line of their own are added up with their like.
namespace rsr::job_log
{
enum class Cause : std::uint8_t { memory, core, lock, disk, program, result, sleep, gpu, start, count };
Cause cause_of(std::string_view name);
using Waits = std::array<double, std::size_t(Cause::count)>;

class Trace
{
  public:
    static bool wanted(); // RUT_JOB_TRACE=0 switches it off
    // numbers: the job's, shared by all it counts
    Trace(bool owner, std::string name, std::string command, std::uint64_t job, std::atomic<std::uint64_t> &numbers);

    // What this thread does, one inside the other. A begin has its end on the same thread.
    void begin(const char *type, std::uint64_t id, std::string_view name, std::string_view works, std::uint64_t outer,
               const std::source_location &where);
    void end(std::uint64_t id, bool failed = false);
    // A step: it ends when the next one begins, on any thread.
    void step(std::string_view name);
    void program(std::uint64_t id, std::uint64_t outer, std::string_view name, std::string_view works,
                 std::string_view command, unsigned long pid, void *process, long code, double began, double cpu_began,
                 const std::source_location &where);
    void program_begun(std::uint64_t id, std::uint64_t outer, std::string_view name, std::string_view works, unsigned long pid);
    struct Facts
    {
        double need = -1, promised = -1, used = -1, jobs = -1;
    };
    void wait(Cause cause, std::string_view what, const std::string &holder, const Facts &facts, std::uint64_t target,
              double began, double ended, double waited, const std::source_location &where);
    void file(const char *what, std::string_view path, std::uint64_t size, std::int64_t version,
              std::string_view digest, std::uint64_t bytes, double seconds, const std::source_location &where);
    // The owner's look at the whole job. own: CPU seconds of its threads in here. fresh: also look for new programs.
    void look(double own, const std::vector<unsigned long> &programs, bool fresh);
    void write(const std::filesystem::path &log_folder, bool last);

    static double clock();
    static double thread_cpu();

  private:
    struct Live
    {
        std::uint64_t id = 0, outer = 0;
        const char *type = "";
        std::string name, works, place;
        double began = 0, cpu = 0;
        Waits waits{};
    };
    struct Sum
    {
        std::uint64_t count = 0;
        double seconds = 0, cpu = 0, first = 0, until = 0;
        Waits waits{};
    };
    struct File
    {
        std::uint64_t count = 0, bytes = 0;
        double seconds = 0;
        std::map<std::string, std::uint64_t> places;
    };
    struct Sink // of 1 thread
    {
        std::mutex mutex; // this thread and the watcher, for a moment every 2 s
        unsigned long thread = 0;
        std::string rows;
        std::map<std::array<std::string, 4>, Sum> sums;                       // type, name, place, outer
        std::map<std::tuple<std::string, std::string, std::string>, File> files; // what, path, version as JSON
        Waits waits{};
        std::vector<Live> live;
    };
    struct Used
    {
        std::uint64_t birth = 0, read = 0, written = 0;
        double cpu = 0;
    };
    Sink &mine();
    void tell(Sink &sink, const Live &live, double ended, double cpu, const Waits &waits, bool failed);
    std::string row(const Live &live, double ended, double cpu, const Waits &waits, unsigned long thread, bool failed) const;
    std::string number(std::uint64_t id) const;

    const bool owner_;
    const std::uint64_t job_;
    const std::string name_, command_;
    std::string tag_;
    std::atomic<std::uint64_t> &numbers_;
    std::atomic<unsigned> spans_{0};
    const double began_ = clock();
    std::mutex mutex_; // the list of sinks, the step, the looks; never taken on the way of the work
    std::vector<std::shared_ptr<Sink>> sinks_;
    Live step_;
    unsigned long step_thread_ = 0;
    std::string rows_;
    std::map<unsigned long, Used> used_;
    double used_cpu_ = 0;
    std::uint64_t used_read_ = 0, used_written_ = 0;
    std::atomic<double> cost_{0};
    std::mutex disk_;
    bool headed_ = false;
};
}
