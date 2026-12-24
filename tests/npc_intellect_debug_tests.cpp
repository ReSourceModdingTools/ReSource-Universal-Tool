// Tests of the debug view core of plugins/npc_intellect: settings, event lines and their replay, topics, counters,
// faults and the checks of a run.
#include "../plugins/npc_intellect/debug/debug_core.hpp"
#include "../plugins/npc_intellect/kernel/kernel.hpp"
#include "npc_intellect_tests.hpp"

#include <cmath>
#include <string>
#include <vector>

using namespace npci;
using npci_tests::check;

namespace
{
DebugSettings on_settings()
{
    DebugSettings settings;
    settings.enabled = true;
    return settings;
}

// A small run: seeded rolls decide which events are published. The same seed must give the same log.
std::vector<std::string> run(std::uint64_t seed)
{
    Kernel kernel;
    KernelSettings kernel_settings;
    kernel_settings.seed = seed;
    kernel.configure(kernel_settings);
    DebugCore debug;
    debug.configure(on_settings());
    kernel.listen([&](const Event& event) { debug.record(event); });
    for (int tick = 0; tick < 40; ++tick)
    {
        const double now = tick * 0.05;
        for (Handle soldier = 1; soldier <= 4; ++soldier)
            if (kernel.stream("morale", soldier).chance(0.2))
            {
                Event event;
                event.kind = "morale.roll";
                event.source = soldier;
                event.squad = 1;
                event.set("chance", kernel.stream("morale", soldier).real()).set("result", "shaken state");
                event.at(Vec3{1.5f, -2.25f, static_cast<float>(tick)});
                kernel.publish_at(now + kernel.stream("delay", soldier).range(0.1, 0.4), event);
            }
        kernel.deliver(now);
    }
    return debug.lines();
}

void recorder_tests()
{
    const std::vector<std::string> first = run(7), second = run(7), other = run(8);
    check(!first.empty() && first == second, "debug: the same seed replays to the same log");
    check(first != other, "debug: another seed gives another log");

    // A recorded log read back and recorded again is the same log.
    DebugCore again;
    again.configure(on_settings());
    bool readable = true;
    for (const std::string& line : first)
    {
        Event event;
        readable = readable && read_event_line(line, event);
        again.record(event);
    }
    check(readable && again.lines() == first, "debug: a recorded log reads back to the same events");
    Event broken;
    check(!read_event_line("t=1 source=2", broken) && !read_event_line("t=x kind=a", broken),
          "debug: a line that is no event is refused");
}

void view_tests()
{
    DebugCore off;
    off.text(1, kNoSquad, "role", "leader");
    off.count("steps", 1);
    off.line({}, {1, 1, 1}, 0xff0000ff, 0);
    Event event;
    event.kind = "order.advance";
    off.record(event);
    check(off.lines().empty() && off.shapes().empty() && off.counter("steps") == 0 && !off.shows(kNoSquad, 1),
          "debug: nothing happens while the view is off");
    off.fault("member.in_open", 5, "no cover reserved");
    off.fault("member.in_open", 5, "no cover reserved");
    check(off.counter("member.in_open") == 2 && off.lines().size() == 1,
          "debug: a fault is counted while off and its first case is logged");

    DebugSettings settings = on_settings();
    settings.soldiers = {7};
    settings.kinds = {"order."};
    settings.summary_interval = 2;
    settings.checks.push_back(RunCheck{"open", "member.in_open", 0});
    settings.checks.push_back(RunCheck{"repaths", "member.repath", 6});
    DebugCore view;
    view.configure(settings);
    view.text(7, kNoSquad, "role", "leader");
    view.text(7, kNoSquad, "role", "leader");
    view.text(8, kNoSquad, "role", "rifleman");
    check(view.lines().size() == 1, "debug: a topic is logged when it changes, for shown soldiers only");
    view.text(7, kNoSquad, "role", "second");
    view.forget(7);
    view.text(7, kNoSquad, "role", "second");
    check(view.lines().size() == 3, "debug: a forgotten soldier starts his topics again");
    view.lines().clear();
    Event order, contact;
    order.kind = "order.advance";
    order.source = 7;
    contact.kind = "contact.new";
    contact.source = 7;
    view.record(order);
    view.record(contact);
    check(view.lines().size() == 1, "debug: only the listed kinds are recorded");
    view.marker({0, 0, 0}, 8, 0x00ff00ff, 0);
    check(view.shapes().size() == 3, "debug: a marker is 3 lines");
    check(!view.summary(0, 0.004, 2, 1).empty() && view.summary(1, 0.004, 2, 1).empty() &&
              !view.summary(2, 0.004, 2, 1).empty(),
          "debug: the summary comes at its interval");
    view.count("member.repath", 5);
    std::vector<std::string> report = view.run_report(60);
    check(report.size() == 2 && report[0].rfind("SKIP", 0) == 0 && report[1].rfind("PASS", 0) == 0,
          "debug: a check on a counter no module feeds is not a pass");
    view.declare("member.in_open");
    report = view.run_report(60);
    check(report.size() == 2 && report[0].rfind("PASS", 0) == 0 && report[1].rfind("PASS", 0) == 0,
          "debug: a run inside its thresholds passes");
    view.count("member.repath", 5);
    view.fault("member.in_open", 7, "");
    report = view.run_report(60);
    check(report[0].rfind("FAIL", 0) == 0 && report[1].rfind("FAIL", 0) == 0, "debug: a run over its thresholds fails");
    report = view.run_report(120);
    check(report[1].rfind("PASS", 0) == 0, "debug: a rate is judged against the run time");
    view.reset();
    check(view.fed("member.in_open") && !view.fed("member.repath"),
          "debug: a new run keeps what modules declared and forgets what was only counted");

    // Measures: 1,000 readings from 0.001 to 1, a share of 1 in 4, and readings below 0.
    Distribution spread;
    for (int i = 1; i <= 1000; ++i)
        spread.add(i / 1000.0, settings.measure_accuracy);
    double p99 = 0, p50 = 0, mean = 0, word = 0;
    check(spread.statistic("p99", p99) && spread.statistic("p50", p50) && spread.statistic("mean", mean) &&
              std::fabs(p99 - 0.99) <= 0.99 * 0.02 && std::fabs(p50 - 0.5) <= 0.5 * 0.02 &&
              std::fabs(mean - 0.5005) < 1e-9 && spread.least() == 0.001 && spread.most() == 1,
          "debug: the quantiles of a measure are known within its accuracy without keeping the readings");
    check(!spread.statistic("p", word) && !spread.statistic("p101", word) && !spread.statistic("median", word),
          "debug: an unknown statistic is refused");
    Distribution mixed;
    for (const double value : {-4.0, -2.0, 0.0, 0.0, 3.0})
        mixed.add(value, settings.measure_accuracy);
    check(std::fabs(mixed.quantile(0) + 4) <= 0.08 && mixed.quantile(0.5) == 0 &&
              std::fabs(mixed.quantile(1) - 3) <= 0.06,
          "debug: readings below 0 and at 0 keep their order");
    DebugSettings measured = on_settings();
    RunCheck share, bounded, unbounded, unfed;
    share.name = "shots from cover";
    share.measure = "from_cover";
    share.statistic = "mean";
    share.has_least = true;
    share.at_least = 0.5;
    bounded.name = "reaction";
    bounded.measure = "reaction";
    bounded.statistic = "p99";
    bounded.has_most = true;
    bounded.at_most = 0.6;
    unbounded.name = "tick";
    unbounded.measure = "tick";
    unbounded.statistic = "max";
    unfed.name = "nobody";
    unfed.measure = "nobody";
    unfed.statistic = "mean";
    measured.checks = {share, bounded, unbounded, unfed};
    DebugCore run;
    run.configure(measured);
    run.declare("reaction");
    report = run.run_report(60);
    check(report.size() == 4 && report[0].rfind("SKIP", 0) == 0 && report[1].rfind("SKIP", 0) == 0 &&
              report[1].find("no reading") != std::string::npos &&
              report[3].find("no running module") != std::string::npos,
          "debug: a measure without a reading is not a pass, and the report says whether a module declared it");
    for (const double value : {1.0, 0.0, 0.0, 0.0})
        run.measure("from_cover", value);
    for (const double value : {0.2, 0.3, 0.5})
        run.measure("reaction", value);
    run.measure("tick", 0.004);
    report = run.run_report(60);
    check(report[0].rfind("FAIL", 0) == 0 && report[1].rfind("PASS", 0) == 0 && report[2].rfind("INFO", 0) == 0,
          "debug: a measure is judged by its statistic against its bounds, without a bound it only informs");
    run.measure("reaction", 0.9);
    check(run.run_report(60)[1].rfind("FAIL", 0) == 0, "debug: a measure over its bound fails");

    DebugSettings read;
    Problems problems;
    check(read_debug_settings(R"({ "enabled": true, "squads": [2], "kinds": ["order."], "typo": 1,
                                  "checks": [ { "counter": "a.b", "per_minute": 3 }, { "name": "no counter" },
                                              { "measure": "m", "statistic": "p95", "at_most": 2 },
                                              { "measure": "m", "statistic": "middle" },
                                              { "measure": "m", "counter": "c" } ] })",
                              read, problems) &&
              read.enabled && read.squads.size() == 1 && read.checks.size() == 2 && problems.size() == 4 &&
              read.checks[1].has_most && !read.checks[1].has_least && read.checks[1].at_most == 2,
          "debug: settings are read, an unknown key and broken checks are reported");
    std::string text_in;
    Problems none;
    DebugSettings shipped;
    check(read_file(npci_tests::profile_folder() / "debug.json", text_in) &&
              read_debug_settings(text_in, shipped, none) && none.empty() && !shipped.enabled,
          "debug.json");
}

const npci_tests::Suite suite("debug", [] {
    recorder_tests();
    view_tests();
});
} // namespace
