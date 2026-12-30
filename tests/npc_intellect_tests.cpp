// Tests of the game-free parts of plugins/npc_intellect. This file holds main, the bindings reader tests and the
// behavior watchdog tests; every other subject has its own npc_intellect_<subject>_tests.cpp.
// Built by plugins/npc_intellect/build.ps1 -Tests. Run from the repo root, or pass the plugin's profile folder.
// Every line is PASS or FAIL; the exit code is the number of failures.
#include "../plugins/npc_intellect/core/bindings.hpp"
#include "../plugins/npc_intellect/member/watchdog_core.hpp"
#include "npc_intellect_tests.hpp"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

using namespace npci;

namespace
{
int g_failed = 0;
std::filesystem::path g_profile;

// Suites register before main runs, so the list is built on first use.
std::vector<std::pair<std::string, void (*)()>>& suites()
{
    static std::vector<std::pair<std::string, void (*)()>> list;
    return list;
}
} // namespace

namespace npci_tests
{
void check(bool good, const char* name)
{
    std::printf("%s %s\n", good ? "PASS" : "FAIL", name);
    if (!good)
        ++g_failed;
}

const std::filesystem::path& profile_folder()
{
    return g_profile;
}

Suite::Suite(const char* name, void (*run)())
{
    suites().emplace_back(name, run);
}
} // namespace npci_tests

using npci_tests::check;

namespace
{

// A small game build of its own, so the tests do not depend on the shipped numbers.
constexpr char kBindings[] = R"({
 "builds": [
  {
   "id": "test",
   "time_date_stamp": "0x10",
   "size_of_image": "0x1000",
   "sizes": { "npc": "0x100" },
   "sites": {
    "first": { "rva": "0x20", "bytes": "40 57 ?? e8" },
    "shared": { "rva": 64, "bytes": "48 89", "may_be_hooked": true }
   },
   "globals": { "table": "0x800" },
   "fields": { "npc": { "state": ["0x10", 4] }, "other": { "far": ["0x5000", 8] } },
   "values": {
    "state": { "idle": 1, "combat": 3, "script": 6 },
    "task_status": { "failed": 4 },
    "flag": { "frozen": "0x20" },
    "nav_type": { "traverse": [5, 6, 7] }
   },
   "conditions": ["COND_NONE", "COND_SEE_ENEMY", "COND_BLOCKED"],
   "schedules": ["SCHED_NONE", "SCHED_A", "SCHED_B", "SCHED_COVER", "SCHED_FAIL"],
   "drop_schedule": [
    { "at": "0x20", "size": 8, "value": 0 },
    { "at": "0x28", "size": 8, "copy_from": "0x30" }
   ]
  },
  { "id": "broken", "time_date_stamp": 2, "size_of_image": "0x1000", "sites": { "unchecked": { "rva": 1 } } },
  { "id": "outside", "time_date_stamp": 3, "size_of_image": "0x1000", "sizes": { "npc": 16 },
    "fields": { "npc": { "state": [14, 4] } } }
 ]
})";

const Build* test_build(BuildTable& table)
{
    Problems problems;
    read_builds(kBindings, table, problems);
    return table.find(0x10, 0x1000);
}

Snapshot at(double time, int state, int schedule)
{
    Snapshot now;
    now.key = 1;
    now.handle = 100;
    now.time = time;
    now.state = state;
    now.schedule = schedule;
    return now;
}

bool settings_of(const char* text, const Build& build, WatchdogSettings& out)
{
    Problems problems, notes;
    const bool good = read_watchdog(text, build, out, problems, notes);
    for (const std::string& problem : problems)
        std::printf("  %s\n", problem.c_str());
    return good;
}

