#include "observation_core.hpp"

#include <algorithm>
#include <cmath>

#include "player_model.hpp"

namespace npci
{
namespace
{
double faded(double value, double age, double half_life)
{
    return age > 0 ? value * std::exp2(-age / half_life) : value;
}
} // namespace

void read_observation_settings(const Json* object, ObservationSettings& out, SettingsReport& report)
{
    SettingsSection section(object, "observations", report);
    section.positive("keep", out.keep);
    section.share("heard_error_share", out.heard_error_share);
    section.number("interval", out.interval);
    section.positive("kill_within", out.kill_within);
    const Json* const rows = section.nested("rows");
    if (!rows || !rows->IsObject())
    {
        report.errors.push_back("observations needs the object rows");
        return;
    }
    out.rows.clear();
    for (const auto& entry : json_members(*rows))
    {
        const std::string name(entry.name.GetString(), entry.name.GetStringLength());
        ObservationRow row;
        SettingsSection one(&entry.value, "observations.rows." + name, report);
        one.number("seen_within", row.seen_within);
        one.number("heard_within", row.heard_within);
        one.share("remark_chance", row.remark_chance);
        one.number("remark_cooldown", row.remark_cooldown);
        one.words("habit", row.habit);
        one.words("trait", row.trait);
        one.words("effect", row.effect);
        one.words("move", row.move);
        const auto unknown = [](const std::vector<std::string>& all, const std::string& word) {
            return !word.empty() && std::find(all.begin(), all.end(), word) == all.end();
        };
        if (unknown(observation_effects(), row.effect))
            report.errors.push_back("observations.rows." + name + ": unknown effect " + row.effect);
        if (unknown(player_moves(), row.move))
            report.errors.push_back("observations.rows." + name + ": unknown move " + row.move);
        out.rows[name] = row;
    }
}

void read_resource_settings(const Json* object, ResourceSettings& out, SettingsReport& report)
{
    SettingsSection section(object, "resources", report);
    section.positive("reload_time", out.reload_time);
    section.positive("magazine_shots", out.magazine_shots);
    section.positive("heal_time", out.heal_time);
    section.share("hit_share", out.hit_share);
    section.positive("hurt_half_life", out.hurt_half_life);
    section.positive("ability_time", out.ability_time);
    section.positive("confidence_half_life", out.confidence_half_life);
    section.positive("shield_known_for", out.shield_known_for);
    section.positive("shield_recovery", out.shield_recovery);
    section.number("weapon_seen_within", out.weapon_seen_within);
    section.number("weapon_heard_within", out.weapon_heard_within);
    section.share("weapon_heard_confidence", out.weapon_heard_confidence);
    section.positive("weapon_half_life", out.weapon_half_life);
    section.positive("curve_step", out.curve_step);
    section.positive("miscount_distance", out.miscount_distance);
    section.number("miscount_per_shooter", out.miscount_per_shooter);
    section.positive("shooting_window", out.shooting_window);
    section.positive("heavy_share", out.heavy_share);
    section.positive("absorb_share", out.absorb_share);
    section.positive("absorb_window", out.absorb_window);
    section.positive("titan_eye_factor", out.titan_eye_factor);
    section.positive("displaced_within", out.displaced_within);
}

void read_awareness_settings(const Json* object, AwarenessSettings& out, SettingsReport& report)
{
    SettingsSection section(object, "awareness", report);
    section.positive("half_life", out.half_life);
    section.share("seen_gain", out.seen_gain);
    section.share("heard_gain", out.heard_gain);
    section.number("view_angle", out.view_angle, 0, 180);
    section.positive("look_interval", out.look_interval);
    section.share("pre_aim_below", out.pre_aim_below);
    section.share("unaware_below", out.unaware_below);
    section.positive("full_distance", out.full_distance);
    section.share("still_share", out.still_share);
    section.number("still_speed", out.still_speed);
}

void read_habit_settings(const Json* object, HabitSettings& out, SettingsReport& report)
{
    SettingsSection section(object, "habits", report);
    section.positive("half_life", out.half_life);
    section.positive("least", out.least);
}

void read_threat_settings(const Json* object, ThreatSettings& out, SettingsReport& report)
{
    SettingsSection section(object, "threat", report);
    section.positive("kills_for_full", out.kills_for_full);
    section.share("kill_weight", out.kill_weight);
    section.positive("fast_factor", out.fast_factor);
    section.positive("climb_speed", out.climb_speed);
    section.words("movement_trait", out.movement_trait);
    section.share("spot_threshold", out.spot_threshold);
    section.number("respot_after", out.respot_after);
    const Json* const traits = section.nested("traits");
    const Json* const classes = section.nested("classes");
    if (!traits || !traits->IsObject() || !classes || !classes->IsArray())
    {
        report.errors.push_back("threat needs the object traits and the list classes");
        return;
    }
    out.traits.clear();
    {
        SettingsSection weights(traits, "threat.traits", report);
        for (const auto& entry : json_members(*traits))
            weights.share(entry.name.GetString(), out.traits[entry.name.GetString()]);
    }
    if (!out.movement_trait.empty() && !out.traits.contains(out.movement_trait))
        report.errors.push_back("threat: movement_trait is not one of traits");
    out.classes.clear();
    for (const Json& entry : classes->GetArray())
    {
        ThreatClassRow row;
        SettingsSection one(&entry, "threat.classes", report);
        one.words("name", row.name);
        one.share("at", row.at);
        if (row.name.empty())
            report.errors.push_back("threat.classes has a row without a name");
        out.classes.push_back(row);
    }
}

const std::vector<std::string>& observation_effects()
{
    static const std::vector<std::string> effects{"shot", "reload", "hit", "ability", "kill", "heal", "heal_stop",
                                                  "shield", "dealt"};
    return effects;
}

double look_strength(const AwarenessSettings& settings, double gap, double speed)
{
    const double size = gap > settings.full_distance ? settings.full_distance / gap : 1.0;
    return size * (speed < settings.still_speed ? settings.still_share : 1.0);
}

bool perceivable(const ObservationSettings& settings, std::string_view what, bool in_sight, float gap, KnownBy& by)
{
    const auto row = settings.rows.find(what);
    if (row == settings.rows.end())
        return false;
    const double reach = static_cast<double>(gap);
    if (in_sight && reach <= row->second.seen_within)
    {
        by = KnownBy::seen;
        return true;
    }
    if (row->second.heard_within > 0 && reach <= row->second.heard_within)
    {
        by = KnownBy::heard;
        return true;
    }
    return false;
}

bool ObservationLog::add(const ObservationSettings& settings, const Observation& observation)
{
    for (auto known = records_.rbegin(); known != records_.rend(); ++known)
    {
        if (observation.time - known->time >= settings.interval)
            break;
        if (known->squad == observation.squad && known->player == observation.player &&
            known->what == observation.what && known->victim == observation.victim)
            return false;
    }
    // Reports can arrive late; the list stays in the order things happened.
    const auto place = std::upper_bound(records_.begin(), records_.end(), observation.time,
                                        [](double time, const Observation& other) { return time < other.time; });
    records_.insert(place, observation);
    return true;
}

std::vector<Observation> ObservationLog::since(SquadId squad, double time) const
{
    std::vector<Observation> result;
    for (const Observation& record : records_)
        if (record.squad == squad && record.time >= time)
            result.push_back(record);
    return result;
}

std::vector<Observation> ObservationLog::since(double time) const
{
    std::vector<Observation> result;
    for (const Observation& record : records_)
        if (record.time >= time)
            result.push_back(record);
    return result;
}

void ObservationLog::prune(const ObservationSettings& settings, double now)
{
    std::erase_if(records_, [&](const Observation& record) { return now - record.time > settings.keep; });
}

void ObservationLog::end_squad(SquadId squad)
{
    std::erase_if(records_, [&](const Observation& record) { return record.squad == squad; });
    std::erase_if(remarked_, [&](const auto& entry) { return entry.first.first == squad; });
}

bool ObservationLog::remark(const ObservationSettings& settings, const Observation& observation, double luck)
{
    const auto row = settings.rows.find(observation.what);
    if (row == settings.rows.end() || luck >= row->second.remark_chance)
        return false;
    const std::pair<SquadId, std::string> key{observation.squad, observation.what};
    const auto last = remarked_.find(key);
    if (last != remarked_.end() && observation.time - last->second < row->second.remark_cooldown)
        return false;
    remarked_[key] = observation.time;
    return true;
}

void ResourceModel::shot(double now, double count)
{
    fired_[weapon_.name] += count;
    evidence_ = now;
    // Somebody who shoots does not reload or heal.
    reload_ = kNever;
    heal_ = kNever;
}

double ResourceModel::reload_time(const ResourceSettings& settings) const
{
    if (reload_seconds_ > 0)
        return reload_seconds_;
    return weapon_known_ && weapon_.reload_time > 0 ? weapon_.reload_time : settings.reload_time;
}

double ResourceModel::heal_time(const ResourceSettings& settings) const
{
    return heal_seconds_ > 0 ? heal_seconds_ : settings.heal_time;
}

void ResourceModel::reload(double now, double seconds)
{
    reload_ = now;
    reload_seconds_ = seconds;
    heal_ = kNever;
    fired_[weapon_.name] = 0;
    evidence_ = now;
}

void ResourceModel::heal(double now, double seconds)
{
    heal_ = now;
    heal_seconds_ = seconds;
    reload_ = kNever;
    evidence_ = now;
}

void ResourceModel::heal_stopped(const ResourceSettings& settings, double now)
{
    // Put away before it was done: he got nothing from it.
    if (known(heal_) && now - heal_ < heal_time(settings))
        heal_ = kNever;
    evidence_ = now;
}

void ResourceModel::shield(double share, double now)
{
    const double left = std::clamp(share, 0.0, 1.0);
    if (left > 0)
        broken_ = kNever;
    else if (!known(broken_))
        broken_ = now;
    shield_ = left;
    shield_time_ = now;
    evidence_ = now;
}

void ResourceModel::weapon(const SeenWeapon& seen)
{
    // Another weapon in the hands ends a reload of the one before.
    if (weapon_known_ && seen.name != weapon_.name)
        reload_ = kNever;
    // Shots nobody could tell the weapon of belong to the first one that is told.
    if (!weapon_known_)
        if (const auto nameless = fired_.find(weapon_.name); nameless != fired_.end())
        {
            const double count = nameless->second;
            fired_.erase(nameless);
            fired_[seen.name] += count;
        }
    weapon_ = seen;
    weapon_known_ = true;
}

bool ResourceModel::weapon(const ResourceSettings& settings, double now, SeenWeapon& out) const
{
    if (!weapon_known_)
        return false;
    out = weapon_;
    out.confidence = faded(weapon_.confidence, now - weapon_.seen_at, settings.weapon_half_life);
    return true;
}

void ResourceModel::hit(const ResourceSettings& settings, double now)
{
    hurt_ = std::min(1.0, faded(hurt_, now - hurt_time_, settings.hurt_half_life) + settings.hit_share);
    hurt_time_ = now;
    evidence_ = now;
}

void ResourceModel::ability(double now)
{
    ability_ = now;
    evidence_ = now;
}

void ResourceModel::assume(const ResourceSettings& settings, const ResourceEstimate& estimate, double now)
{
    const double magazine = weapon_known_ && weapon_.magazine > 0 ? weapon_.magazine : settings.magazine_shots;
    fired_[weapon_.name] = (1 - std::clamp(estimate.magazine, 0.0, 1.0)) * magazine;
    reload_seconds_ = 0;
    reload_ = estimate.reloading > 0 ? now - (1 - std::min(1.0, estimate.reloading)) * reload_time(settings) : kNever;
    heal_ = estimate.healing > 0 ? now : kNever;
    heal_seconds_ = estimate.heal_left;
    shield_time_ = estimate.shield_known ? now : kNever;
    shield_ = std::clamp(estimate.shield, 0.0, 1.0);
    broken_ = estimate.shield_broken > 0
                  ? now - (1 - std::min(1.0, estimate.shield_broken)) * settings.shield_recovery
                  : kNever;
    hurt_ = std::clamp(estimate.hurt, 0.0, 1.0);
    hurt_time_ = now;
    ability_ = estimate.ability_seen || estimate.ability_ready < 1
                   ? now - std::clamp(estimate.ability_ready, 0.0, 1.0) * settings.ability_time
                   : kNever;
    evidence_ = now;
}

ResourceEstimate ResourceModel::estimate(const ResourceSettings& settings, double now) const
{
    ResourceEstimate result;
    if (!known(evidence_))
        return result;
    if (known(reload_))
    {
        const double whole = reload_time(settings);
        result.reload_left = std::max(0.0, whole - (now - reload_));
        result.reloading = std::min(1.0, result.reload_left / whole);
    }
    const double magazine = weapon_known_ && weapon_.magazine > 0 ? weapon_.magazine : settings.magazine_shots;
    const auto fired = fired_.find(weapon_.name);
    result.magazine = fired != fired_.end() ? std::clamp(1 - fired->second / magazine, 0.0, 1.0) : 1.0;
    result.hurt = faded(hurt_, now - hurt_time_, settings.hurt_half_life);
    if (known(heal_))
    {
        result.heal_left = std::max(0.0, heal_time(settings) - (now - heal_));
        result.healing = result.heal_left > 0 ? 1 : 0;
        // It went through and nobody hit him since.
        if (result.heal_left <= 0 && hurt_time_ <= heal_ + heal_time(settings))
            result.hurt = 0;
    }
    if (known(broken_))
        result.shield_broken = std::clamp(1 - (now - broken_) / settings.shield_recovery, 0.0, 1.0);
    result.shield_known = known(shield_time_) && now - shield_time_ <= settings.shield_known_for;
    result.shield = result.shield_known ? shield_ : 1.0;
    result.ability_ready = known(ability_) ? std::clamp((now - ability_) / settings.ability_time, 0.0, 1.0) : 1.0;
    result.ability_seen = known(ability_);
    result.confidence = faded(1, now - evidence_, settings.confidence_half_life);
    return result;
}

double AwarenessModel::level(const AwarenessSettings& settings, double now) const
{
    return faded(level_, now - time_, settings.half_life);
}

void AwarenessModel::gain(const AwarenessSettings& settings, double amount, double now)
{
    level_ = 1 - (1 - level(settings, now)) * (1 - amount);
    time_ = now;
}

void AwarenessModel::looked_at(const AwarenessSettings& settings, double now, double strength)
{
    if (ever_looked_ && now - looked_ < settings.look_interval)
        return;
    looked_ = now;
    ever_looked_ = true;
    gain(settings, settings.seen_gain * std::clamp(strength, 0.0, 1.0), now);
}

void AwarenessModel::heard(const AwarenessSettings& settings, double now)
{
    gain(settings, settings.heard_gain, now);
}

void AwarenessModel::hurt(double now)
{
    level_ = 1;
    time_ = now;
}

void AwarenessModel::assume(double wanted, double now)
{
    level_ = std::clamp(wanted, 0.0, 1.0);
    time_ = now;
}

bool AwarenessModel::aimed(const AwarenessSettings& settings, bool on_target, bool in_sight, double now)
{
    bool began = false;
    if (on_target && !aimed_)
    {
        began = !in_sight && level(settings, now) <= settings.pre_aim_below;
        pre_aimed_ = began;
        if (began)
            pre_aimed_since_ = now;
    }
    if (!on_target)
        pre_aimed_ = false;
    aimed_ = on_target;
    if (on_target && in_sight)
        hurt(now);
    return began;
}

Awareness AwarenessModel::state(const AwarenessSettings& settings, double now) const
{
    Awareness result;
    result.level = level(settings, now);
    result.aimed_at = aimed_;
    result.pre_aimed = pre_aimed_;
    result.pre_aimed_since = pre_aimed_since_;
    result.unaware = result.level < settings.unaware_below;
    return result;
}

void HabitModel::add(const HabitSettings& settings, const std::string& group, const std::string& what, double now)
{
    Count& count = counts_[{group, what}];
    count.amount = faded(count.amount, now - count.time, settings.half_life) + 1;
    count.time = now;
}

bool HabitModel::empty() const
{
    return counts_.empty();
}

double HabitModel::evidence(const HabitSettings& settings, double now) const
{
    double all = 0;
    for (const auto& [key, count] : counts_)
        all += faded(count.amount, now - count.time, settings.half_life);
    return all;
}

std::vector<Habit> HabitModel::habits(const HabitSettings& settings, double now) const
{
    std::map<std::string, double> groups;
    for (const auto& [key, count] : counts_)
        groups[key.first] += faded(count.amount, now - count.time, settings.half_life);
    std::vector<Habit> result;
    for (const auto& [key, count] : counts_)
    {
        const double amount = faded(count.amount, now - count.time, settings.half_life);
        if (amount < settings.least)
            continue;
        Habit habit;
        habit.what = key.second;
        habit.share = amount / groups[key.first];
        habit.confidence = amount / (amount + settings.least);
        result.push_back(habit);
    }
    return result;
}

void ThreatModel::trait(const ThreatSettings& settings, std::string_view name)
{
    const auto found = settings.traits.find(name);
    if (found != settings.traits.end())
        best_ = std::max(best_, found->second);
}

void ThreatModel::moved(const ThreatSettings& settings, const Vec3& velocity, double sprint_speed)
{
    const Vec3 flat{velocity.x, velocity.y, 0};
    if (static_cast<double>(length(flat)) > sprint_speed * settings.fast_factor ||
        static_cast<double>(velocity.z) > settings.climb_speed)
        trait(settings, settings.movement_trait);
}

void ThreatModel::killed()
{
    kills_ += 1;
}

double ThreatModel::value(const ThreatSettings& settings) const
{
    const double kills = std::min(1.0, kills_ / settings.kills_for_full) * settings.kill_weight;
    return 1 - (1 - best_) * (1 - kills);
}

std::string ThreatModel::threat_class(const ThreatSettings& settings) const
{
    const double reached = value(settings);
    const ThreatClassRow* best = nullptr;
    for (const ThreatClassRow& row : settings.classes)
        if (reached >= row.at && (!best || row.at > best->at))
            best = &row;
    return best ? best->name : std::string();
}

bool ThreatCall::due(const ThreatSettings& settings, double value, const std::string& threat_class, double now)
{
    if (value < settings.spot_threshold)
        return false;
    if (made_ && threat_class == class_ && now - time_ < settings.respot_after)
        return false;
    made_ = true;
    time_ = now;
    class_ = threat_class;
    return true;
}
} // namespace npci
