// The state of mind of 1 soldier. Dice are only rolled when something happens to him, never by time, and the
// odds only depend on how bad things have become: many small hits and 1 big hit of the same sum give the same
// chance to break. With no damage, no perceived loss and no leader lost that chance is exactly 0. Engine-free.
#pragma once

#include <string>
#include <vector>

#include "../kernel/kernel.hpp"
#include "settings_reader.hpp"
#include "squad_api.hpp"

namespace npci
{
struct MoraleSettings
{
    // Load = damage_weight * own damage + loss_weight * perceived share lost + leader_weight * leader lost.
    double damage_weight = 0, loss_weight = 0, leader_weight = 0;
    double damage_half_life = 0, loss_half_life = 0, leader_half_life = 0, proven_half_life = 0;
    double suppression_half_life = 0, confidence_half_life = 0;
    double calm_after = 0;       // losses only begin to fade after this many quiet seconds
    double burst_window = 0;     // hits closer together than this are 1 burst, in which damage does not fade
    double suppress_gain = 0, heavy_round_gain = 0, suppress_composure_share = 0;
    double shaken_suppression_share = 0; // how much suppression counts towards being shaken
    double sustained_factor = 0, sustained_seconds = 0;
    double flanked_factor = 0, flanked_seconds = 0;
    double pinned_factor = 0, high_ground_against_factor = 0, poor_cover = 0, good_cover = 0, poor_cover_factor = 0;
    double good_cover_factor = 0, high_ground_held_factor = 0;
    double chain_gain = 0, chain_link = 0, chain_half_life = 0;
    double machine_shock_half_life = 0;
    double backup_failed_factor = 0, backup_failed_seconds = 0;
    double backup_committed_factor = 0, backup_arrived_factor = 0, backup_arrived_seconds = 0;
    double leader_near_factor = 0, mates_near_gain = 0, mates_near_radius = 0;
    double machines_present_gain = 0, friend_factor = 0, confidence_factor = 0;
    double pinned_leave = 0, pinned_seconds = 0;
    double shaken_leave = 0, shaken_seconds = 0;
    double embolden_leave = 0;
    double confidence_gain = 0, confidence_shield_gain = 0, confidence_down_gain = 0;
    double confidence_seen_share = 0, confidence_told_share = 0, confidence_loss_keep = 0;
    double quiet_step = 0, recover_half_life = 0, rallied_seconds = 0;
    double recover_at_rally_point = 0, recover_joined_squad = 0, recover_leader_in_sight = 0, recover_backup = 0;
    double break_spacing = 0;
    double perceive_low = 0, perceive_high = 0; // seconds until a soldier has understood a loss
    double chain_low = 0, chain_high = 0;
    double rally_seconds = 0, rally_cooldown = 0;
    double collapse_share = 0, collapse_share_leaderless = 0;
    double status_call = 0, last_call_interval = 0;
    Curve break_curve, shaken_curve, pinned_curve, embolden_curve, near_miss_curve, outnumbered_curve;
    MoraleEffect effects[7];    // by MoraleState
    MoraleEffect broken_fights; // broken, for a row that withdraws fighting or a man who keeps his head
};

void read_morale_settings(const Json& object, MoraleSettings& out, Problems& problems);

// What stands around him when something happens. All of it only multiplies the load, so none of it can break him
// by itself.
struct MoraleContext
{
    double outnumbered = 1; // believed enemy strength over living own strength
    bool high_ground_against = false;
    bool high_ground_held = false;
    double cover = -1; // 0 none to 1 full, -1 not known
    bool leader_near = false;
    double mates_near = 0; // share of his squad within mates_near_radius
    bool backup_committed = false;
    bool machines_present = false; // friendly machines fight beside him
    bool friend_present = false;
    double break_scale = 1; // aggression, difficulty and his own spread
    double confidence_scale = 1;
};

// Something that changed in him. The coordinator turns these into events.
enum class MoraleChange
{
    none,
    shaken,
    pinned,
    emboldened,
    breaking,
    calmed, // left shaken, pinned or emboldened
    rallied
};

class MoraleMind
{
  public:
    MoraleMind() = default;
    // `spread` is his personal share of composure_spread, -1 to 1, drawn once.
    void begin(const TraitRow& traits, double spread, double now);
    void traits(const TraitRow& traits);