void bindings_tests()
{
    const std::vector<int> bytes = parse_bytes("40 57 ?? e8");
    check(bytes.size() == 4 && bytes[0] == 0x40 && bytes[2] == kAnyByte && bytes[3] == 0xe8, "bytes: reads a pattern");
    check(parse_bytes("40 5").empty() && parse_bytes("zz").empty(), "bytes: refuses a malformed pattern");
    check(parse_bytes("?? ??").empty(), "bytes: refuses a pattern that checks nothing");

    BuildTable table;
    Problems problems;
    check(read_builds(kBindings, table, problems), "bindings: reads the table");
    check(table.builds.size() == 1, "bindings: leaves out every build with a mistake");
    check(problems.size() == 2, "bindings: reports each mistake");
    check(table.find(0x10, 0x1000) && !table.find(0x10, 0x2000) && !table.find(2, 0x1000),
          "bindings: finds a build by time stamp and image size only");
    const Build* const build = table.find(0x10, 0x1000);
    if (!build)
        return;
    const Site* const first = build->site("first");
    const Site* const shared = build->site("shared");
    check(first && first->rva == 0x20 && first->bytes.size() == 4 && !first->may_be_hooked, "bindings: site");
    check(shared && shared->rva == 64 && shared->may_be_hooked, "bindings: site that may be hooked");
    const Field* const state = build->field("npc.state");
    check(state && state->at == 0x10 && state->size == 4 && !build->field("npc.missing"), "bindings: field");
    std::uint32_t address = 0, size = 0;
    check(build->global("table", address) && address == 0x800 && build->size("npc", size) && size == 0x100,
          "bindings: global and size");
    std::int64_t number = 0;
    const std::vector<std::int64_t>* const traverse = build->list("nav_type.traverse");
    check(build->value("flag.frozen", number) && number == 0x20 && traverse && traverse->size() == 3,
          "bindings: value and list");
    check(build->condition("COND_SEE_ENEMY") == 1 && build->condition("see_enemy") == 1 &&
              build->condition("COND_MISSING") < 0,
          "bindings: condition by name, with or without prefix");
    check(build->schedule("SCHED_COVER") == 3 && build->schedule("cover") == 3, "bindings: schedule by name");
    check(build->drop_schedule.size() == 2 && build->drop_schedule[1].copy && build->drop_schedule[1].from == 0x30,
          "bindings: drop_schedule steps");

    BuildTable none;
    Problems syntax;
    check(!read_builds("{ \"builds\": [", none, syntax) && !syntax.empty(), "bindings: reports a syntax error");
}

void selector_tests()
{
    check(selector_key("CNPC_Soldier::SelectSchedule_Flinch") == "flinch" && selector_key("Flinch") == "flinch",
          "selectors: 1 key for every spelling");
    const char behavior[] = "// comment\n"
                            "Selector Common\n"
                            "\tFallToGround\n"
                            "\tFlinch // reacts\n"
                            "Selector_End\n"
                            "Selector Combat\n"
                            "\tChaseEnemy\n"
                            "Selector_End\n";
    const std::vector<std::string> common = block_selectors(behavior, "common");
    check(common.size() == 2 && common[0] == "FallToGround" && common[1] == "Flinch",
          "selectors: reads 1 block of a behavior file");
    check(block_selectors(behavior, "Missing").empty(), "selectors: a missing block gives nothing");
}

