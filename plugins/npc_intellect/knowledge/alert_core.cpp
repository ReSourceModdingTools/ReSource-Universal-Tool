#include "alert_core.hpp"

#include <algorithm>
#include <cmath>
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
        section.share("suspicious_above", next.suspicious_above);
        section.share("relaxed_below", next.relaxed_below);
        section.number("hold", next.hold);
        section.positive("half_life", next.half_life);
        section.positive("combat_hold", next.combat_hold);
        section.share("stand_down_level", next.stand_down_level);
        section.number("after_combat", next.after_combat);
        section.share("after_combat_level", next.after_combat_level);
        section.share("report_contact", next.report_contact);
        section.share("report_share", next.report_share);
        section.toggle("raise_game_state", next.raise_game_state);
        section.number("publish_interval", next.publish_interval);
        if (next.relaxed_below >= next.suspicious_above)
            report.errors.push_back("alert: relaxed_below has to be under suspicious_above");
        const Json* const stimuli = section.nested("stimuli");
        if (!stimuli || !stimuli->IsObject())
            report.errors.push_back("alert needs the object stimuli");
        else
            for (const auto& entry : json_members(*stimuli))
            {
                const std::string name(entry.name.GetString(), entry.name.GetStringLength());
                StimulusRow row;
                SettingsSection stimulus(&entry.value, "alert.stimuli." + name, report);
                stimulus.share("weight", row.weight);
                stimulus.number("range", row.range);
                stimulus.share("at_least", row.at_least);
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

double AlertLadder::suspicion(const AlertSettings& settings, double now) const
{
    const double age = now - raised_ - settings.hold;
    const double value = age > 0 ? value_ * std::exp2(-age / settings.half_life) : value_;
    return now < floor_until_ ? std::max(value, settings.after_combat_level) : value;
}

void AlertLadder::enter(AlertLevel level, double now)
{
    if (level_ == level)
        return;
    level_ = level;
    since_ = now;
}

void AlertLadder::raise(const AlertSettings& settings, double amount, double at_least, const Vec3& where, double now)
{
    const double before = suspicion(settings, now);
    value_ = std::max(1 - (1 - before) * (1 - amount), at_least);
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
                           const Vec3& where, double now, double range)
{
    const auto found = settings.stimuli.find(name);
    if (found == settings.stimuli.end())
        return false;
    const StimulusRow& row = found->second;
    const double reach = range > 0 ? range : row.range;
    const double falloff = reach > 0 ? std::clamp(1 - static_cast<double>(gap) / reach, 0.0, 1.0) : 1.0;
    const double amount = std::clamp(row.weight * falloff * strength, 0.0, 1.0);
    if (falloff <= 0 || strength <= 0)
        return false;
    raise(settings, amount, row.at_least, where, now);
    if (row.contact)
        contact(where, now);
    return true;
}

void AlertLadder::told(const AlertSettings& settings, double suspicion_of_speaker, const Vec3& where, double now)
{
    const double amount = settings.report_share * std::clamp(suspicion_of_speaker, 0.0, 1.0);
    // Hearing the same worry twice does not double it.
    if (amount > suspicion(settings, now))
        raise(settings, 0, amount, where, now);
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
            raise(settings, 0, settings.suspicious_above, where, now);
        enter(AlertLevel::suspicious, now);
        return;
    }
    searching_ = false;
    assume(0, now);
    has_cause_ = false;
    enter(AlertLevel::relaxed, now);
}

void AlertLadder::assume(double wanted, double now)
{
    value_ = std::clamp(wanted, 0.0, 1.0);
    raised_ = now;
    floor_until_ = 0;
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
    return result;
}
} // namespace npci
