// The shared job queue: who owns a job, and what a cancel leaves alone.
#include "foundation/core.hpp"
#include "foundation/job_queue.hpp"
#include <iostream>
#include <map>
#include <optional>
#include <string>
#include <vector>
namespace rsr
{
namespace
{
struct Host
{
    struct Prepared
    {
        unsigned long long id;
        int state = job_queue::Ready;
        std::string output;
    };
    struct Job
    {
        int page = -1, preparedPage = -1;
        std::vector<unsigned long long> preparedRows;
        std::string output;
        bool cancelled = false, looks = false;
        std::optional<int> system;
    };
    std::vector<Job> queue;
    Job current;
    bool running = false, cancel = false;
    std::map<int, std::vector<Prepared>> prepared;
};
}
void test_job_queue()
{
    namespace jq = job_queue;
    int line = 0;
    auto check = [&](bool value) {
        ++line;
        if (!value)
            throw Error("Job queue test failed at check " + std::to_string(line));
    };
    constexpr int models = 1, materials = 2, packages = 3;
    auto fresh = [&] {
        Host s;
        s.prepared[models] = {{1, jq::Converted}, {2, jq::Converting}, {3, jq::Queued}, {4, jq::Ready}};
        s.prepared[materials] = {{5, jq::Queued}};
        s.running = true;
        s.current = {models, models, {2, 3}};
        s.queue = {{materials, materials, {5}}, {models}, {packages}};
        return s;
    };
    int stopped = 0;
    auto stop = [&] { ++stopped; };

    // What closing asks about: jobs that make something, by page; not a look at a file and not a cancelled job.
    auto s = fresh();
    s.queue.push_back({packages});
    s.queue.push_back({materials});
    s.queue.back().looks = true;
    s.queue.push_back({materials});
    s.queue.back().cancelled = true;
    const auto open = jq::open_jobs(s);
    check(open.size() == 3 && open[0].page == models && open[0].running == 1 && open[0].waiting == 1);
    check(open[1].page == materials && open[1].waiting == 1 && open[2].page == packages && open[2].waiting == 2);
    s.queue.clear();
    s.cancel = true;
    check(jq::open_jobs(s).empty());

    // The page that owns the running job: its work ends, the jobs of the others stay.
    s = fresh();
    check(jq::active(s, models) && jq::active(s, packages) && jq::current_page(s, 9) == models);
    jq::cancel(s, models, stop);
    check(stopped == 1 && s.cancel);
    check(s.queue.size() == 3 && !s.queue[0].cancelled && s.queue[1].cancelled && !s.queue[2].cancelled);
    check(s.prepared[materials][0].state == jq::Queued);
    s.running = false;
    jq::settle(s, s.current, jq::kCancelled);
    auto &rows = s.prepared[models];
    check(rows[0].state == jq::Converted && rows[1].state == jq::Cancelled && rows[2].state == jq::Cancelled &&
          rows[3].state == jq::Ready);
    check(!jq::active(s, models) && jq::active(s, materials));

    // A page whose job only waits: the running job of another page is not touched.
    s = fresh();
    stopped = 0;
    jq::cancel(s, materials, stop);
    check(stopped == 0 && !s.cancel && s.queue[0].cancelled && s.prepared[materials][0].state == jq::Cancelled);
    check(s.prepared[models][1].state == jq::Converting && jq::active(s, models) && !jq::active(s, materials));

    // Cancelled jobs count as finished in their turn, once, and only up to the next live job.
    int ended = 0;
    jq::drop_cancelled(s, [&](const Host::Job &job) { ended += job.page == materials; });
    check(ended == 1 && s.queue.size() == 2 && s.queue[0].page == models);
    jq::drop_cancelled(s, [&](const Host::Job &) { ++ended; });
    check(ended == 1);

    // A batch that ends without a word about a row: the row did not stay queued.
    s = fresh();
    jq::settle(s, s.current, 2);
    check(s.prepared[models][1].state == jq::Failed && s.prepared[models][2].state == jq::Failed &&
          s.prepared[models][0].state == jq::Converted);

    // A single conversion: what the worker declares wins over what was asked for; a batch sets its rows itself.
    check(jq::output_argument({"model", "a.mdl", "--output", "D:/out"}) == "D:/out" &&
          jq::output_argument({"rui", "-o", "b", "c"}) == "b" && jq::output_argument({"x", "--output"}).empty());
    {
        Host h;
        h.prepared[models] = {{1}, {2}};
        Host::Job one;
        one.preparedPage = models, one.preparedRows = {2}, one.output = "D:/out";
        jq::deliver(h, one, "");
        check(h.prepared[models][1].output == "D:/out" && h.prepared[models][0].output.empty());
        jq::deliver(h, one, "D:/out/a-2");
        check(h.prepared[models][1].output == "D:/out/a-2");
        one.preparedRows = {1, 2};
        jq::deliver(h, one, "D:/other");
        check(h.prepared[models][0].output.empty() && h.prepared[models][1].output == "D:/out/a-2");
    }

    check(jq::outcome({"porting", 0}) == "Completed" && jq::outcome({"porting", jq::kCancelled}) == "Cancelled" &&
          jq::outcome({"porting", 2}) == "Failed" && jq::outcome({"porting", 0, false, "Missing output"}) == "Missing output");
}
}
#ifdef RSR_JOB_QUEUE_TEST_MAIN
int main()
{
    try
    {
        rsr::test_job_queue();
        std::cout << "Job queue tests PASS\n";
        return 0;
    }
    catch (const std::exception &e)
    {
        std::cerr << e.what() << "\n";
        return 1;
    }
}
#endif
