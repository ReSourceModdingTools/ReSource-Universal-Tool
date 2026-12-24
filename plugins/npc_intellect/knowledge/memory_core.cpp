#include "memory_core.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace npci
{
namespace
{
double faded(double value, double age, double half_life)
{
    return half_life > 0 && age > 0 ? value * std::exp2(-age / half_life) : value;
}
} // namespace

void read_memory_settings(const Json* object, MemorySettings& out, SettingsReport& report)
{
    SettingsSection section(object, "memory", report);
    section.positive("position_half_life", out.position_half_life);
    section.positive("forget_after", out.forget_after);
    section.positive("walk_speed", out.walk_speed);
    section.positive("sprint_speed", out.sprint_speed);
    section.positive("visible_window", out.visible_window);
    section.positive("velocity_window", out.velocity_window);
    section.share("velocity_blend", out.velocity_blend);
    section.number("moved_distance", out.moved_distance);
    section.share("inferred_confidence", out.inferred_confidence);
    section.number("inferred_error", out.inferred_error);
    section.share("seen_confidence", out.seen_confidence);
    section.share("heard_confidence", out.heard_confidence);
    section.share("hurt_confidence", out.hurt_confidence);
    if (out.sprint_speed < out.walk_speed)
        report.errors.push_back("memory: sprint_speed is below walk_speed");
    const Json* const facts = section.nested("facts");
    if (!facts || !facts->IsObject())
    {
        report.errors.push_back("memory needs the object facts");
        return;
    }
    out.facts.clear();
    for (const auto& entry : json_members(*facts))
    {
        const std::string name(entry.name.GetString(), entry.name.GetStringLength());
        FactRow row;
        SettingsSection fact(&entry.value, "memory.facts." + name, report);
        fact.number("half_life", row.half_life);
        out.facts[name] = row;
    }
}

Contact Memory::aged(const MemorySettings& settings, const Contact& contact, double now)
{
    Contact result = contact;
    const double age = std::max(0.0, now - contact.perceived);
    result.confidence = faded(contact.confidence, age, settings.position_half_life);
    const double speed =
        std::clamp(static_cast<double>(length(contact.velocity)), settings.walk_speed, settings.sprint_speed);
    result.error_radius = contact.error_radius + static_cast<float>(speed * age);
    result.visible = contact.last_seen >= 0 && now - contact.last_seen <= settings.visible_window;
    return result;
}

bool Memory::apart(const Contact& a, const Contact& b)
{
    return distance(a.position, b.position) > a.error_radius + b.error_radius;
}

ContactChange Memory::perceive(const MemorySettings& settings, const Perception& perception)
{
    ContactChange change;
    if (perception.who == kNoHandle || perception.confidence <= 0)
        return change;
    Contact fresh;
    fresh.who = perception.who;
    fresh.position = perception.position;
    fresh.error_radius = std::max(0.0f, perception.error_radius);
    fresh.confidence = std::min(1.0, perception.confidence);
    fresh.first = perception.time;
    fresh.perceived = perception.time;
    fresh.by = perception.by;
    fresh.told_by = perception.told_by;
    fresh.hops = perception.hops;
    if (perception.by == KnownBy::seen)
        fresh.last_seen = perception.time;

    const auto found = contacts_.find(perception.who);
    if (found == contacts_.end())
    {
        contacts_[perception.who] = Held{fresh, fresh.position, {}};
        change.taken = true;
        change.first = true;
        return change;
    }

    Held& held = found->second;
    const Contact before = aged(settings, held.contact, std::max(perception.time, held.contact.perceived));
    const bool own_eyes = perception.by == KnownBy::seen;
    if (!own_eyes)
    {
        const bool better = perception.time >= held.contact.perceived && !before.visible &&
                            (fresh.confidence >= before.confidence || fresh.error_radius <= before.error_radius);
        // A report that contradicts what is known is not thrown away: one of the 2 is wrong and nobody can say which.
        if (!better)
        {
            if (perception.by == KnownBy::told && !before.visible && apart(before, fresh))
            {
                fresh.disputed = true;
                std::erase_if(held.disputes, [&](const Contact& other) { return !apart(other, fresh); });
                held.disputes.push_back(fresh);
            }
            return change;
        }
        std::erase_if(held.disputes, [&](const Contact& other) { return !apart(other, fresh); });
    }
    else
    {
        if (perception.time < held.contact.perceived && held.contact.by == KnownBy::seen)
            return change;
        held.disputes.clear();
        change.reacquired = !before.visible;
        const double step = perception.time - held.contact.last_seen;
        if (held.contact.last_seen >= 0 && step <= 0)
            fresh.velocity = held.contact.velocity;
        else if (held.contact.last_seen >= 0 && step <= settings.velocity_window && held.contact.by == KnownBy::seen)
        {
            const Vec3 measured = (fresh.position - held.contact.position) * static_cast<float>(1.0 / step);
            fresh.velocity = lerp(held.contact.velocity, measured, static_cast<float>(settings.velocity_blend));
        }
    }
    fresh.first = held.contact.first;
    fresh.visible = held.contact.visible;
    fresh.last_seen = std::max(fresh.last_seen, held.contact.last_seen);
    fresh.threat = held.contact.threat;
    fresh.threat_class = held.contact.threat_class;
    if (!own_eyes)
        fresh.velocity = held.contact.velocity;
    held.contact = fresh;
    change.taken = true;
    if (distance(fresh.position, held.announced) > static_cast<float>(settings.moved_distance))
    {
        change.moved = true;
        held.announced = fresh.position;
    }
    return change;
}

std::vector<Handle> Memory::update(const MemorySettings& settings, double now)
{
    std::vector<Handle> lost;
    for (auto entry = contacts_.begin(); entry != contacts_.end();)
    {
        Held& held = entry->second;
        std::erase_if(held.disputes,
                      [&](const Contact& other) { return now - other.perceived > settings.forget_after; });
        if (now - held.contact.perceived > settings.forget_after)
        {
            entry = contacts_.erase(entry);
            continue;
        }
        const bool visible = aged(settings, held.contact, now).visible;
        // The stored flag is what the last update said, which is how going out of sight is noticed once.
        if (held.contact.visible && !visible)
            lost.push_back(entry->first);
        held.contact.visible = visible;
        ++entry;
    }
    for (auto entry = facts_.begin(); entry != facts_.end();)
    {
        const auto row = settings.facts.find(entry->first.first);
        const bool gone = row == settings.facts.end() ||
                          (row->second.half_life > 0 && now - entry->second.time > settings.forget_after &&
                           now - entry->second.time > row->second.half_life);
        entry = gone ? facts_.erase(entry) : std::next(entry);
    }
    return lost;
}

void Memory::forget(Handle who)
{
    contacts_.erase(who);
}

bool Memory::forget_fact(std::string_view kind, std::uint64_t subject)
{
    return facts_.erase({std::string(kind), subject}) > 0;
}

bool Memory::empty() const
{
    return contacts_.empty() && facts_.empty();
}

bool Memory::contact(const MemorySettings& settings, Handle who, double now, Contact& out) const
{
    const auto found = contacts_.find(who);
    if (found == contacts_.end())
        return false;
    out = aged(settings, found->second.contact, now);
    return true;
}

std::vector<Contact> Memory::contacts(const MemorySettings& settings, double now) const
{
    std::vector<Contact> result;
    for (const auto& [who, held] : contacts_)
    {
        result.push_back(aged(settings, held.contact, now));
        result.back().disputed = !held.disputes.empty();
        for (const Contact& other : held.disputes)
            result.push_back(aged(settings, other, now));
    }
    std::stable_sort(result.begin(), result.end(),
                     [](const Contact& a, const Contact& b) { return a.confidence > b.confidence; });
    return result;
}

std::vector<Threat> Memory::threats(const MemorySettings& settings, double now) const
{
    std::vector<Threat> result;
    for (const Contact& contact : contacts(settings, now))
    {
        Threat threat;
        threat.who = contact.who;
        threat.position = contact.position;
        threat.error_radius = contact.error_radius;
        threat.perceived = contact.perceived;
        threat.certainty = contact.confidence;
        result.push_back(threat);
    }
    return result;
}

void Memory::rate(Handle who, double threat, const std::string& threat_class)
{
    const auto found = contacts_.find(who);
    if (found == contacts_.end())
        return;
    found->second.contact.threat = threat;
    found->second.contact.threat_class = threat_class;
}

bool Memory::learn(const MemorySettings& settings, const Fact& fact)
{
    if (!settings.facts.contains(fact.kind))
        return false;
    Fact& held = facts_[{fact.kind, fact.subject}];
    if (held.kind.empty() || held.time <= fact.time)
        held = fact;
    return true;
}

std::vector<Fact> Memory::facts(const MemorySettings& settings, std::string_view kind, double now) const
{
    std::vector<Fact> result;
    for (const auto& [key, fact] : facts_)
    {
        const auto row = settings.facts.find(key.first);
        if ((!kind.empty() && key.first != kind) || row == settings.facts.end())
            continue;
        result.push_back(fact);
        result.back().confidence = faded(fact.confidence, now - fact.time, row->second.half_life);
    }
    return result;
}

void Memory::merge(const MemorySettings& settings, const Memory& other, double now)
{
    for (const auto& [who, theirs] : other.contacts_)
    {
        const auto found = contacts_.find(who);
        if (found == contacts_.end())
        {
            contacts_[who] = theirs;
            continue;
        }
        Held& ours = found->second;
        const bool conflict = apart(aged(settings, ours.contact, now), aged(settings, theirs.contact, now));
        const bool newer = theirs.contact.perceived > ours.contact.perceived;
        Contact loser = newer ? ours.contact : theirs.contact;
        if (newer)
        {
            const double first = std::min(ours.contact.first, theirs.contact.first);
            ours.contact = theirs.contact;
            ours.contact.first = first;
        }
        if (conflict)
        {
            loser.disputed = true;
            ours.disputes.push_back(loser);
        }
        ours.disputes.insert(ours.disputes.end(), theirs.disputes.begin(), theirs.disputes.end());
    }
    for (const auto& [key, fact] : other.facts_)
        learn(settings, fact);
}
} // namespace npci