// S05: the aim ray that ends on nearby level geometry.
void aim_tests(const Build& build)
{
    constexpr char text[] = R"({
     "detectors": [
      { "id": "wall", "type": "sustained",
        "when": { "has_enemy": true, "aim_free_below": 0.5, "aim_reading_seconds": 1 },
        "for": { "decisions": 3 },
        "ladder": [ { "request": "change_position", "fallback": "reselect" } ] }
     ]
    })";
    WatchdogSettings settings;
    check(settings_of(text, build, settings) && settings.detectors.size() == 1 &&
              settings.detectors[0].when.aim_free_below == 0.5,
          "watchdog: reads an aim ray detector");
    if (settings.detectors.size() != 1)
        return;
    Watchdog watchdog;
    watchdog.configure(settings);
    std::vector<Firing> fired;
    Snapshot now = at(0, 3, 1);
    now.has_enemy = true;
    const auto step = [&](int count, bool reading) {
        for (int i = 0; i < count; ++i)
        {
            now.time += 0.1;
            if (reading)
                now.aim_time = now.time;
            watchdog.decision(now, fired);
        }
    };
    step(4, false);
    check(fired.empty(), "aim: without a reading of the ray nothing fires");
    now.aim_free = 300;
    now.aim_target = 400;
    step(4, true);
    check(fired.empty(), "aim: a ray that is free most of the way is fine");
    now.aim_free = 40;
    step(3, true);
    check(fired.empty(), "aim: silent before the span is over");
    step(1, true);
    check(fired.size() == 1 && fired[0].request == Request::change_position,
          "aim: a ray that ends on geometry near him for the span fires");
    watchdog.removed(now.key);
    fired.clear();
    step(2, true);
    now.time += 2;
    step(3, false);
    check(fired.empty(), "aim: an old reading says nothing");
}

// What his planner says of him keeps the watchdog from taking a plan for a man who is stuck.
void planner_fact_tests(const Build& build)
{
    constexpr char text[] = R"({
     "detectors": [
      { "id": "idle", "type": "sustained", "when": { "fire_held": false }, "for": { "decisions": 3 } },
      { "id": "aim", "type": "sustained", "when": { "relocating": false }, "for": { "decisions": 3 } }
     ]
    })";
    WatchdogSettings settings;
    check(settings_of(text, build, settings) && settings.detectors.size() == 2,
          "watchdog: reads what the planner is asked for");
    Watchdog watchdog;
    watchdog.configure(settings);
    std::vector<Firing> fired;
    Snapshot now = at(0, 3, 1);
    const auto step = [&](int count) {
        for (int i = 0; i < count; ++i)
        {
            now.time += 0.1;
            watchdog.decision(now, fired);
        }
    };
    now.fire_held = now.relocating = true;
    step(20);
    check(fired.empty(), "watchdog: a held fire is not idle and a man on his way has no wrong place");
    now.fire_held = false;
    step(4);
    check(fired.size() == 1 && fired[0].id == "idle", "watchdog: he is idle once nothing holds his fire");
    now.relocating = false;
    now.fire_held = true;
    fired.clear();
    step(4);
    check(fired.size() == 1 && fired[0].id == "aim", "watchdog: his place counts again when he is there");
}

void mask_lift_tests(const Build& build)
{
    constexpr char text[] = R"({
     "mask": { "for": { "decisions": 30 } },
     "detectors": [ { "id": "idle", "type": "sustained", "when": {}, "for": { "decisions": 300 } } ]
    })";
    WatchdogSettings settings;
    check(settings_of(text, build, settings), "watchdog: reads a mask of 30 decisions");
    Watchdog watchdog;
    watchdog.configure(settings);
    std::vector<Firing> fired;
    Snapshot now = at(0, 3, 1);
    const auto decide = [&] {
        now.time += 0.1;
        watchdog.decision(now, fired);
    };
    decide();
    check(!watchdog.chosen(now.key, 1) && !watchdog.chosen(now.key, 1), "mask: without one nothing is lifted");
    watchdog.add_mask(now.key, "SelectSchedule_A", now.time);
    check(!watchdog.chosen(now.key, 1) && watchdog.has_masks(now.key), "mask: the first choice under it stands");
    check(watchdog.chosen(now.key, 2) && !watchdog.has_masks(now.key),
          "mask: a choice that ended in the decision that made it lifts it");
    watchdog.add_mask(now.key, "SelectSchedule_A", now.time);
    watchdog.chosen(now.key, 1);
    decide();
    check(watchdog.chosen(now.key, 1) && !watchdog.has_masks(now.key),
          "mask: the same choice again at the next decision lifts it");
    watchdog.add_mask(now.key, "SelectSchedule_A", now.time);
    watchdog.chosen(now.key, 1);
    decide();
    decide();
    check(!watchdog.chosen(now.key, 1) && watchdog.has_masks(now.key), "mask: a choice that lasted keeps it");
}

