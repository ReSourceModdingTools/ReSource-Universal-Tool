// Behavior watchdog: notices when an NPC keeps getting a bad outcome and says what to do about it.
// Engine-free. It is fed 1 snapshot per decision of an NPC and answers with firings; the plugin side reads the
// snapshot from the game and carries the firings out. Every detector, threshold and reaction is data (watchdog.json).
// Thresholds are counted in the NPC's own decisions or in game seconds, never in frames.
#pragma once

#include <cstdint>
#include <deque>
#include <iterator>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "../core/bindings.hpp"

namespace npci
{
// What the watchdog sees of an NPC at 1 decision.
struct Snapshot
{
    std::uint64_t key = 0;    // the caller's identity of the NPC
    std::uint32_t handle = 0; // entity handle; another handle under the same key is another NPC
    double time = 0;          // game time in seconds
    int state = 0;
    std::uint32_t conditions[3] = {};
    int schedule = -1; // id of the running schedule, -1 without one
    int task_status = 0;
    std::uint32_t flags = 0;
    bool has_goal = false;
    bool traversing = false;
    bool has_enemy = false;
    std::uint32_t path_fail = 0; // reason of the last path failure, 0 for none
    float origin[3] = {};
    double last_attack = 0; // game time of the NPC's own last attack
    std::string selector;   // selector that chose the running schedule, empty when unknown
    // The last reading of his aim ray: units free until level geometry, units to what he aims at, and when it was
    // taken. aim_target below 0: no reading.
    float aim_free = -1;
    float aim_target = -1;
    double aim_time = 0;
    // What his planner says of him: on his way to another place it chose, and told not to fire. False without one.
    bool relocating = false;
    bool fire_held = false;
};

// What a planner module is asked for first.
enum class Request
{
    none,
    replan,
    change_position,
    safe_plan
};

// What happens when no module answers the request.
enum class Fallback
{
    none,
    reselect, // drop the schedule so the NPC chooses again
    mask,     // the same, and the selector that led here is left out for a while
    prefer    // the same, and the next choice is the schedule named in the step
};

// A span is over when every limit that is set has been reached.
struct Span
{
    std::int64_t decisions = 0;
    double seconds = 0;
    bool set() const
    {
        return decisions > 0 || seconds > 0;
    }
};

struct When
{
    std::vector<int> states; // empty: every state
    std::vector<int> not_schedules; // schedules that look like this on purpose
    std::uint32_t all[3] = {};
    std::uint32_t any[3] = {};
    std::uint32_t none[3] = {};
    bool has_any = false;
    int has_goal = -1; // -1: does not matter, 0: must not, 1: must
    int has_enemy = -1;
    int relocating = -1;
    int fire_held = -1;
    // Sustained detectors only. The NPC has to stay within this distance of where the run began; negative: off.
    double still_radius = -1;
    // Sustained detectors only. The NPC has not attacked since the run began.
    bool no_attack = false;
    // His aim ray ends on level geometry before this share of the way to what he aims at; negative: off.
    double aim_free_below = -1;
    // A reading of the aim ray older than this many seconds says nothing; 0: any age.
    double aim_reading_seconds = 0;
};

struct Step
{
    Request request = Request::none;
    Fallback fallback = Fallback::none;
    int schedule = -1; // for Fallback::prefer
    bool has_needs = false;
    When needs;
};

struct Detector
{
    enum class Type
    {
        sustained,   // `when` holds without a break for `span`
        alternation, // the last `count` schedule changes flip between 2 schedules inside `span`
        failures     // `count` task failures inside `span`
    };
    std::string id;
    Type type = Type::sustained;
    When when;
    Span span;
    std::int64_t count = 0;
    bool path_failed = false; // failures only: count a failure only when a path failure is recorded
    std::vector<Step> ladder; // 1 step per firing in a row; the last step repeats
    Span quiet;               // without a firing for this long, the ladder starts again
};

struct WatchdogSettings
{
    bool act = true; // false: observe only, firings are logged and counted but nothing is changed
    bool log_each_firing = true;
    double summary_seconds = 0; // 0: no summary lines
    std::vector<int> exempt_states;
    std::uint32_t exempt_flags = 0;
    bool exempt_traversing = true;
    Span mask_span; // how long a masked selector stays out
    std::vector<int> fail_schedules;
    int failed_status = -1;
    // Selectors that are never masked: those of 1 block of the game's behavior files, plus the ones listed.
    std::string behavior_folder;
    std::string behavior_pattern;
    std::string behavior_block;
    std::vector<std::string> protected_also;
    std::vector<Detector> detectors;
};

// `problems`: the file cannot be used, `out` is left alone. `notes`: used all the same, worth a log line.
bool read_watchdog(std::string_view text, const Build& build, WatchdogSettings& out, Problems& problems,
                   Problems& notes);

struct Firing
{
    std::size_t detector = 0;
    std::string id;
    std::uint32_t rung = 0;
    Request request = Request::none;
    Fallback fallback = Fallback::none;
    int schedule = -1;
    std::string selector;
};

const char* name_of(Request request);
const char* name_of(Fallback fallback);

// "SelectSchedule_Flinch", "Flinch" and "CNPC_X::Flinch" are 1 selector: the bare name in lower case.
std::string selector_key(std::string_view name);

// The selector names of 1 block ("Selector <block>" to "Selector_End") of a behavior file's text.
std::vector<std::string> block_selectors(std::string_view behavior_text, std::string_view block);

class Watchdog
{
  public:
    // Forgets every NPC: the detectors of the new settings are other detectors.
    void configure(WatchdogSettings settings);
    const WatchdogSettings& settings() const
    {
        return settings_;
    }
    void set_protected(const std::vector<std::string>& selectors);
    bool is_protected(std::string_view selector) const;

