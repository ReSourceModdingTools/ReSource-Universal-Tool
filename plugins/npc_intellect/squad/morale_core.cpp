#include "morale_core.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace npci
{
namespace
{
using S = MoraleSettings;
constexpr NumberKey<S> kNumbers[] = {
    {"damage_weight", &S::damage_weight, 0, kAnyNumber},
    {"loss_weight", &S::loss_weight, 0, kAnyNumber},
    {"leader_weight", &S::leader_weight, 0, kAnyNumber},
    {"damage_half_life_s", &S::damage_half_life, 0, kAnyNumber},
    {"loss_half_life_s", &S::loss_half_life, 0, kAnyNumber},
    {"leader_half_life_s", &S::leader_half_life, 0, kAnyNumber},
    {"proven_half_life_s", &S::proven_half_life, 0, kAnyNumber},
    {"suppression_half_life_s", &S::suppression_half_life, 0, kAnyNumber},
    {"confidence_half_life_s", &S::confidence_half_life, 0, kAnyNumber},
    {"calm_after_s", &S::calm_after, 0, kAnyNumber},
    {"burst_window_s", &S::burst_window, 0, kAnyNumber},
    {"suppress_gain", &S::suppress_gain, 0, 1},
    {"heavy_round_gain", &S::heavy_round_gain, 0, kAnyNumber},
    {"suppress_composure_share", &S::suppress_composure_share, 0, 1},
    {"shaken_suppression_share", &S::shaken_suppression_share, 0, kAnyNumber},
    {"sustained_factor", &S::sustained_factor, 1, kAnyNumber},
    {"sustained_s", &S::sustained_seconds, 0, kAnyNumber},
    {"flanked_factor", &S::flanked_factor, 1, kAnyNumber},
    {"flanked_s", &S::flanked_seconds, 0, kAnyNumber},
    {"pinned_factor", &S::pinned_factor, 1, kAnyNumber},
    {"high_ground_against_factor", &S::high_ground_against_factor, 1, kAnyNumber},
    {"poor_cover_below", &S::poor_cover, 0, 1},
    {"poor_cover_factor", &S::poor_cover_factor, 1, kAnyNumber},
    {"good_cover_above", &S::good_cover, 0, 1},
    {"good_cover_factor", &S::good_cover_factor, 0, 1},
    {"high_ground_held_factor", &S::high_ground_held_factor, 0, 1},
    {"chain_gain", &S::chain_gain, 0, kAnyNumber},
    {"chain_link", &S::chain_link, 0, 1},
    {"chain_half_life_s", &S::chain_half_life, 0, kAnyNumber},
    {"machine_shock_half_life_s", &S::machine_shock_half_life, 0, kAnyNumber},
    {"backup_failed_factor", &S::backup_failed_factor, 1, kAnyNumber},
    {"backup_failed_s", &S::backup_failed_seconds, 0, kAnyNumber},
    {"backup_committed_factor", &S::backup_committed_factor, 0, 1},
    {"backup_arrived_factor", &S::backup_arrived_factor, 0, 1},
    {"backup_arrived_s", &S::backup_arrived_seconds, 0, kAnyNumber},
    {"leader_near_factor", &S::leader_near_factor, 0, 1},
    {"mates_near_gain", &S::mates_near_gain, 0, 1},
    {"mates_near_radius", &S::mates_near_radius, 0, kAnyNumber},
    {"machines_present_gain", &S::machines_present_gain, 0, 1},
    {"friend_factor", &S::friend_factor, 0, 1},
    {"confidence_factor", &S::confidence_factor, 0, 1},
    {"pinned_leave", &S::pinned_leave, 0, 1},
    {"pinned_s", &S::pinned_seconds, 0, kAnyNumber},
    {"shaken_leave", &S::shaken_leave, 0, kAnyNumber},
    {"shaken_s", &S::shaken_seconds, 0, kAnyNumber},
    {"embolden_leave", &S::embolden_leave, 0, 1},
    {"confidence_gain", &S::confidence_gain, 0, 1},
    {"confidence_shield_gain", &S::confidence_shield_gain, 0, kAnyNumber},
    {"confidence_down_gain", &S::confidence_down_gain, 0, kAnyNumber},
    {"confidence_seen_share", &S::confidence_seen_share, 0, 1},
    {"confidence_told_share", &S::confidence_told_share, 0, 1},
    {"confidence_loss_keep", &S::confidence_loss_keep, 0, 1},
    {"quiet_step_s", &S::quiet_step, 0.001, kAnyNumber},
    {"recover_half_life_s", &S::recover_half_life, 0.001, kAnyNumber},
    {"rallied_s", &S::rallied_seconds, 0, kAnyNumber},
    {"recover_at_rally_point", &S::recover_at_rally_point, 0, 1},
    {"recover_joined_squad", &S::recover_joined_squad, 0, 1},
    {"recover_leader_in_sight", &S::recover_leader_in_sight, 0, 1},
    {"recover_backup_arrived", &S::recover_backup, 0, 1},
    {"break_spacing_s", &S::break_spacing, 0, kAnyNumber},
    {"perceive_low_s", &S::perceive_low, 0, kAnyNumber},
    {"perceive_high_s", &S::perceive_high, 0, kAnyNumber},
    {"chain_low_s", &S::chain_low, 0, kAnyNumber},
    {"chain_high_s", &S::chain_high, 0, kAnyNumber},
    {"rally_s", &S::rally_seconds, 0, kAnyNumber},
    {"rally_cooldown_s", &S::rally_cooldown, 0, kAnyNumber},
    {"collapse_share", &S::collapse_share, 0, 1},
    {"collapse_share_leaderless", &S::collapse_share_leaderless, 0, 1},
    {"status_call_s", &S::status_call, 0, kAnyNumber},
    {"last_call_interval_s", &S::last_call_interval, 0, kAnyNumber},
};

using E = MoraleEffect;
constexpr NumberKey<E> kEffect[] = {
    {"exposure", &E::exposure, 0, kAnyNumber},   {"peek", &E::peek, 0, kAnyNumber},
    {"miss_add", &E::miss_add, -1, 1},           {"reaction_time", &E::reaction_time, 0, kAnyNumber},
    {"will", &E::will, 0, kAnyNumber},
};

void read_effect(const Json& states, const char* name, MoraleEffect& out, Problems& problems)
{
    const std::string where = std::string("morale state ") + name;
    const Json* const object = object_of(states, name, "morale states", problems);
    if (!object)
        return;
    read_numbers(*object, out, kEffect, where, problems, {"may_attack", "may_advance"});
    if (!flag(*object, "may_attack", out.may_attack) || !flag(*object, "may_advance", out.may_advance))
        problems.push_back(where + ": may_attack and may_advance have to be true or false");
}

double halved(double value, double seconds, double half)
{
    if (seconds <= 0 || value == 0)
        return value;
    return half > 0 ? value * std::exp2(-seconds / half) : 0.0;
}
} // namespace

void read_morale_settings(const Json& object, MoraleSettings& out, Problems& problems)
{
    const std::string where = "morale";
    read_numbers(object, out, kNumbers, where, problems,
                 {"break_curve", "shaken_curve", "pinned_curve", "embolden_curve", "near_miss_curve",
                  "outnumbered_curve", "states"});
    read_curve(object, "break_curve", true, out.break_curve, where, problems);
    read_curve(object, "shaken_curve", true, out.shaken_curve, where, problems);
    read_curve(object, "pinned_curve", true, out.pinned_curve, where, problems);
    read_curve(object, "embolden_curve", true, out.embolden_curve, where, problems);
    read_curve(object, "near_miss_curve", false, out.near_miss_curve, where, problems);
    read_curve(object, "outnumbered_curve", false, out.outnumbered_curve, where, problems);
    for (const auto& point : out.outnumbered_curve.points)
        if (point.second <= 0)
            problems.push_back(where + ": outnumbered_curve has to stay above 0");
    if (out.perceive_high < out.perceive_low || out.chain_high < out.chain_low)
        problems.push_back(where + ": a high value is below its low value");
    if (const Json* const states = object_of(object, "states", where, problems))
    {
        std::vector<std::string_view> known{"broken_fighting"};
        for (std::size_t i = 0; i < std::size(out.effects); ++i)
        {
            const char* const name = morale_name(static_cast<MoraleState>(i));
            known.push_back(name);
            read_effect(*states, name, out.effects[i], problems);
        }
        read_effect(*states, "broken_fighting", out.broken_fights, problems);
        report_unknown_keys(*states, known, "morale states", problems);
    }
}

double MoraleMind::Fading::now(double time, double half) const
{
    return halved(value, time - at, half);
}

void MoraleMind::Fading::add(double amount, double time, double half)
{
    value = now(time, half) + amount;
    at = time;
}

void MoraleMind::begin(const TraitRow& row, double spread, double now)
{
    *this = MoraleMind();
    traits_ = row;
    composure_ = clamp01(row.composure + row.composure_spread * std::clamp(spread, -1.0, 1.0));
    began_ = now;
    quiet_from_ = now;
}

void MoraleMind::traits(const TraitRow& row)
{
    composure_ = clamp01(composure_ + row.composure - traits_.composure);
    traits_ = row;
}

double MoraleMind::damage(const MoraleSettings& set, double now) const
{
    // Nothing fades while the hits still come.
    const double from = burst_last_ >= 0 ? std::max(damage_at_, burst_last_ + set.burst_window) : damage_at_;
    return halved(damage_, now - from, set.damage_half_life);
}

double MoraleMind::losses(const MoraleSettings& set, double now) const
{
    return halved(losses_, now - (losses_at_ + set.calm_after), set.loss_half_life);
}

double MoraleMind::leader_load(const MoraleSettings& set, double now) const
{
    return commanded_ ? halved(leader_, now - leader_at_, set.leader_half_life) : leader_;
}

double MoraleMind::weighed(const MoraleSettings& set, const MoraleContext& around, double now) const
{
    double factor = 1;
    if (now - flanked_at_ < set.flanked_seconds)
        factor *= set.flanked_factor;
    if (pinned_)
        factor *= set.pinned_factor;
    if (burst_begin_ >= 0 && now - burst_last_ <= set.burst_window && set.sustained_seconds > 0)
        factor *= 1 + (set.sustained_factor - 1) * clamp01((now - burst_begin_) / set.sustained_seconds);
    factor *= set.outnumbered_curve.at(around.outnumbered);
    if (around.high_ground_against)
        factor *= set.high_ground_against_factor;
    if (around.high_ground_held)
        factor *= set.high_ground_held_factor;
    if (around.cover >= 0 && around.cover < set.poor_cover)
        factor *= set.poor_cover_factor;
    if (around.cover > set.good_cover)
        factor *= set.good_cover_factor;
    factor *= 1 + chain_.now(now, set.chain_half_life);
    if (now - failed_at_ < set.backup_failed_seconds)
        factor *= set.backup_failed_factor;
    if (now - arrived_at_ < set.backup_arrived_seconds)
        factor *= set.backup_arrived_factor;
    else if (around.backup_committed)
        factor *= set.backup_committed_factor;
    if (around.leader_near)
        factor *= set.leader_near_factor;
    factor *= 1 - set.mates_near_gain * clamp01(around.mates_near);
    if (around.machines_present)
        factor *= 1 - set.machines_present_gain;
    if (around.friend_present)
        factor *= set.friend_factor;
    factor *= 1 - set.confidence_factor * confidence(set, now);
    return load(set, now) * factor;
}

double MoraleMind::load(const MoraleSettings& set, double now) const
{
    if (!traits_.has_morale)
        return 0;
    const double raw = set.damage_weight * damage(set, now) + set.loss_weight * losses(set, now) +
                       set.leader_weight * leader_load(set, now);
    return raw * (1 - composure_);
}

double MoraleMind::confidence(const MoraleSettings& set, double now) const
{
    return clamp01(confidence_.now(now, set.confidence_half_life));
}

double MoraleMind::suppression(const MoraleSettings& set, double now) const
{
    return clamp01(suppression_.now(now, set.suppression_half_life));
}

double MoraleMind::step_chance(const Curve& curve, double proven, double reached, double scale)
{
    if (reached <= proven)
        return 0;
    const double before = clamp01(curve.at(proven)), after = clamp01(curve.at(reached));
    if (after >= 1)
        return 1;
    if (after <= before)
        return 0;
    return 1 - std::pow((1 - after) / (1 - before), std::max(0.0, scale));
}

double MoraleMind::break_chance(const MoraleSettings& set, const MoraleContext& around, double now) const
{
    return step_chance(set.break_curve, 0, weighed(set, around, now), around.break_scale);
}

MoraleChange MoraleMind::roll(const MoraleSettings& set, const MoraleContext& around, double now, Random& dice)
{
    if (!traits_.has_morale)
        return MoraleChange::none;
    quiet_from_ = now;
    MoraleChange change = MoraleChange::none;
    const double reached = weighed(set, around, now);
    const double pressed = suppression(set, now);

    // What he already stood through counts as proven: only going beyond it is a new test.
    const double proven_pin = proven_pinned_.now(now, set.proven_half_life);
    if (!pinned_ && pressed > proven_pin)
    {
        if (dice.chance(step_chance(set.pinned_curve, proven_pin, pressed, 1)))
        {
            pinned_ = true;
            pinned_at_ = now;
            change = MoraleChange::pinned;
        }
        proven_pinned_ = {pressed, now};
    }

    const double unsettled =
        reached + set.shaken_suppression_share * pressed + shock_.now(now, set.machine_shock_half_life);
    const double proven_shake = proven_shaken_.now(now, set.proven_half_life);
    if (!shaken_ && unsettled > proven_shake)
    {
        if (dice.chance(step_chance(set.shaken_curve, proven_shake, unsettled, around.break_scale)))
        {
            shaken_ = true;
            shaken_at_ = now;
            bold_ = false;
            if (change == MoraleChange::none)
                change = MoraleChange::shaken;
        }
        proven_shaken_ = {unsettled, now};
    }

    const double proven = proven_break_.now(now, set.proven_half_life);
    if (!broken_ && reached > proven)
    {
        const double chance = step_chance(set.break_curve, proven, reached, around.break_scale);
        proven_break_ = {reached, now};
        if (dice.chance(chance))
        {
            broken_ = true;
            broken_at_ = now;
            rallied_ = false;
            bold_ = false;
            // The second number says how he goes: running, or backwards with his weapon up.
            fights_ = traits_.withdraws_fighting || !dice.chance(1 - traits_.panic_resistance);
            change = MoraleChange::breaking;
        }
    }
    return change;
}

MoraleChange MoraleMind::hurt(const MoraleSettings& set, const MoraleContext& around, double share, double now,
                              Random& dice)
{
    if (share <= 0)
        return MoraleChange::none;
    const double held = damage(set, now);
    if (burst_last_ < 0 || now - burst_last_ > set.burst_window)
        burst_begin_ = now;
    burst_last_ = now;
    damage_ = held + share;
    damage_at_ = now;
    bold_ = false;
    return roll(set, around, now, dice);
}

MoraleChange MoraleMind::loss(const MoraleSettings& set, const MoraleContext& around, double share, double now,
                              Random& dice)
{
    if (share <= 0)
        return MoraleChange::none;
    losses_ = losses(set, now) + share;
    losses_at_ = now;
    bold_ = false;
    confidence_ = {confidence(set, now) * set.confidence_loss_keep, now};
    return roll(set, around, now, dice);
}

MoraleChange MoraleMind::leader_lost(const MoraleSettings& set, const MoraleContext& around, double now,
                                     Random& dice)
{
    leader_ = 1;
    leader_at_ = now;
    commanded_ = false;
    bold_ = false;
    return roll(set, around, now, dice);
}

MoraleChange MoraleMind::near_miss(const MoraleSettings& set, const MoraleContext& around, double distance,
                                   bool heavy, double now, Random& dice)
{
    if (!traits_.has_morale)
        return MoraleChange::none;
    double gain = set.suppress_gain * set.near_miss_curve.at(distance) *
                  (1 - set.suppress_composure_share * composure_);
    if (heavy)
        gain *= set.heavy_round_gain;
    if (gain <= 0)
        return MoraleChange::none;
    const double held = suppression(set, now);
    suppression_ = {held + (1 - held) * clamp01(gain), now};
    return roll(set, around, now, dice);
}

MoraleChange MoraleMind::machine_shock(const MoraleSettings& set, const MoraleContext& around, double gain,
                                       double now, Random& dice)
{
    if (gain <= 0)
        return MoraleChange::none;
    shock_.add(gain, now, set.machine_shock_half_life);
    return roll(set, around, now, dice);
}

MoraleChange MoraleMind::success(const MoraleSettings& set, const MoraleContext& around, double amount,
                                 bool shield_broken, bool down, Source source, double now, Random& dice)
{
    if (!traits_.has_morale || amount <= 0)
        return MoraleChange::none;
    double gain = set.confidence_gain * clamp01(amount) * around.confidence_scale;
    if (down)
        gain *= set.confidence_down_gain;
    else if (shield_broken)
        gain *= set.confidence_shield_gain;
    if (source == Source::seen)
        gain *= set.confidence_seen_share;
    if (source == Source::told)
        gain *= set.confidence_told_share;
    const double held = confidence(set, now);
    const double reached = held + (1 - held) * clamp01(gain);
    confidence_ = {reached, now};
    const double proven = proven_bold_.now(now, set.proven_half_life);
    if (bold_ || broken_ || shaken_ || pinned_ || reached <= proven)
        return MoraleChange::none;
    const bool rises = dice.chance(step_chance(set.embolden_curve, proven, reached, 1));
    proven_bold_ = {reached, now};
    if (!rises)
        return MoraleChange::none;
    bold_ = true;
    bold_at_ = now;
    return MoraleChange::emboldened;
}

void MoraleMind::flanked(double now)
{
    flanked_at_ = now;
}

void MoraleMind::mate_broke(const MoraleSettings& set, double now)
{
    // Each further man counts less, so a chain dies out by itself.
    const double held = chain_.now(now, set.chain_half_life);
    chain_ = {held * set.chain_link + set.chain_gain, now};
}

void MoraleMind::backup_failed(double now)
{
    failed_at_ = now;
}

void MoraleMind::backup_arrived(double now)
{
    arrived_at_ = now;
}

void MoraleMind::somebody_commands(double now)
{
    if (commanded_)
        return;
    commanded_ = true;
    leader_at_ = now;
}

MoraleChange MoraleMind::back(double now)
{
    broken_ = false;
    fights_ = false;
    shaken_ = false;
    rallied_ = true;
    rallied_at_ = now;
    return MoraleChange::rallied;
}

MoraleChange MoraleMind::force(MoraleState wanted, const MoraleSettings& set, double now)
{
    if (!traits_.has_morale || wanted == MoraleState::last_survivor)
        return MoraleChange::none;
    broken_ = false;
    fights_ = false;
    pinned_ = false;
    shaken_ = false;
    bold_ = false;
    rallied_ = false;
    quiet_from_ = now;
    switch (wanted)
    {
    case MoraleState::broken:
        broken_ = true;
        broken_at_ = now;
        fights_ = traits_.withdraws_fighting || traits_.panic_resistance >= 1;
        return MoraleChange::breaking;
    case MoraleState::pinned:
        pinned_ = true;
        pinned_at_ = now;
        // A pinned man stays down while he feels the fire.
        suppression_ = {std::max(suppression(set, now), clamp01(set.pinned_leave)), now};
        return MoraleChange::pinned;
    case MoraleState::shaken:
        shaken_ = true;
        shaken_at_ = now;
        return MoraleChange::shaken;
    case MoraleState::emboldened:
        bold_ = true;
        bold_at_ = now;
        confidence_ = {1, now};
        return MoraleChange::emboldened;
    case MoraleState::rallied:
        return back(now);
    default:
        return MoraleChange::calmed;
    }
}

void MoraleMind::set_damage(double value, double now)
{
    damage_ = std::max(0.0, value);
    damage_at_ = now;
    burst_begin_ = -1;
    burst_last_ = -1;
}

void MoraleMind::set_losses(double value, double now)
{
    losses_ = std::max(0.0, value);
    losses_at_ = now;
}

void MoraleMind::set_leader_load(double value, double now)
{
    leader_ = std::max(0.0, value);
    leader_at_ = now;
}

void MoraleMind::set_confidence(double value, double now)
{
    confidence_ = {clamp01(value), now};
}

void MoraleMind::set_suppression(double value, double now)
{
    suppression_ = {clamp01(value), now};
}

double MoraleMind::damage_load(const MoraleSettings& set, double now) const
{
    return damage(set, now);
}

double MoraleMind::loss_load(const MoraleSettings& set, double now) const
{
    return losses(set, now);
}

double MoraleMind::leader_loss(const MoraleSettings& set, double now) const
{
    return leader_load(set, now);
}

MoraleChange MoraleMind::recover(const MoraleSettings& set, double chance, double now, Random& dice)
{
    if (!broken_ || now < broken_at_)
        return MoraleChange::none;
    const double held = load(set, now);
    if (!dice.chance(chance * (1 - clamp01(set.break_curve.at(held)))))
        return MoraleChange::none;
    // He came to terms with what happened so far; only worse than this tests him again.
    if (held > proven_break_.now(now, set.proven_half_life))
        proven_break_ = {held, now};
    return back(now);
}

MoraleChange MoraleMind::pass(const MoraleSettings& set, double now, Random& dice)
{
    MoraleChange change = MoraleChange::none;
    // The steps are laid out in game time, so a slow and a fast server count the same number of them.
    while (broken_ && now - quiet_from_ >= set.quiet_step)
    {
        quiet_from_ += set.quiet_step;
        if (quiet_from_ < broken_at_)
            continue;
        const double chance = 1 - std::exp2(-set.quiet_step / set.recover_half_life);
        change = recover(set, chance, quiet_from_, dice);
    }
    if (pinned_ && now - pinned_at_ >= set.pinned_seconds && suppression(set, now) < set.pinned_leave)
    {
        pinned_ = false;
        if (change == MoraleChange::none)
            change = MoraleChange::calmed;
    }
    if (shaken_ && now - shaken_at_ >= set.shaken_seconds)
    {
        const double held = load(set, now) + set.shaken_suppression_share * suppression(set, now) +
                            shock_.now(now, set.machine_shock_half_life);
        if (held < set.shaken_leave)
        {
            shaken_ = false;
            if (change == MoraleChange::none)
                change = MoraleChange::calmed;
        }
    }
    if (bold_ && confidence(set, now) < set.embolden_leave)
    {
        bold_ = false;
        if (change == MoraleChange::none)
            change = MoraleChange::calmed;
    }
    if (rallied_ && now - rallied_at_ >= set.rallied_seconds)
        rallied_ = false;
    return change;
}

void MoraleMind::last_survivor(bool believed, double now)
{
    if (believed == last_)
        return;
    last_ = believed;
    last_at_ = now;
}

MoraleState MoraleMind::state(double now) const
{
    if (broken_ && now >= broken_at_)
        return MoraleState::broken;
    if (pinned_)
        return MoraleState::pinned;
    if (last_ && traits_.has_morale)
        return MoraleState::last_survivor;
    if (shaken_)
        return MoraleState::shaken;
    if (rallied_)
        return MoraleState::rallied;
    return bold_ ? MoraleState::emboldened : MoraleState::steady;
}

double MoraleMind::since() const
{
    if (broken_)
        return broken_at_;
    if (pinned_)
        return pinned_at_;
    if (last_)
        return last_at_;
    if (shaken_)
        return shaken_at_;
    if (rallied_)
        return rallied_at_;
    return bold_ ? bold_at_ : began_;
}

MoraleEffect MoraleMind::effect(const MoraleSettings& set, double now) const
{
    const MoraleState now_in = state(now);
    if (now_in == MoraleState::broken && fights_)
        return set.broken_fights;
    return set.effects[static_cast<std::size_t>(now_in)];
}

bool MoraleMind::fights_back() const
{
    return fights_;
}

void MoraleMind::break_at(double when)
{
    if (broken_)
        broken_at_ = std::max(broken_at_, when);
}

double MoraleMind::break_time() const
{
    return broken_at_;
}

bool MoraleMind::is_broken() const
{
    return broken_;
}
} // namespace npci
