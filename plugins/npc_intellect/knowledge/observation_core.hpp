// What soldiers notice about a player beyond its place: what it does, what it may have left, what it knows, what it
// tends to do and how dangerous it is. All of it is worked out from observations somebody could make, never from
// the player's real numbers. Engine-free.
#pragma once

#include <functional>
#include <limits>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "knowledge_api.hpp"
#include "settings_section.hpp"

namespace npci
{
struct ObservationRow
{
    double seen_within = 0;  // distance at which it can be seen, 0 for not at all
    double heard_within = 0; // distance at which it can be heard, 0 for not at all
    double remark_chance = 0;
    double remark_cooldown = 0; // seconds per squad
    std::string habit;          // group the choice belongs to, empty when it is no habit
    std::string trait;          // trait it proves, empty for none
    std::string effect;         // what it says about its means, 1 of observation_effects(), empty for nothing
    std::string move;           // 1 of player_moves() that it counts as, empty for none
};

struct ObservationSettings
{
    double keep = 300; // seconds a record is kept
    double heard_error_share = 0.15;
    double interval = 1; // the same thing by the same player is a new record after this
    double kill_within = 3; // a soldier who dies this soon after somebody hurt him was killed by that one
    std::map<std::string, ObservationRow, std::less<>> rows;
};

// Times and sizes come from the game's data of the weapon that was seen. reload_time, magazine_shots and heal_time
// stand in only while nobody could tell the weapon.
struct ResourceSettings
{
    double reload_time = 2.5;
    double magazine_shots = 30;
    double heal_time = 5;
    double hit_share = 0.15;    // hurt per hit that was seen to land
    double hurt_half_life = 10;
    double ability_time = 25; // how long an ability is taken to be gone after it was used
    double confidence_half_life = 15;
    double shield_known_for = 20; // seconds the shield that was seen last is worth something
    double shield_recovery = 25;  // seconds after which a broken shield is taken to be back
    double weapon_seen_within = 1500;  // distance at which a weapon can be told by sight
    double weapon_heard_within = 3000; // and by the sound of its shot
    double weapon_heard_confidence = 0.6;
    double weapon_half_life = 30;
    double curve_step = 250; // distance between 2 points of the curve of a weapon
    double miscount_distance = 5000;  // at this distance a count of shots can be off by all of it
    double miscount_per_shooter = 0.15; // and by this share for every other one who shoots at the same time
    double shooting_window = 1;       // seconds after a shot in which somebody still counts as shooting
    double heavy_share = 0.5;  // a weapon whose shot takes this share of a soldier's health is a heavy one
    double absorb_share = 1.5; // damage beyond this many times a soldier's health, and still up
    double absorb_window = 6;  // seconds that damage is added up
    double titan_eye_factor = 2; // eyes this many times as high above the feet as a soldier's
    double displaced_within = 1.5; // a burst of speed this soon after an ability came from it
};

struct AwarenessSettings
{
    double half_life = 6;
    double seen_gain = 0.5;  // the opponent looked this way
    double heard_gain = 0.2; // the soldier made a noise it could hear
    double view_angle = 35;    // degrees off its view direction in which an opponent notices a soldier
    double look_interval = 1;  // seconds of looking that count as 1 more look
    double pre_aim_below = 0.2; // aimed at while its awareness was no higher than this and nobody was in sight
    double unaware_below = 0.15; // below this it has no idea of the soldier
    double full_distance = 800;  // up to here a look counts in full, further off it counts by the size in its view
    double still_share = 0.5;    // what a look counts at a soldier who stands still
    double still_speed = 40;     // slower than this stands still
};

struct HabitSettings
{
    double half_life = 120;
    double least = 3; // evidence before a habit counts, and the weight of doubt
};

struct ThreatClassRow
{
    std::string name;
    double at = 0;
};

struct ThreatSettings
{
    std::map<std::string, double, std::less<>> traits;
    std::vector<ThreatClassRow> classes; // the highest reached one is the class
    double kills_for_full = 4;
    double kill_weight = 0.6;
    double fast_factor = 1.3;  // faster than the sprint speed by this much is superior movement
    double climb_speed = 250;  // so is going up faster than this
    std::string movement_trait;
    double spot_threshold = 0.5;
    double respot_after = 20;
};

void read_observation_settings(const Json* object, ObservationSettings& out, SettingsReport& report);
void read_resource_settings(const Json* object, ResourceSettings& out, SettingsReport& report);
void read_awareness_settings(const Json* object, AwarenessSettings& out, SettingsReport& report);
void read_habit_settings(const Json* object, HabitSettings& out, SettingsReport& report);
void read_threat_settings(const Json* object, ThreatSettings& out, SettingsReport& report);

const std::vector<std::string>& observation_effects();
// What a look of the opponent at a soldier counts, 0 to 1: less the smaller he looks and when he does not move.
double look_strength(const AwarenessSettings& settings, double gap, double speed);

// Whether somebody at `gap` could perceive it, and how. False when not.
bool perceivable(const ObservationSettings& settings, std::string_view what, bool in_sight, float gap, KnownBy& by);

class ObservationLog
{
  public:
    // False when it is the same thing again within the interval.
    bool add(const ObservationSettings& settings, const Observation& observation);
    std::vector<Observation> since(SquadId squad, double time) const;
    std::vector<Observation> since(double time) const;
    void prune(const ObservationSettings& settings, double now);
    void end_squad(SquadId squad);
    // Whether somebody of the squad says something about it. `luck` is 0 to 1.
    bool remark(const ObservationSettings& settings, const Observation& observation, double luck);

