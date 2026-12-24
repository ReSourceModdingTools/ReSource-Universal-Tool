#include "legibility_core.hpp"

#include <algorithm>
#include <iterator>

namespace npci
{
bool read_legibility(const Json& object, LegibilitySettings& out, Problems& problems)
{
    const std::string where = "legibility";
    const std::size_t before = problems.size();
    report_unknown_keys(object,
                        {"enabled", "salience", "soldier_seconds", "squad_seconds", "pause_seconds", "stealth_silent",
                         "aware_shortens", "repeat_seconds", "squad_repeat_seconds"},
                        where, problems);
    LegibilitySettings settings;
    flag(object, "enabled", settings.enabled);
    flag(object, "stealth_silent", settings.stealth_silent);
    read_number(object, "salience", 0, true, settings.salience, where, problems);
    read_number(object, "soldier_seconds", 0, true, settings.soldier_seconds, where, problems);
    read_number(object, "squad_seconds", 0, true, settings.squad_seconds, where, problems);
    read_number(object, "repeat_seconds", 0, false, settings.repeat_seconds, where, problems);
    read_number(object, "squad_repeat_seconds", 0, false, settings.squad_repeat_seconds, where, problems);
    read_number(object, "pause_seconds", 0, true, settings.pause_seconds, where, problems);
    read_number(object, "aware_shortens", 0, true, settings.aware_shortens, where, problems);
    if (settings.aware_shortens > 1)
        problems.push_back(where + ": aware_shortens is a part, from 0 to 1");
    if (problems.size() != before)
        return false;
    out = settings;
    return true;
}

void Legibility::configure(const LegibilitySettings& settings)
{
    settings_ = settings;
}

bool Legibility::repeats(const Intent& intent, double now) const
{
    const auto recent = [&](const auto& times, auto key, double seconds) {
        const auto known = times.find({key, intent.gesture});
        return known != times.end() && now >= known->second && now - known->second < seconds;
    };
    return !intent.urgent && (recent(soldier_signs_, intent.who, settings_.repeat_seconds) ||
                              (intent.squad != kNoSquad &&
                               recent(squad_signs_, intent.squad, settings_.squad_repeat_seconds)));
}

void Legibility::shown(const Intent& intent, double now)
{
    soldier_signs_[{intent.who, intent.gesture}] = now;
    if (intent.squad != kNoSquad)
        squad_signs_[{intent.squad, intent.gesture}] = now;
}

Signal Legibility::choose(const Intent& intent, double now)
{
    Signal signal = decide(intent, now);
    if (!signal.gesture.empty())
        shown(intent, now);
    return signal;
}

Signal Legibility::decide(const Intent& given, double now)
{
    Intent intent = given;
    if (!intent.gesture.empty() && repeats(intent, now))
        intent.gesture.clear();
    Signal signal;
    signal.voice = intent.has_line;
    if (intent.stealth && settings_.stealth_silent)
    {
        signal.voice = false;
        signal.gesture = intent.gesture;
        signal.reason = "stealth";
        return signal;
    }
    // Without a line the hand signal is how the squad itself learns of it, so it is not held back.
    if (!intent.has_line)
        signal.gesture = intent.gesture;
    if (!settings_.enabled || intent.salience < settings_.salience || (!intent.seen && !intent.heard))
        return signal;
    // Showing it to somebody who does not know of him would only give him away.
    if (intent.unaware)
        return signal;
    const auto recent = [now](const auto& times, auto key, double seconds) {
        const auto known = times.find(key);
        return known != times.end() && now >= known->second && now - known->second < seconds;
    };
    if (recent(soldier_, intent.who, settings_.soldier_seconds) ||
        (intent.squad != kNoSquad && recent(squad_, intent.squad, settings_.squad_seconds)))
        return signal;
    if (!intent.seen || intent.gesture.empty())
        return signal;
    signal.gesture = intent.gesture;
    signal.pause = settings_.pause_seconds *
                   (1 - settings_.aware_shortens * std::min(1.0, std::max(0.0, intent.awareness)));
    soldier_[intent.who] = now;
    if (intent.squad != kNoSquad)
        squad_[intent.squad] = now;
    return signal;
}

void Legibility::forget(Handle who)
{
    soldier_.erase(who);
    for (auto at = soldier_signs_.begin(); at != soldier_signs_.end();)
        at = at->first.first == who ? soldier_signs_.erase(at) : std::next(at);
}

void Legibility::squad_ended(SquadId squad)
{
    squad_.erase(squad);
    for (auto at = squad_signs_.begin(); at != squad_signs_.end();)
        at = at->first.first == squad ? squad_signs_.erase(at) : std::next(at);
}

void Legibility::clear()
{
    soldier_.clear();
    squad_.clear();
    soldier_signs_.clear();
    squad_signs_.clear();
}
} // namespace npci