void sustained_tests(const Build& build)
{
    constexpr char text[] = R"({
     "mode": "act",
     "exempt": { "states": ["script"], "flags": ["frozen"], "traversing": true },
     "detectors": [
      { "id": "idle", "type": "sustained",
        "when": { "states": ["combat"], "all": ["COND_SEE_ENEMY"], "still_radius": 10, "no_attack": true },
        "for": { "decisions": 3 }, "quiet": { "decisions": 10 },
        "ladder": [
         { "request": "replan", "fallback": "reselect" },
         { "request": "change_position", "fallback": "mask" },
         { "request": "safe_plan", "fallback": "prefer", "schedule": "SCHED_COVER", "needs": { "has_enemy": true } }
        ] }
     ]
    })";
    WatchdogSettings settings;
    check(settings_of(text, build, settings), "watchdog: reads a sustained detector");
    if (settings.detectors.size() != 1)
        return;
    check(settings.detectors[0].ladder[2].schedule == 3 && settings.exempt_flags == 0x20 &&
              settings.exempt_states.size() == 1 && settings.exempt_states[0] == 6,
          "watchdog: names become the game build's numbers");

    Watchdog watchdog;
    watchdog.configure(settings);
    std::vector<Firing> fired;
    Snapshot now = at(0, 3, 1);
    now.conditions[0] = 1u << 1;
    const auto step = [&](int count) {
        for (int i = 0; i < count; ++i)
        {
            now.time += 0.1;
            watchdog.decision(now, fired);
        }
    };
    step(3);
    check(fired.empty(), "sustained: silent before the span is over");
    step(1);
    check(fired.size() == 1 && fired[0].rung == 0 && fired[0].request == Request::replan &&
              fired[0].fallback == Fallback::reselect,
          "sustained: fires with the first step");
    step(4);
    check(fired.size() == 2 && fired[1].rung == 1 && fired[1].fallback == Fallback::mask,
          "sustained: the next firing takes the next step");
    step(4);
    check(fired.size() == 3 && fired[2].fallback == Fallback::mask,
          "sustained: a step whose needs are not met gives way to the one before");
    now.has_enemy = true;
    step(4);
    check(fired.size() == 4 && fired[3].fallback == Fallback::prefer && fired[3].schedule == 3,
          "sustained: the last step repeats");
    check(watchdog.fired()[0] == 4 && watchdog.tracked() == 1, "watchdog: counts firings and NPCs");

    // Each part below starts on a fresh NPC, so no earlier run reaches into it.
    const auto fresh = [&] {
        watchdog.removed(now.key);
        fired.clear();
        now = at(now.time, 3, 1);
        now.conditions[0] = 1u << 1;
    };
    fresh();
    step(3);
    now.origin[0] += 50;
    step(3);
    check(fired.empty(), "sustained: moving away starts the run again");
    step(1);
    check(fired.size() == 1, "sustained: the new run fires after its own span");

    fresh();
    step(3);
    now.last_attack = now.time;
    step(3);
    check(fired.empty(), "sustained: an attack starts the run again");

    fresh();
    step(3);
    now.conditions[0] = 0;
    step(1);
    now.conditions[0] = 1u << 1;
    step(3);
    check(fired.empty(), "sustained: a break in the condition starts the run again");

    // Exempt decisions are not the NPC's own outcome.
    fresh();
    now.state = 6;
    step(8);
    now.state = 3;
    now.flags = 0x20;
    step(8);
    now.flags = 0;
    now.traversing = true;
    step(8);
    check(fired.empty(), "exempt: script state, frozen flag and traversing are left alone");

    // After the quiet span the ladder starts again.
    fresh();
    step(8);
    check(fired.size() == 2 && fired[1].rung == 1, "quiet: firings in a row climb the ladder");
    now.conditions[0] = 0;
    step(10);
    now.conditions[0] = 1u << 1;
    fired.clear();
    step(4);
    check(fired.size() == 1 && fired[0].rung == 0, "quiet: after a quiet span the ladder starts again");

    // Another entity at the same address is another NPC.
    fresh();
    step(3);
    now.handle = 200;
    step(3);
    check(fired.empty(), "identity: a new handle under the same key starts from nothing");
    watchdog.removed(now.key);
    check(watchdog.tracked() == 0, "identity: a removed NPC is forgotten");
    step(1);
    watchdog.prune([](std::uint64_t, std::uint32_t handle) { return handle != 200; });
    check(watchdog.tracked() == 0, "identity: prune drops what is no longer alive");
}