  private:
    std::vector<Observation> records_;
    std::map<std::pair<SquadId, std::string>, double> remarked_;
};

// S03. 1 per squad and opponent.
class ResourceModel
{
  public:
    void shot(double now, double count);
    // `seconds` as the game's data says, 0 for the weapon that was seen, or what the settings assume.
    void reload(double now, double seconds = 0);
    void heal(double now, double seconds = 0);
    void heal_stopped(const ResourceSettings& settings, double now);
    // `share` of the shield that was left when somebody saw a hit.
    void shield(double share, double now);
    void weapon(const SeenWeapon& seen);
    bool weapon(const ResourceSettings& settings, double now, SeenWeapon& out) const;
    void hit(const ResourceSettings& settings, double now);
    void ability(double now);
    // Takes an estimate somebody else made.
    void assume(const ResourceSettings& settings, const ResourceEstimate& estimate, double now);
    ResourceEstimate estimate(const ResourceSettings& settings, double now) const;

  private:
    double reload_time(const ResourceSettings& settings) const;
    double heal_time(const ResourceSettings& settings) const;
    // "It has not happened". Not a time below 0: a start that is counted back from an estimate early in a level
    // lies below 0 too and would then be lost.
    static constexpr double kNever = -std::numeric_limits<double>::infinity();
    static constexpr bool known(double time) { return time != kNever; }

    std::map<std::string, double> fired_; // shots since the last reload, by weapon
    double reload_ = kNever;
    double reload_seconds_ = 0;
    double heal_ = kNever;
    double heal_seconds_ = 0;
    double shield_ = 1;
    double shield_time_ = kNever;
    double broken_ = kNever;
    SeenWeapon weapon_;
    bool weapon_known_ = false;
    double hurt_ = 0;
    double hurt_time_ = 0;
    double ability_ = kNever;
    double evidence_ = kNever;
};

// S01. 1 per opponent and soldier.
class AwarenessModel
{
  public:
    // May be called at every tick the opponent looks this way.
    void looked_at(const AwarenessSettings& settings, double now, double strength = 1);
    void heard(const AwarenessSettings& settings, double now);
    void hurt(double now); // it hit the soldier, so it knows
    void assume(double wanted, double now);
    // True when it began to aim at the soldier's place before it could know of him.
    bool aimed(const AwarenessSettings& settings, bool on_target, bool in_sight, double now);
    Awareness state(const AwarenessSettings& settings, double now) const;

  private:
    double level(const AwarenessSettings& settings, double now) const;
    void gain(const AwarenessSettings& settings, double amount, double now);

    double level_ = 0;
    double time_ = 0;
    double looked_ = 0;
    bool ever_looked_ = false;
    bool aimed_ = false;
    bool pre_aimed_ = false;
    double pre_aimed_since_ = 0;
};

// S13. What 1 soldier noticed 1 player do.
class HabitModel
{
  public:
    void add(const HabitSettings& settings, const std::string& group, const std::string& what, double now);
    std::vector<Habit> habits(const HabitSettings& settings, double now) const;
    // How much of it he still has, so whoever noticed most can be asked.
    double evidence(const HabitSettings& settings, double now) const;
    bool empty() const;

  private:
    struct Count
    {
        double amount = 0;
        double time = 0;
    };
    std::map<std::pair<std::string, std::string>, Count> counts_;
};

// How dangerous 1 soldier has seen 1 opponent be.
class ThreatModel
{
  public:
    void trait(const ThreatSettings& settings, std::string_view name);
    void moved(const ThreatSettings& settings, const Vec3& velocity, double sprint_speed);
    void killed();
    double value(const ThreatSettings& settings) const;
    std::string threat_class(const ThreatSettings& settings) const;

  private:
    double best_ = 0;
    double kills_ = 0;
};

// When a squad called out how dangerous an opponent is.
class ThreatCall
{
  public:
    // True when it should now: it is dangerous enough and was not called out for a while, or it turned out to be of
    // another class.
    bool due(const ThreatSettings& settings, double value, const std::string& threat_class, double now);

  private:
    double time_ = 0;
    bool made_ = false;
    std::string class_;
};
} // namespace npci
