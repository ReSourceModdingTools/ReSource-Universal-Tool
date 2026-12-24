#include "alert_core.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace npci
{
bool read_alert_settings(std::string_view text, AlertSettings& out, Problems& problems)
{
    rapidjson::Document json;
    std::string error;
    if (!parse_json(text, json, error))
    {
        problems.push_back("alert: " + error);
        return false;
    }
    SettingsReport report;
    AlertSettings next;
    {
        SettingsSection section(&json, "alert", report);
        std::string format;
        section.words("format", format);
        // Before this one a level was a share. Read as points, nobody would ever get suspicious of anything.
        if (format != "npc-intellect-alert-v2")
            report.errors.push_back("alert: format has to be npc-intellect-alert-v2, with levels from 0 to 100");
        section.points("suspicious_above", next.suspicious_above);
        section.points("relaxed_below", next.relaxed_below);
        section.number("hold", next.hold);
        section.positive("half_life", next.half_life);
        section.positive("combat_hold", next.combat_hold);
        section.points("stand_down_level", next.stand_down_level);
        section.number("after_combat", next.after_combat);
        section.points("after_combat_level", next.after_combat_level);
        section.points("unconfirmed_most", next.unconfirmed_most);
        section.share("report_contact", next.report_contact);
        section.share("report_share", next.report_share);
        section.toggle("raise_game_state", next.raise_game_state);
        section.number("publish_interval", next.publish_interval);
        if (next.relaxed_below >= next.suspicious_above)
            report.errors.push_back("alert: relaxed_below has to be under suspicious_above");
        {
            AlertMemory& memory = next.memory;
            SettingsSection own(section.nested("memory"), "alert.memory", report);
            own.number("seconds", memory.seconds);
            own.number("radius", memory.radius);
            own.number("apart", memory.apart);
            own.points("least", memory.least);
            own.number("stronger", memory.stronger);
            own.number("stronger_most", memory.stronger_most, 1);
            own.number("slower", memory.slower);
            own.number("slower_most", memory.slower_most, 1);
            own.number("longer", memory.longer);
            own.number("longer_most", memory.longer_most, 1);
            own.points("lasting", memory.lasting);
            own.points("lasting_most", memory.lasting_most);
            if (memory.lasting_most >= next.relaxed_below)
                report.errors.push_back("alert.memory: lasting_most has to be under relaxed_below, or nobody relaxes");
        }
        const Json* const stimuli = section.nested("stimuli");
        if (!stimuli || !stimuli->IsObject())
            report.errors.push_back("alert needs the object stimuli");
        else
            for (const auto& entry : json_members(*stimuli))
            {
                const std::string name(entry.name.GetString(), entry.name.GetStringLength());
                StimulusRow row;
                SettingsSection stimulus(&entry.value, "alert.stimuli." + name, report);
                stimulus.points("weight", row.weight);
                stimulus.number("range", row.range);
                stimulus.points("at_least", row.at_least);
                stimulus.toggle("contact", row.contact);
                stimulus.words("says", row.says);
                stimulus.words("sense", row.sense);
                next.stimuli[name] = row;
            }
        const Json* const conditions = section.nested("conditions");
        if (!conditions || !conditions->IsObject())
            report.errors.push_back("alert needs the object conditions");
        else
            for (const auto& entry : json_members(*conditions))
            {
                const std::string name(entry.name.GetString(), entry.name.GetStringLength());
                const std::string row = entry.value.IsString() ? entry.value.GetString() : "";
                if (next.stimuli.contains(row))
                    next.conditions[name] = row;
                else
                    report.errors.push_back("alert.conditions." + name + " has to name a row of stimuli");
            }
    }
    if (!report.finish(problems))
        return false;
    out = std::move(next);
    return true;
}

bool MarkedArea::holds(const Vec3& where) const
{
    const Vec3 way = where - centre;
    if (half.x <= 0)
        return static_cast<double>(distance(where, centre)) <= radius;
    const double turn = yaw * std::numbers::pi / 180;
    const double x = static_cast<double>(way.x), y = static_cast<double>(way.y);
    return std::abs(x * std::cos(turn) + y * std::sin(turn)) <= static_cast<double>(half.x) &&
           std::abs(y * std::cos(turn) - x * std::sin(turn)) <= static_cast<double>(half.y) &&
           std::abs(way.z) <= half.z;
}

double MarkedArea::room() const
{
    if (half.x > 0)
        return 8 * static_cast<double>(half.x) * static_cast<double>(half.y) * static_cast<double>(half.z);
    return 4.0 / 3 * std::numbers::pi * radius * radius * radius;
}

int AlertLadder::remember(const AlertSettings& settings, const Vec3& where, double now, bool add)
{
    const AlertMemory& set = settings.memory;
    std::erase_if(disturbances_, [&](const Disturbance& one) { return now - one.last >= set.seconds; });
    int earlier = 0;
    Disturbance* nearest = nullptr;
    for (Disturbance& one : disturbances_)
    {
        const double away = static_cast<double>(distance(one.where, where));
        if (away > set.radius)
            continue;
        // What still goes on is not an earlier one.
        earlier += now - one.last > set.apart ? one.count : one.count - 1;
        if (!nearest || away < static_cast<double>(distance(nearest->where, where)))
            nearest = &one;
    }
    if (!add || set.seconds <= 0)
        return earlier;
    if (!nearest)
        disturbances_.push_back({where, now, 1});
    else
    {
        if (now - nearest->last > set.apart)
            ++nearest->count;
        nearest->last = now;
    }
    return earlier;
}

double AlertLadder::lasting(const AlertSettings& settings, double now) const
{
    const AlertMemory& set = settings.memory;
    double sum = 0;
    for (const Disturbance& one : disturbances_)
        if (set.seconds > 0)
            sum += set.lasting * one.count * std::clamp(1 - (now - one.last) / set.seconds, 0.0, 1.0);
    return std::min(sum, set.lasting_most);
}

void AlertLadder::wary(const AlertSettings& settings, int earlier, double search)
{
    const AlertMemory& set = settings.memory;
    fades_ = std::max(fades_, std::min(1 + set.slower * earlier, set.slower_most));
    search_ = std::max(search_, std::min(1 + set.longer * earlier, set.longer_most) * search);
}

double AlertLadder::suspicion(const AlertSettings& settings, double now) const
{
    if (level_ == AlertLevel::combat)
        return 1;
    const double age = now - raised_ - settings.hold;
    const double faded = age > 0 ? value_ * std::exp2(-age / (settings.half_life * fades_)) : value_;
    const double value = std::max(faded, lasting(settings, now));
    return now < floor_until_ ? std::max(value, settings.after_combat_level) : value;
}

void AlertLadder::enter(AlertLevel level, double now)
{
    if (level_ == level)
        return;
    level_ = level;
    since_ = now;
}

void AlertLadder::raise(const AlertSettings& settings, double before, double amount, double at_least, const Vec3& where,
                        double now)
{
    // Signs alone never make it certain, and never take away what he had.
    value_ = std::max(before, std::min(std::max(1 - (1 - before) * (1 - amount), at_least), settings.unconfirmed_most));
    // The place to look at is that of the strongest sign, not simply of the last one.
    if (!has_cause_ || amount >= cause_weight_ * std::exp2(-(now - raised_) / settings.half_life))
    {
        cause_ = where;
        cause_weight_ = amount;
        has_cause_ = true;
    }
    raised_ = now;
}

bool AlertLadder::stimulus(const AlertSettings& settings, std::string_view name, float gap, double strength,
                           const Vec3& where, double now, double range, const AreaWeight& area)
{
    const auto found = settings.stimuli.find(name);
    if (found == settings.stimuli.end())
        return false;
    const StimulusRow& row = found->second;
    const double reach = range > 0 ? range : row.range;
    const double falloff = reach > 0 ? std::clamp(1 - static_cast<double>(gap) / reach, 0.0, 1.0) : 1.0;
    const double heard = row.weight * falloff * strength * area.suspicion;
    if (heard <= 0)
        return false;
    // Before it is remembered: what stays of a sign does not count towards the sign itself.
    const double before = suspicion(settings, now);
    const int earlier = remember(settings, where, now, heard >= settings.memory.least);
    const double again = std::min(1 + settings.memory.stronger * earlier, settings.memory.stronger_most);
    raise(settings, before, std::min(heard * again, 1.0), std::min(row.at_least * area.suspicion, 1.0), where, now);
    if (row.contact)
        contact(where, now);
    else
        wary(settings, earlier, area.search);
    return true;
}

void AlertLadder::told(const AlertSettings& settings, double suspicion_of_speaker, const Vec3& where, double now,
                       double search)
{
    const double amount = settings.report_share * std::clamp(suspicion_of_speaker, 0.0, 1.0);
    const double before = suspicion(settings, now);
    wary(settings, remember(settings, where, now, amount >= settings.memory.least), search);
    // Hearing the same worry twice does not double it.
    if (amount > before)
        raise(settings, before, 0, amount, where, now);
}

void AlertLadder::contact(const Vec3& where, double now)
{
    last_contact_ = now;
    value_ = 1;
    raised_ = now;
    cause_ = where;
    cause_weight_ = 1;
    has_cause_ = true;
    enter(AlertLevel::combat, now);
}

void AlertLadder::stand_down(const AlertSettings& settings, double now)
{
    searching_ = false;
    if (level_ != AlertLevel::combat)
        return;
    value_ = settings.stand_down_level;
    raised_ = now;
    floor_until_ = now + settings.after_combat;
    enter(AlertLevel::suspicious, now);
}

void AlertLadder::command(const AlertSettings& settings, AlertLevel level, const Vec3& where, double now)
{
    if (level == AlertLevel::combat)
    {
        contact(where, now);
        return;
    }
    if (level == AlertLevel::suspicious)
    {
        if (level_ == AlertLevel::combat)
            stand_down(settings, now);
        else
            raise(settings, suspicion(settings, now), 0, settings.suspicious_above, where, now);
        enter(AlertLevel::suspicious, now);
        return;
    }
    searching_ = false;
    fades_ = search_ = 1;
    assume(0, now);
    has_cause_ = false;
    enter(AlertLevel::relaxed, now);
}

void AlertLadder::assume(double wanted, double now)
{
    value_ = std::clamp(wanted, 0.0, 1.0);
    raised_ = now;
    floor_until_ = 0;
    if (value_ <= 0)
        disturbances_.clear();
    // Whoever is made less than certain is no longer in combat.
    if (level_ == AlertLevel::combat && value_ < 1)
    {
        searching_ = false;
        enter(AlertLevel::suspicious, now);
    }
}

void AlertLadder::look_at(const Vec3& where, double now)
{
    cause_ = where;
    cause_weight_ = value_;
    has_cause_ = true;
    raised_ = now;
}

void AlertLadder::searching(bool on)
{
    searching_ = on;
}

bool AlertLadder::update(const AlertSettings& settings, double now)
{
    const double value = suspicion(settings, now);
    if (level_ == AlertLevel::combat)
    {
        if (!searching_ && now - last_contact_ > settings.combat_hold)
            stand_down(settings, now);
    }
    else if (level_ == AlertLevel::relaxed && value >= settings.suspicious_above)
        enter(AlertLevel::suspicious, now);
    else if (level_ == AlertLevel::suspicious && value < settings.relaxed_below)
    {
        has_cause_ = false;
        fades_ = search_ = 1;
        enter(AlertLevel::relaxed, now);
    }
    return std::exchange(reported_, level_) != level_;
}

AlertLevel AlertLadder::reported() const
{
    return reported_;
}

AlertState AlertLadder::state(const AlertSettings& settings, double now) const
{
    AlertState result;
    result.level = level_;
    result.suspicion = suspicion(settings, now);
    result.since = since_;
    result.cause = cause_;
    result.has_cause = has_cause_;
    result.search = search_;
    for (const Disturbance& one : disturbances_)
        if (now - one.last < settings.memory.seconds)
            result.disturbances += one.count;
    return result;
}
} // namespace npci