    // 1 decision of 1 NPC. Appends the detectors that fire now.
    void decision(const Snapshot& now, std::vector<Firing>& out);
    void removed(std::uint64_t key);
    void clear();
    // Drops every NPC for which `alive(key, handle)` is false.
    template <class Alive> void prune(Alive alive)
    {
        for (auto at = records_.begin(); at != records_.end();)
            at = alive(at->first, at->second.handle) ? std::next(at) : records_.erase(at);
    }

    // False when the selector is protected, unknown or the NPC is not tracked.
    bool add_mask(std::uint64_t key, std::string_view selector, double time);
    bool has_masks(std::uint64_t key) const;
    bool masked(std::uint64_t key, std::string_view selector) const;
    void clear_masks(std::uint64_t key);
    // A schedule was chosen for him. When what he chose under a mask ended at once, in the decision that chose it or
    // by the next, the mask leaves him nothing he can do: every mask of his is lifted. True when that happened.
    bool chosen(std::uint64_t key, int schedule);
    // The schedule the NPC's next choice should be, taken once. -1 for none.
    void set_preferred(std::uint64_t key, int schedule);
    int take_preferred(std::uint64_t key);

    std::size_t tracked() const
    {
        return records_.size();
    }
    // Firings per detector since configure, in the order of settings().detectors.
    const std::vector<std::uint64_t>& fired() const
    {
        return fired_;
    }

  private:
    struct Stamp
    {
        std::uint64_t decision = 0;
        double time = 0;
        int schedule = -1;
        std::string selector = {}; // of a schedule change, empty when unknown
    };
    struct Run
    {
        bool running = false;
        Stamp start;
        float anchor[3] = {};
        std::uint32_t rung = 0;
        bool fired = false;
        Stamp last_fire;
        std::deque<Stamp> events;
    };
    struct Mask
    {
        std::string selector;
        Stamp since;
    };
    struct Record
    {
        std::uint32_t handle = 0;
        std::uint64_t decisions = 0;
        int schedule = -1;
        bool was_failed = false;
        std::deque<Stamp> changes;
        std::vector<Run> runs;
        std::vector<Mask> masks;
        int preferred = -1;
        Stamp choice; // the last one made under a mask
    };

    Record& record_of(const Snapshot& now);
    void fire(std::size_t index, Record& record, Run& run, const Snapshot& now, std::vector<Firing>& out);

    WatchdogSettings settings_;
    std::vector<std::string> protected_;
    std::unordered_map<std::uint64_t, Record> records_;
    std::vector<std::uint64_t> fired_;
    std::size_t history_ = 0; // schedule changes kept per NPC: the largest count any alternation detector asks for
};
} // namespace npci
