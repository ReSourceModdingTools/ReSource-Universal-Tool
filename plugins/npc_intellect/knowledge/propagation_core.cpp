#include "propagation_core.hpp"

#include <algorithm>

namespace npci
{
void read_propagation_settings(const Json* object, PropagationSettings& out, SettingsReport& report)
{
    SettingsSection section(object, "propagation", report);
    section.positive("speak_min", out.speak_min);
    section.positive("speak_max", out.speak_max);
    section.share("told_factor", out.told_factor);
    section.number("told_error", out.told_error);
    section.number("voice_distance", out.voice_distance);
    section.number("repeat_after", out.repeat_after);
    section.positive("briefing_per_second", out.briefing_per_second);
    section.share("refresh_below", out.refresh_below);
    if (out.speak_max < out.speak_min)
        report.errors.push_back("propagation: speak_max is below speak_min");
}

double speak_delay(const PropagationSettings& settings, double luck)
{
    return settings.speak_min + (settings.speak_max - settings.speak_min) * std::clamp(luck, 0.0, 1.0);
}

bool can_tell(const PropagationSettings& settings, bool speaker_comms, bool receiver_comms, float gap)
{
    return (speaker_comms && receiver_comms) || gap <= static_cast<float>(settings.voice_distance);
}

Perception heard_from(const PropagationSettings& settings, const Contact& contact, Handle speaker, double emitted)
{
    Perception result;
    result.who = contact.who;
    result.position = contact.position;
    result.error_radius = contact.error_radius + static_cast<float>(settings.told_error);
    // The age of the sighting stays what it is: telling somebody late does not make it news.
    result.time = std::min(contact.perceived, emitted);
    result.confidence = contact.confidence * settings.told_factor;
    result.by = KnownBy::told;
    result.told_by = speaker;
    result.hops = contact.hops + 1;
    return result;
}

bool Reports::say(const PropagationSettings& settings, Report& report)
{
    for (Report& held : pending_)
        if (held.speaker == report.speaker && held.receiver == report.receiver && held.squad == report.squad &&
            held.contact.who == report.contact.who)
        {
            if (report.contact.perceived >= held.contact.perceived)
                held.contact = report.contact;
            return false;
        }
    const auto said = said_.find({report.speaker, report.contact.who});
    if (said != said_.end())
        report.due = std::max(report.due, said->second + settings.repeat_after);
    pending_.push_back(report);
    return true;
}

void Reports::interrupted(const PropagationSettings& settings, Handle speaker, double now, double luck)
{
    for (Report& held : pending_)
        if (held.speaker == speaker)
            held.due = std::max(held.due, now + speak_delay(settings, luck));
}

void Reports::brief(const PropagationSettings& settings, Handle speaker, Handle receiver, SquadId squad,
                    std::vector<Contact> known, double now, double luck)
{
    std::stable_sort(known.begin(), known.end(),
                     [](const Contact& a, const Contact& b) { return a.perceived > b.perceived; });
    double due = now + speak_delay(settings, luck);
    for (const Contact& contact : known)
    {
        Report report;
        report.speaker = speaker;
        report.receiver = receiver;
        report.squad = squad;
        report.contact = contact;
        report.emitted = now;
        report.due = due;
        pending_.push_back(report);
        due += 1.0 / settings.briefing_per_second;
    }
}

void Reports::lost(Handle soldier)
{
    std::erase_if(pending_,
                  [&](const Report& report) { return report.speaker == soldier || report.receiver == soldier; });
    std::erase_if(said_, [&](const auto& entry) { return entry.first.first == soldier; });
}

void Reports::unsaid(Handle speaker)
{
    std::erase_if(pending_, [&](const Report& report) { return report.speaker == speaker; });
}

bool Reports::waiting(SquadId squad, Handle who) const
{
    return std::any_of(pending_.begin(), pending_.end(),
                       [&](const Report& report) { return report.squad == squad && report.contact.who == who; });
}

void Reports::end_squad(SquadId squad)
{
    std::erase_if(pending_, [&](const Report& report) { return report.squad == squad; });
}

std::vector<Report> Reports::take_due(double now)
{
    std::vector<Report> due;
    std::erase_if(pending_, [&](const Report& report) {
        if (report.due > now)
            return false;
        due.push_back(report);
        return true;
    });
    std::stable_sort(due.begin(), due.end(), [](const Report& a, const Report& b) { return a.due < b.due; });
    for (const Report& report : due)
        said_[{report.speaker, report.contact.who}] = report.due;
    return due;
}

std::size_t Reports::pending() const
{
    return pending_.size();
}

void Reports::clear()
{
    pending_.clear();
    said_.clear();
}
} // namespace npci