void excepted_tests(const Build& build)
{
    constexpr char text[] = R"({
     "detectors": [
      { "id": "wall", "type": "sustained", "when": { "states": ["combat"], "not_schedules": ["SCHED_COVER"] },
        "for": { "decisions": 3 }, "quiet": { "decisions": 10 },
        "ladder": [ { "fallback": "reselect" } ] }
     ]
    })";
    WatchdogSettings settings;
    check(settings_of(text, build, settings), "watchdog: reads schedules a detector passes over");
    for (const int schedule : {3, 1})
    {
        Watchdog watchdog;
        watchdog.configure(settings);
        std::vector<Firing> fired;
        for (int i = 1; i <= 6; ++i)
            watchdog.decision(at(i * 0.1, 3, schedule), fired);
        check(fired.empty() == (schedule == 3), "watchdog: a detector is silent only in the schedules it passes over");
    }
}

void alternation_tests(const Build& build)
{
    constexpr char text[] = R"({
     "detectors": [
      { "id": "thrash", "type": "alternation", "changes": 4, "within": { "decisions": 20 },
        "ladder": [ { "fallback": "mask" } ] }
     ]
    })";
    WatchdogSettings settings;
    check(settings_of(text, build, settings), "watchdog: reads an alternation detector");
    Watchdog watchdog;
    watchdog.configure(settings);
    std::vector<Firing> fired;
    double time = 0;
    const auto run = [&](int schedule, const char* selector = "") {
        Snapshot now = at(time += 0.1, 3, schedule);
        now.selector = selector;
        watchdog.decision(now, fired);
    };
    for (const int schedule : {1, 2, 3, 1, 2})
        run(schedule);
    check(fired.empty(), "alternation: 3 schedules in turn are not a flip");
    run(1);
    check(fired.empty(), "alternation: silent before enough changes");
    run(2, "SelectSchedule_Chase");
    check(fired.size() == 1 && fired[0].selector == "SelectSchedule_Chase", "alternation: fires on A B A B");
    fired.clear();
    for (int i = 0; i < 4; ++i)
    {
        run(1);
        for (int wait = 0; wait < 9; ++wait)
            run(-1);
        run(2);
        for (int wait = 0; wait < 9; ++wait)
            run(-1);
    }
    check(fired.empty(), "alternation: slow changes are outside the span");

    // Burst fire: 1 selector takes turns between the burst and the wait for the next one.
    const auto fires = [&](const char* first, const char* second, bool attacks) {
        Watchdog fresh;
        fresh.configure(settings);
        std::vector<Firing> out;
        for (int i = 0; i < 12; ++i)
        {
            Snapshot now = at(100 + i * 0.1, 3, 1 + i % 2);
            now.selector = i % 2 ? second : first;
            now.last_attack = attacks ? now.time : 0;
            fresh.decision(now, out);
        }
        return !out.empty();
    };
    check(!fires("RangeAttack", "RangeAttack", true), "alternation: the bursts of 1 attack are no flip");
    check(fires("RangeAttack", "RangeAttack", false), "alternation: 1 selector without an attack is a flip");
    check(fires("RangeAttack", "Chase", true), "alternation: 2 selectors are a flip, attack or not");
    check(fires("", "", true), "alternation: unknown selectors are a flip");

    // Masks.
    watchdog.set_protected({"SelectSchedule_Flinch"});
    check(!watchdog.add_mask(1, "CNPC_X::Flinch", time), "mask: a protected selector is never masked");
    check(!watchdog.add_mask(1, "", time) && !watchdog.add_mask(99, "Chase", time),
          "mask: needs a selector and a tracked NPC");
    check(watchdog.add_mask(1, "SelectSchedule_Chase", time) && watchdog.has_masks(1) && watchdog.masked(1, "chase") &&
              !watchdog.masked(1, "Flinch"),
          "mask: leaves out the selector by any spelling");
    run(1);
    check(!watchdog.has_masks(1), "mask: without a span it covers the next choice only");
    watchdog.add_mask(1, "Chase", time);
    watchdog.clear_masks(1);
    check(!watchdog.has_masks(1), "mask: can be lifted");
    check(watchdog.take_preferred(1) == -1, "prefer: nothing by default");
    watchdog.set_preferred(1, 3);
    check(watchdog.take_preferred(1) == 3 && watchdog.take_preferred(1) == -1, "prefer: taken once");
}