    // Things that happen to him. `share` of damage is against his reference health.
    MoraleChange hurt(const MoraleSettings& set, const MoraleContext& around, double share, double now, Random& dice);
    // `share` of the squad's strength he now knows to be lost.
    MoraleChange loss(const MoraleSettings& set, const MoraleContext& around, double share, double now, Random& dice);
    MoraleChange leader_lost(const MoraleSettings& set, const MoraleContext& around, double now, Random& dice);
    MoraleChange near_miss(const MoraleSettings& set, const MoraleContext& around, double distance, bool heavy,
                           double now, Random& dice);
    // A machine turned or fell beside him.
    MoraleChange machine_shock(const MoraleSettings& set, const MoraleContext& around, double gain, double now,
                               Random& dice);
    enum class Source
    {
        own,
        seen,
        told
    };
    // Damage he or a mate did. `amount` against the target's reference health.
    MoraleChange success(const MoraleSettings& set, const MoraleContext& around, double amount, bool shield_broken,
                         bool down, Source source, double now, Random& dice);
    // Not dice: these only change how later events weigh.
    void flanked(double now);
    void mate_broke(const MoraleSettings& set, double now);
    void backup_failed(double now);
    void backup_arrived(double now);
    void somebody_commands(double now);

    // Lets time pass: states that end, and the quiet steps of a broken man.
    MoraleChange pass(const MoraleSettings& set, double now, Random& dice);
    // A moment that can bring a broken man back, `chance` before his load is counted.
    MoraleChange recover(const MoraleSettings& set, double chance, double now, Random& dice);
    void last_survivor(bool believed, double now);

    // Transitions somebody orders from outside (a script). They end what stands against the state and start it as
    // if it had come by itself, so it also ends by itself. last_survivor is a belief and not ordered here.
    MoraleChange force(MoraleState wanted, const MoraleSettings& set, double now);
    // The parts of the load and the 2 moods, each with its own fading going on from the new value.
    void set_damage(double value, double now);
    void set_losses(double value, double now);
    void set_leader_load(double value, double now);
    void set_confidence(double value, double now);
    void set_suppression(double value, double now);
    double damage_load(const MoraleSettings& set, double now) const;
    double loss_load(const MoraleSettings& set, double now) const;
    double leader_loss(const MoraleSettings& set, double now) const;

    MoraleState state(double now) const;
    double since() const;
    MoraleEffect effect(const MoraleSettings& set, double now) const;
    // Broken and withdrawing under control instead of running.
    bool fights_back() const;
    double load(const MoraleSettings& set, double now) const;
    double confidence(const MoraleSettings& set, double now) const;
    double suppression(const MoraleSettings& set, double now) const;
    // The chance that he would have broken by now, had he never been lucky. For tests and the debug view.
    double break_chance(const MoraleSettings& set, const MoraleContext& around, double now) const;
    // The coordinator spaces the men who break so the squad does not run as 1.
    void break_at(double when);
    double break_time() const;
    bool is_broken() const;

  private:
    // A value that halves every `half` seconds.
    struct Fading
    {
        double value = 0;
        double at = 0;
        double now(double time, double half) const;
        void add(double amount, double time, double half);
    };
    double weighed(const MoraleSettings& set, const MoraleContext& around, double now) const;
    double damage(const MoraleSettings& set, double now) const;
    double losses(const MoraleSettings& set, double now) const;
    double leader_load(const MoraleSettings& set, double now) const;
    MoraleChange roll(const MoraleSettings& set, const MoraleContext& around, double now, Random& dice);
    // The chance on the way from `proven` to `reached`, which does not depend on the number of steps between.
    static double step_chance(const Curve& curve, double proven, double reached, double scale);
    MoraleChange back(double now);

    TraitRow traits_;
    double composure_ = 0;
    double damage_ = 0, damage_at_ = 0;
    double burst_begin_ = -1, burst_last_ = -1;
    double losses_ = 0, losses_at_ = 0;
    double leader_ = 0, leader_at_ = 0;
    bool commanded_ = true;
    Fading suppression_, confidence_, chain_, shock_;
    Fading proven_break_, proven_shaken_, proven_pinned_, proven_bold_;
    double flanked_at_ = -kAnyNumber, failed_at_ = -kAnyNumber, arrived_at_ = -kAnyNumber;
    bool shaken_ = false, pinned_ = false, bold_ = false, broken_ = false, fights_ = false, rallied_ = false;
    bool last_ = false;
    double shaken_at_ = 0, pinned_at_ = 0, bold_at_ = 0, broken_at_ = 0, rallied_at_ = 0, last_at_ = 0;
    double quiet_from_ = 0;
    double began_ = 0;
};
} // namespace npci
