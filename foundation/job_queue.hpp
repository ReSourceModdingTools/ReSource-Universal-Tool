#pragma once
// The rules of the 1 job queue every module shares: a job belongs to the page that queued it, and a cancel ends only
// the jobs of its own page. Templates over the host's state, so they can be tested without the app.
#include <algorithm>
#include <cstddef>
#include <string>
#include <vector>

namespace rsr::job_queue
{
// State of a prepared row.
enum Row : int
{
    Ready,
    Queued,
    Converting,
    Converted,
    Failed,
    Cancelled
};
inline constexpr int kStarted = -1;   // completion code of a row whose work began
inline constexpr int kCancelled = 130; // exit code of a worker the user stopped

// 1 job that ended, for the lists of earlier runs.
struct Finished
{
    std::string command;
    int code = 0;
    bool looked = false; // only read or checked its input: an inspection, a plan, a preview
    std::string note;    // what went wrong after the worker itself had succeeded
};
inline std::string outcome(const Finished &run)
{
    return !run.note.empty() ? run.note : run.code == 0 ? "Completed" : run.code == kCancelled ? "Cancelled" : "Failed";
}
inline int row_state(int code)
{
    return code == kStarted ? Converting : code == 0 ? Converted : code == kCancelled ? Cancelled : Failed;
}
inline bool open(int state)
{
    return state == Queued || state == Converting;
}
// Marks the rows a job works on.
template <class S, class Job> void mark(S &s, const Job &job, int state)
{
    if (job.preparedRows.empty())
        return;
    for (auto &row : s.prepared[job.preparedPage])
        if (std::find(job.preparedRows.begin(), job.preparedRows.end(), row.id) != job.preparedRows.end())
            row.state = state;
}
// The end of a job settles the rows it did not report itself: none stays queued after its job is gone.
template <class S, class Job> void settle(S &s, const Job &job, int code)
{
    if (job.preparedRows.empty())
        return;
    for (auto &row : s.prepared[job.preparedPage])
        if (open(row.state) &&
            std::find(job.preparedRows.begin(), job.preparedRows.end(), row.id) != job.preparedRows.end())
            row.state = row_state(code);
}
// The output a command asks for; the options are the ones conversion batches know.
inline std::string output_argument(const std::vector<std::string> &args)
{
    for (std::size_t i = 0; i + 1 < args.size(); ++i)
        if (args[i] == "--output" || args[i] == "--out" || args[i] == "-o")
            return args[i + 1];
    return {};
}
// A job of 1 row that succeeded: the row gets the output the worker declared, else the one the command asked for.
template <class S, class Job> void deliver(S &s, const Job &job, const std::string &declared)
{
    const auto &output = declared.empty() ? job.output : declared;
    if (job.preparedRows.size() != 1 || output.empty())
        return;
    for (auto &row : s.prepared[job.preparedPage])
        if (row.id == job.preparedRows.front())
            row.output = output;
}
// Cancels the running job and the waiting jobs of 1 page. Waiting ones keep their place until their turn, because
// other pages count the jobs in front of theirs. stop() ends the running worker.
template <class S, class Stop> void cancel(S &s, int page, Stop stop)
{
    for (auto &job : s.queue)
        if (job.page == page && !job.cancelled)
        {
            job.cancelled = true;
            job.system.reset();
            mark(s, job, Cancelled);
        }
    if (s.running && s.current.page == page)
    {
        s.cancel = true;
        stop();
    }
}
// Whether a page has a job that runs or waits.
template <class S> bool active(const S &s, int page)
{
    return (s.running && s.current.page == page) ||
           std::any_of(s.queue.begin(), s.queue.end(),
                       [&](const auto &job) { return job.page == page && !job.cancelled; });
}
// The jobs of 1 page that would make something and have not ended.
struct Open
{
    int page = 0;
    std::size_t running = 0, waiting = 0;
};
template <class S> std::vector<Open> open_jobs(const S &s)
{
    std::vector<Open> out;
    const auto at = [&](int page) -> Open & {
        const auto found = std::find_if(out.begin(), out.end(), [&](const Open &o) { return o.page == page; });
        return found == out.end() ? out.emplace_back(Open{page}) : *found;
    };
    if (s.running && !s.cancel && !s.current.looks)
        ++at(s.current.page).running;
    for (const auto &job : s.queue)
        if (!job.cancelled && !job.looks)
            ++at(job.page).waiting;
    return out;
}
// The page whose job runs, or is next.
template <class S> int current_page(const S &s, int none)
{
    if (s.running)
        return s.current.page;
    return s.queue.empty() ? none : s.queue.front().page;
}
// Takes the cancelled jobs whose turn it is out of the queue; each counts as finished. ended(job) records the result.
template <class S, class Ended> void drop_cancelled(S &s, Ended ended)
{
    std::size_t count = 0;
    for (; count < s.queue.size() && s.queue[count].cancelled; ++count)
        ended(s.queue[count]);
    s.queue.erase(s.queue.begin(), s.queue.begin() + std::ptrdiff_t(count));
}
}