void failures_tests(const Build& build)
{
    constexpr char text[] = R"({
     "mask": { "for": { "decisions": 5 }, "fail_schedules": ["SCHED_FAIL"] },
     "detectors": [
      { "id": "paths", "type": "failures", "count": 2, "within": { "decisions": 10 }, "path_failed": true,
        "ladder": [ { "request": "change_position", "fallback": "mask" } ] }
     ]
    })";
    WatchdogSettings settings;
    check(settings_of(text, build, settings), "watchdog: reads a failures detector");
    check(settings.failed_status == 4 && settings.fail_schedules.size() == 1 && settings.fail_schedules[0] == 4,
          "watchdog: failure status and fail schedules come from the game build");
    Watchdog watchdog;
    watchdog.configure(settings);
    std::vector<Firing> fired;
    double time = 0;
    const auto run = [&](int status, std::uint32_t path_fail) {
        Snapshot now = at(time += 0.1, 3, 1);
        now.task_status = status;
        now.path_fail = path_fail;
        watchdog.decision(now, fired);
    };
    run(4, 0);
    run(1, 0);
    run(4, 0);
    check(fired.empty(), "failures: a failure without a path failure is not counted");
    run(1, 0);
    run(4, 7);
    run(4, 7);
    run(4, 7);
    check(fired.empty(), "failures: 1 failure that lasts is counted once");
    run(1, 0);
    run(4, 7);
    check(fired.size() == 1 && fired[0].request == Request::change_position, "failures: fires at the count");
    fired.clear();
    run(1, 0);
    run(4, 7);
    for (int i = 0; i < 12; ++i)
        run(1, 0);
    run(4, 7);
    check(fired.empty(), "failures: old failures fall out of the span");

    watchdog.add_mask(1, "Chase", time);
    for (int i = 0; i < 4; ++i)
        run(1, 0);
    check(watchdog.has_masks(1), "mask: stays for its span");
    run(1, 0);
    check(!watchdog.has_masks(1), "mask: ends with its span");
}

