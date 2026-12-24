// Where a soldier's weapon really points, how likely a shot hits, and at which distance its weapon does best.
// The aim is a body with inertia: it starts after a reaction time, runs behind a moving target, overshoots and
// settles, later after a wide turn. Nothing is a table of hit chances. Engine-free.
#pragma once

#include <string_view>

#include "../data/settings_json.hpp"
#include "../kernel/kernel.hpp"
#include "../kernel/types.hpp"

namespace npci
{
struct AimSettings
{
    double reaction_min_s = 0; // never 0
    double reaction_max_s = 0;
    double reaction_stress = 0; // added share of the reaction time at full stress
    double settle_s = 0;        // for a small turn
    double settle_per_degree_s = 0;
    double settle_stress = 0;
    double damping = 0;       // below 1 overshoots
    double lead_share = 0;    // how much of the target's speed the hand anticipates, 1 all of it
    double sway_degrees = 0;  // never fully still
    double sway_stress = 0;   // degrees added at full stress
    double sway_period_s = 0;
    double sway_ratio = 0; // the up and down wave against the sideways one
    double forget_s = 0;      // without a look for this long the target has to be aimed at again
    double target_radius = 0; // of a body, for the hit chance
    double wait_chance = 0;   // below this hit chance an aimed shot waits for the hand to settle
    double wait_s = 0;        // but not longer than this
    double settle_left = 0;   // share of the turn that is left after the settle time
    double spring_steps = 0;  // steps per time constant of the hand, more is finer
    double opening_miss = 0;  // share of the first shots after the reaction that become near misses
    double unaware_miss = 0;  // the same while his enemy does not know of him
    double miss_near = 0;     // a near miss passes at least this many target radii beside the body
    double miss_far = 0;      // and at most this many
};

// What the squad's difficulty and his own state make of his reaction.
struct AimSkill
{
    double reaction_scale = 1;
    double reaction_floor_s = 0; // never faster than this
};

struct EnvelopeSettings
{
    double sample_step = 0;
    double keep_share = 0; // distances with at least this share of the best advantage belong to the band
    double settled_error = 0; // degrees
};

bool read_aim_settings(const Json& object, AimSettings& out, Problems& problems);
bool read_envelope_settings(const Json& object, EnvelopeSettings& out, Problems& problems);
// Both from the text of fire.json.
bool read_aim_file(std::string_view text, AimSettings& aim, EnvelopeSettings& envelope, Problems& problems);

struct AimError
{
    double yaw = 0; // degrees, left is positive
    double pitch = 0; // degrees, up is positive
    double size() const;
};

class AimModel
{
  public:
    // `wanted` is the direction to the target. A new target, or one not looked at for a while, starts over from
    // `weapon`, the direction the weapon points now.
    void step(double now, Handle target, const Vec3& wanted, const Vec3& weapon, double stress, Random& random,
              const AimSettings& settings, const AimSkill& skill = {});
    // The weapon's direction minus the wanted one. 0 without a target.
    AimError error() const;
    // Pushes the weapon off its target. It settles again on its own.
    void push(const AimError& error);
    Handle target() const
    {
        return target_;
    }
    // Whether the soldier has reacted to its target yet.
    bool reacted() const
    {
        return reacted_;
    }
    double reacts_at() const
    {
        return reacts_at_;
    }
    double started() const
    {
        return started_;
    }
    void clear();

  private:
    Handle target_ = kNoHandle;
    double last_ = 0;
    double started_ = 0;
    double reacts_at_ = 0;
    double settle_ = 0;
    double yaw_ = 0, pitch_ = 0;
    double yaw_speed_ = 0, pitch_speed_ = 0;
    double wanted_yaw_ = 0, wanted_pitch_ = 0;
    double sway_phase_ = 0;
    double sway_ = 0;
    double sway_period_ = 1;
    double sway_ratio_ = 1;
    bool reacted_ = false;
};

// How far `direction` is off `wanted`.
AimError error_between(const Vec3& wanted, const Vec3& direction);
// `direction` turned by the error.
Vec3 turned(const Vec3& direction, const AimError& error);
// A direction inside a cone of `full_degrees`, spread evenly over its cross section.
Vec3 in_cone(const Vec3& direction, double full_degrees, Random& random);

// The share of the weapon's cone that lies on a body: the overlap of 2 circles.
double hit_chance(double error_degrees, double spread_degrees, double distance_in, double target_radius);
// Whether an aimed shot goes out now.
bool shot_ready(double chance, double now, double reacted_at, const AimSettings& settings);

// What the envelope needs of a weapon.
struct WeaponCurve
{
    double damage_near = 0;
    double damage_far = 0;
    double near_distance = 0;
    double far_distance = 0;
    double range = 0; // no shot beyond
    double shots_per_second = 0;
    double burst = 1; // mean
    double rest = 0;  // mean
    double spread_degrees = 0;
};

double damage_at(const WeaponCurve& weapon, double distance_in);
// Expected damage per second, rests and misses included.
double damage_rate(const WeaponCurve& weapon, double distance_in, double target_radius, double error_degrees);

struct Band
{
    double low = 0;
    double high = 0;
    double best = 0;
};

// The distances where `own` does relatively best. Null `enemy`: judged by the own damage rate alone.
// False when the weapon does no damage at any distance.
bool best_band(const WeaponCurve& own, const WeaponCurve* enemy, double engage_min, double engage_max,
               double target_radius, const EnvelopeSettings& settings, Band& out);
} // namespace npci
