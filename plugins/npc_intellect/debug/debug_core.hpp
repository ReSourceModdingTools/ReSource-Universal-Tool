// The game-free half of the debug view: settings, the event recorder, topic texts, counters, shapes of the tick
// and the checks of a run against thresholds from data. Engine-free; the glue draws the shapes and writes the lines.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "../data/settings_json.hpp"
#include "../kernel/types.hpp"

namespace npci
{
// 1 check of a run: a counter against the run time, or 1 statistic of a measure against bounds.
// A share or rate, never a count of things.
struct RunCheck
{
    std::string name;
    std::string counter;
    // The counter may reach this much per minute of run time. 0 means the counter must stay 0.
    double per_minute = 0;
    // Instead of a counter: the measure and which statistic of it is judged: mean, min, max, or p and a
    // percentage such as p50 or p99.
    std::string measure;
    std::string statistic;
    bool has_most = false, has_least = false;
    double at_most = 0, at_least = 0;
};

// The readings of 1 measure, kept as counts in buckets whose width grows with the value, so any quantile is
// known within `accuracy` (a share of the value) without keeping the readings.
class Distribution
{
  public:
    void add(double value, double accuracy);
    std::uint64_t count() const;
    double mean() const;
    double least() const;
    double most() const;
    // quantile 0 to 1. 0 when there is no reading.
    double quantile(double share) const;
    // mean, min, max or p with a percentage. False for another word.
    bool statistic(std::string_view word, double& out) const;

  private:
    std::map<std::int64_t, std::uint64_t> above_, below_; // bucket to readings, values above and below 0
    std::uint64_t zero_ = 0, count_ = 0;
    double sum_ = 0, least_ = 0, most_ = 0, base_ = 0;
};

// debug.json
struct DebugSettings
{
    bool enabled = false;
    bool draw = true;
    bool record_events = true;
    // Event kinds to record, as patterns ("order." takes every order). Empty records every kind.
    std::vector<std::string> kinds;
    // Only these squads and soldiers are shown. Empty shows all.
    std::vector<std::int64_t> squads;
    std::vector<std::int64_t> soldiers;
    // Where the log goes, relative to the game folder. Empty: the game's console and log only.
    std::string log_file;
    // Seconds between the summary lines (budget, queue, counters). 0 switches the summary off.
    double summary_interval = 0;
    // How exact a quantile of a measure is, as a share of its value. Above 0, below 1.
    double measure_accuracy = 0.01;
    std::vector<RunCheck> checks;
};

bool read_debug_settings(std::string_view text, DebugSettings& out, Problems& problems);

// An event as 1 line of text, and back. The same events always give the same lines, so 2 runs can be compared.
std::string event_line(const Event& event);
bool read_event_line(std::string_view line, Event& out);

struct DebugLine
{
    Vec3 from, to;
    std::uint32_t colour = 0;
    double seconds = 0;
};

class DebugCore
{
  public:
    void configure(const DebugSettings& settings);
    const DebugSettings& settings() const;
    bool on() const;
    bool shows(SquadId squad, Handle soldier) const;
    bool records(std::string_view kind) const;

    void line(const Vec3& from, const Vec3& to, std::uint32_t colour, double seconds);
    void marker(const Vec3& at, float size, std::uint32_t colour, double seconds);
    void text(Handle soldier, SquadId squad, std::string_view topic, std::string_view text);
    void count(std::string_view counter, std::int64_t by);
    void fault(std::string_view counter, Handle soldier, std::string_view detail);
    void declare(std::string_view name);
    void measure(std::string_view name, double value);
    void record(const Event& event);
    // A soldier or squad that is gone: its topics are dropped.
    void forget(Handle soldier);

    std::int64_t counter(std::string_view name) const;
    const std::map<std::string, std::int64_t, std::less<>>& counters() const
    {
        return counters_;
    }
    // The topic texts held for 1 soldier (squad = kNoSquad) or 1 squad (soldier = kNoHandle), topic to text.
    std::map<std::string, std::string> topics(Handle soldier, SquadId squad) const;
    // The summary line when it is due, empty otherwise.
    std::string summary(double now, double allowance, std::size_t waiting_events, std::size_t jobs);
    const std::map<std::string, Distribution, std::less<>>& measures() const
    {
        return measures_;
    }
    // Whether a module declared this counter or measure, or anything was counted or measured under the name.
    bool fed(std::string_view name) const;
    // 1 line per check for a run of `seconds`: PASS or FAIL; SKIP when nobody feeds the counter or the measure
    // has no reading, because then nothing was checked; INFO for a measure check without a bound.
    std::vector<std::string> run_report(double seconds) const;
    // Starts a new run: counters, topics and the summary clock are cleared.
    void reset();

    // Lines to write and shapes to draw since the last call. The glue empties both.
    std::vector<std::string>& lines();
    std::vector<DebugLine>& shapes();

  private:
    DebugSettings settings_;
    std::map<std::string, std::int64_t, std::less<>> counters_;
    std::map<std::string, bool, std::less<>> faults_; // name to "already logged"
    std::map<std::string, Distribution, std::less<>> measures_;
    std::map<std::string, bool, std::less<>> declared_; // kept over runs: modules declare once, at load
    std::map<std::pair<std::uint64_t, std::string>, std::string> topics_;
    std::vector<std::string> lines_;
    std::vector<DebugLine> shapes_;
    double last_summary_ = -1;
    double now_ = 0;
};
} // namespace npci