void refusal_tests(const Build& build)
{
    WatchdogSettings settings;
    settings.summary_seconds = 123;
    Problems problems, notes;
    const auto refused = [&](const char* text) {
        problems.clear();
        return !read_watchdog(text, build, settings, problems, notes) && !problems.empty();
    };
    check(refused(R"({ "detectors": [ { "id": "a", "type": "sustained" } ] })"), "refuses: sustained without a span");
    check(refused(R"({ "detectors": [ { "id": "a", "type": "alternation", "changes": 2 } ] })"),
          "refuses: an alternation that cannot show a flip");
    check(refused(R"({ "detectors": [ { "id": "a", "type": "sustained", "for": { "decisions": 1 },
                       "when": { "all": ["COND_MISSING"] } } ] })"),
          "refuses: a condition the game build does not have");
    check(refused(R"({ "detectors": [ { "id": "a", "type": "sustained", "for": { "seconds": 1 },
                       "ladder": [ { "fallback": "prefer" } ] } ] })"),
          "refuses: prefer without a schedule");
    check(refused(R"({ "mode": "sometimes", "detectors": [] })"), "refuses: an unknown mode");
    check(refused(R"({ "mode": "act" })"), "refuses: a file without detectors");
    check(settings.summary_seconds == 123, "refuses: a refused file changes nothing");

    notes.clear();
    problems.clear();
    read_watchdog(R"({ "surprise": 1, "detectors": [] })", build, settings, problems, notes);
    check(problems.empty() && notes.size() == 1, "notes: an unknown key is reported and the file is used");

    constexpr char seconds[] = R"({ "mode": "observe", "detectors": [
      { "id": "slow", "type": "sustained", "for": { "decisions": 2, "seconds": 5 } } ] })";
    check(settings_of(seconds, build, settings) && !settings.act, "watchdog: reads observe mode");
    Watchdog watchdog;
    watchdog.configure(settings);
    std::vector<Firing> fired;
    for (int i = 0; i <= 4; ++i)
        watchdog.decision(at(i, 3, 1), fired);
    check(fired.empty(), "span: decisions alone are not enough when seconds are asked too");
    watchdog.decision(at(5, 3, 1), fired);
    check(fired.size() == 1 && fired[0].request == Request::none && fired[0].fallback == Fallback::none,
          "span: over when both limits are reached, and a detector without a ladder only reports");
}

// The files the plugin ships have to be readable by the code that ships with them.
void profile_tests(const std::filesystem::path& folder)
{
    std::string text;
    BuildTable table;
    Problems problems, notes;
    if (!read_file(folder / "bindings.json", text))
    {
        std::printf("FAIL profile: %s was not found. Run from the repo root or pass the profile folder\n",
                    (folder / "bindings.json").string().c_str());
        ++g_failed;
        return;
    }
    check(read_builds(text, table, problems) && problems.empty(), "profile: bindings.json has no mistake");
    for (const std::string& problem : problems)
        std::printf("  %s\n", problem.c_str());
    const bool watchdog_read = read_file(folder / "watchdog.json", text);
    check(watchdog_read && !table.builds.empty(), "profile: watchdog.json is there");
    for (const Build& build : table.builds)
    {
        WatchdogSettings settings;
        problems.clear();
        notes.clear();
        const bool good = watchdog_read && read_watchdog(text, build, settings, problems, notes);
        for (const std::string& line : problems)
            std::printf("  %s\n", line.c_str());
        for (const std::string& line : notes)
            std::printf("  %s\n", line.c_str());
        check(good && notes.empty() && !settings.detectors.empty(), "profile: watchdog.json fits every game build");
        check(!build.drop_schedule.empty() && build.site("gather_conditions") && build.field("npc.state"),
              "profile: a game build has what decisions need");
    }
    for (const char* file : {"hooks.json", "patrol.json"})
    {
        rapidjson::Document json;
        std::string error;
        check(read_file(folder / file, text) && parse_json(text, json, error) && json.IsObject(), file);
    }
}
} // namespace

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0); // a crash keeps every line before it
    bindings_tests();
    selector_tests();
    BuildTable table;
    if (const Build* const build = test_build(table))
    {
        sustained_tests(*build);
        planner_fact_tests(*build);
        mask_lift_tests(*build);
        aim_tests(*build);
        excepted_tests(*build);
    alternation_tests(*build);
        failures_tests(*build);
        refusal_tests(*build);
    }
    else
        check(false, "the test build is readable");
    g_profile = argc > 1 ? std::filesystem::path(argv[1]) : std::filesystem::path("plugins/npc_intellect/profile");
    profile_tests(g_profile);
    std::sort(suites().begin(), suites().end());
    for (const auto& [name, run] : suites())
    {
        std::printf("-- %s\n", name.c_str());
        run();
    }
    std::printf("%d failed\n", g_failed);
    return g_failed;
}
