// Tests of the kernel of plugins/npc_intellect: random streams, event bus, timed events, work queue and budget.
#include "../plugins/npc_intellect/kernel/kernel.hpp"
#include "npc_intellect_tests.hpp"

#include <stdexcept>
#include <string>
#include <vector>

using namespace npci;
using npci_tests::check;

namespace
{
void random_tests()
{
    Kernel a, b;
    KernelSettings settings;
    settings.seed = 42;
    a.configure(settings);
    b.configure(settings);
    // Another stream used in between must not change a stream.
    const std::uint64_t first = a.stream("morale", 7).next();
    b.stream("aim", 3).next();
    b.stream("aim", 3).next();
    check(first == b.stream("morale", 7).next(), "kernel: a stream does not depend on other streams");
    check(a.stream("morale", 8).next() != first, "kernel: another key is another stream");
    const std::uint64_t second = a.stream("morale", 7).next();
    a.forget(7);
    check(a.stream("morale", 7).next() == first && second != first, "kernel: a forgotten stream starts again");
    settings.seed = 43;
    a.configure(settings);
    check(a.stream("morale", 7).next() != first, "kernel: another seed gives other numbers");

    Random random(1);
    bool in_range = true, never = false, always = true;
    for (int i = 0; i < 2000; ++i)
    {
        const double value = random.real();
        in_range = in_range && value >= 0 && value < 1 && random.index(5) < 5;
        never = never || random.chance(0);
        always = always && random.chance(1);
    }
    check(in_range && random.index(0) == 0, "kernel: real and index stay in range");
    check(!never && always, "kernel: chance 0 never happens and chance 1 always");
}

void event_tests()
{
    Kernel kernel;
    std::vector<std::string> seen;
    kernel.listen([&](const Event& event) {
        seen.push_back(event.kind);
        if (event.kind == "a")
        {
            Event answer;
            answer.kind = "answer";
            kernel.publish(answer);
        }
    });
    Event a, b, urgent, later;
    a.kind = "a";
    b.kind = "b";
    urgent.kind = "urgent";
    urgent.priority = 1;
    later.kind = "later";
    kernel.publish(a);
    kernel.publish(b);
    check(seen.empty() && kernel.waiting() == 2, "kernel: an event waits for the tick");
    kernel.publish(urgent);
    check(seen.size() == 1 && seen[0] == "urgent", "kernel: an event with priority is handed out at once");
    kernel.publish_at(2.0, later);
    kernel.deliver(1.0);
    check(seen.size() == 3 && seen[1] == "a" && seen[2] == "b", "kernel: events come in the order of publication");
    check(kernel.waiting() == 2, "kernel: an answer published during delivery waits for the next tick");
    kernel.deliver(2.0);
    check(seen.size() == 5 && seen[3] == "later" && seen[4] == "answer", "kernel: a timed event comes when due");

    {
        Kernel chain;
        std::vector<std::string> order;
        chain.listen([&](const Event& event) {
            order.push_back(event.kind);
            if (event.kind != "first")
                return;
            Event next;
            next.kind = "at once";
            next.priority = 1;
            chain.publish(next);
        });
        Event first, second;
        first.kind = "first";
        second.kind = "second";
        chain.publish(first);
        chain.publish(second);
        chain.deliver(1.0);
        check(order == std::vector<std::string>{"first", "at once", "second"},
              "kernel: what is urgent and follows from an event comes right after it, in the same tick");
    }

    Event event;
    event.set("range", 3.5).set("role", "leader").set("range", 4.0);
    check(event.number("range") == 4.0 && event.text("role") == "leader" && event.number("none", -1) == -1 &&
              event.text("none").empty(),
          "kernel: event numbers and texts");
    check(kind_matches("order.advance", "order.") && kind_matches("order.advance", "order.advance") &&
              !kind_matches("orderly", "order.") && !kind_matches("order.advance", "order"),
          "kernel: kind patterns");
}

void work_tests()
{
    Kernel kernel;
    double clock = 0;
    kernel.clock([&] { return clock; });
    std::vector<std::string> ran;
    const auto job = [&](const char* name, double cost, int steps) {
        return [&ran, &clock, name, cost, left = steps]() mutable {
            ran.emplace_back(name);
            clock += cost;
            return --left <= 0;
        };
    };
    // No budget known: 1 step per layer and tick, the best job of each layer first.
    kernel.add_job("squad", 0, job("squad low", 1, 1));
    kernel.add_job("squad", 5, job("squad high", 1, 1));
    kernel.add_job("world", 0, job("world", 1, 2));
    kernel.begin_tick(0, -1, -1);
    check(kernel.work() == 2 && ran.size() == 2 && ran[0] == "squad high" && ran[1] == "world",
          "kernel: without a budget every layer gets 1 step");
    check(kernel.jobs() == 2, "kernel: an unfinished job stays");
    ran.clear();
    // Limit 10, used 4: allowance 6. Each step costs 1, so the 2 jobs left finish in this tick.
    kernel.begin_tick(1, 10, 4);
    check(kernel.allowance() == 6, "kernel: the allowance is the limit less the measured think time");
    kernel.work();
    check(kernel.jobs() == 0 && ran.size() == 2, "kernel: jobs run while there is time");
    // More work than time: the layer rule still gives each layer its step, then priority decides.
    ran.clear();
    kernel.add_job("a", 1, job("a1", 4, 1));
    kernel.add_job("a", 9, job("a9", 4, 1));
    kernel.add_job("b", 0, job("b0", 4, 1));
    kernel.begin_tick(2, 10, 4);
    kernel.work();
    check(ran.size() == 2 && ran[0] == "a9" && ran[1] == "b0" && kernel.jobs() == 1,
          "kernel: over budget, each layer keeps 1 step and the rest waits");
    KernelSettings settings;
    Problems problems;
    check(read_kernel_settings(R"({ "seed": "0x10", "headroom_share": 0.5, "smoothing": 1, "typo": 1 })", settings,
                               problems) &&
              settings.seed == 16 && settings.headroom_share == 0.5 && problems.size() == 1,
          "kernel: settings are read and an unknown key is reported");
    std::string text_in;
    Problems none;
    check(read_file(npci_tests::profile_folder() / "kernel.json", text_in) &&
              read_kernel_settings(text_in, settings, none) && none.empty(),
          "kernel.json");
}

// S10: what decides the order of jobs beyond the priority, and work on the kernel's own threads.
void order_tests()
{
    Kernel kernel;
    double clock = 0;
    kernel.clock([&] { return clock; });
    std::vector<std::string> ran;
    const auto job = [&](const char* name, double cost) {
        return [&ran, &clock, name, cost] {
            ran.emplace_back(name);
            clock += cost;
            return true;
        };
    };
    KernelSettings settings;
    settings.worker_share = 0;
    kernel.configure(settings);
    kernel.relevance([](std::uint32_t about) { return about == 7 ? 1.0 : 0.0; });

    // Equal priority: the soldier a player is near goes first, then the order they came.
    kernel.begin_tick(1, 10, 0);
    kernel.add_job("a", 0, job("far", 1), Item{3, 0, false});
    kernel.add_job("a", 0, job("near", 1), Item{7, 0, false});
    kernel.add_job("a", 0, job("idle", 1), Item{7, 0, true});
    kernel.add_job("a", 0, job("none", 1));
    kernel.begin_tick(1, 10, 0);
    kernel.work();
    check(ran.size() == 4 && ran[0] == "near" && ran[1] == "far" && ran[2] == "none" && ran[3] == "idle",
          "kernel: relevance orders equal jobs and idle jobs come last");
    check(kernel.cost("a") == 1 && kernel.cost("unknown") == 0, "kernel: the cost of a step is measured per layer");

    // A job that waited outranks a newer one of a higher priority once age_weight times the wait exceeds the gap.
    ran.clear();
    kernel.add_job("b", 0, job("old", 1));
    kernel.begin_tick(4, 10, 0);
    kernel.add_job("b", 2, job("new", 1));
    kernel.begin_tick(4, 10, 0);
    kernel.work();
    check(ran.size() == 2 && ran[0] == "old" && ran[1] == "new", "kernel: waiting raises a job, so nothing starves");

    // A deadline that the next tick would miss goes before everything, the earliest first, even over budget.
    ran.clear();
    kernel.begin_tick(5, 10, 0);
    kernel.add_job("c", 9, job("high", 1));
    // The next tick comes at 5.5 and a step of this layer is not measured yet: both are due by then.
    kernel.add_job("c", 0, job("due later", 1), Item{0, 5.5, false});
    kernel.add_job("c", 0, job("due first", 1), Item{0, 5.4, false});
    kernel.add_job("c", 0, job("far deadline", 1), Item{0, 500, false});
    kernel.begin_tick(5.25, 10, 0);
    check(kernel.tick() == 0.25, "kernel: the tick length is the game time between 2 ticks");
    kernel.work();
    check(ran.size() == 4 && ran[0] == "due first" && ran[1] == "due later" && ran[2] == "high",
          "kernel: a due deadline goes first, the earliest before the later");

    // What does not fit in the rest of the allowance waits; an idle job gets no step of its own.
    ran.clear();
    kernel.begin_tick(6, 10, 0);
    kernel.add_job("d", 0, job("first", 2));
    kernel.add_job("d", 0, job("idle", 2), Item{0, 0, true});
    kernel.begin_tick(6, 10, 0);
    kernel.work(); // d is measured at 2 s per step
    ran.clear();
    kernel.add_job("d", 5, job("one", 2));
    kernel.add_job("d", 4, job("two", 2));
    kernel.add_job("d", 3, job("three", 2));
    kernel.add_job("d", 0, job("idle", 2), Item{0, 0, true});
    kernel.begin_tick(7, 3, 0); // allowance 3: the layer's own step, then 1 s is left and a step costs 2
    kernel.work();
    check(ran.size() == 1 && ran[0] == "one" && kernel.jobs() == 3,
          "kernel: a step that does not fit in the rest of the allowance waits");

    Problems problems;
    check(read_kernel_settings(R"({ "relevance_weight": -1, "age_weight": 2, "worker_share": 3 })", settings,
                               problems) &&
              settings.relevance_weight == 0 && settings.age_weight == 2 && settings.worker_share == 1 &&
              problems.size() == 2,
          "kernel: weights below 0 and a share above 1 are reported and corrected");
}

void background_tests()
{
    // On worker threads: the work runs elsewhere, its result on the calling thread and only when asked for.
    {
        Kernel kernel;
        KernelSettings settings;
        settings.worker_share = 1;
        kernel.configure(settings);
        int handed = 0;
        const int count = 40;
        for (int i = 0; i < count; ++i)
            kernel.add_background("world", [i]() -> Kernel::Result {
                const int square = i * i;
                return [square] { (void)square; };
            });
        long long sum = 0;
        for (int i = 0; i < count; ++i)
            kernel.add_background("world", [i, &sum, &handed]() -> Kernel::Result {
                return [i, &sum, &handed] {
                    sum += i;
                    ++handed;
                };
            });
        check(handed == 0, "kernel: a background result is not handed back before the game's thread asks");
        kernel.settle();
        check(handed == count && sum == count * (count - 1) / 2 && kernel.background() == 0,
              "kernel: every piece of background work hands its result back once");
        kernel.add_background("world", []() -> Kernel::Result { throw std::runtime_error("broken"); });
        kernel.add_background("world", []() -> Kernel::Result { return {}; });
        kernel.settle();
        check(kernel.take_fault() == "broken" && kernel.take_fault().empty() && kernel.background() == 0,
              "kernel: background work that throws is reported and stops nothing");
        // A changed share ends the workers; work added after it still runs.
        settings.worker_share = 0.5;
        kernel.configure(settings);
        bool late = false;
        kernel.add_background("world", [&late]() -> Kernel::Result { return [&late] { late = true; }; });
        kernel.settle();
        check(late, "kernel: background work survives a change of worker_share");
        kernel.add_background("world", [&late]() -> Kernel::Result { return [&late] { late = false; }; });
        kernel.stop();
        kernel.work();
        check(kernel.background() == 0, "kernel: stop drops background work that was not handed back");
    }
    // Share 0: the same work runs as a job on the calling thread.
    {
        Kernel kernel;
        KernelSettings settings;
        settings.worker_share = 0;
        kernel.configure(settings);
        bool done = false;
        kernel.add_background("world", [&done]() -> Kernel::Result { return [&done] { done = true; }; });
        check(!done && kernel.jobs() == 1 && kernel.background() == 0, "kernel: without workers it waits as a job");
        kernel.begin_tick(0, -1, -1);
        kernel.work();
        check(done && kernel.jobs() == 0, "kernel: without workers background work runs in the layer's step");
    }
    check(!process_is_ending(), "kernel: the process is not closing while tests run");
}

const npci_tests::Suite suite("kernel", [] {
    random_tests();
    event_tests();
    work_tests();
    order_tests();
    background_tests();
});
} // namespace
