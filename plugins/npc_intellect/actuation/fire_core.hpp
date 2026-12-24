// How an NPC fires: bursts as shares of its weapon's own data, holding fire in 3 layers, the line of fire against
// every friend, and lowering the weapon for a friend who crosses it. Engine-free.
#pragma once

#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "../data/settings_json.hpp"
#include "../kernel/types.hpp"

namespace npci
{
// The 6 burst numbers of a weapon's settings block. Season 3 reads only the 4 that depend on aiming precision.
struct BurstFields
{
    int plain_min = 1;
    int plain_max = 1;
    int low_min = 1; // at the lowest precision
    int low_max = 1;
    int high_min = 1; // at the highest precision
    int high_max = 1;
};

// Which of them the weapon's file really holds. A value of 1 says nothing: it is also what the game fills in.
struct BurstKeys
{
    bool plain_min = false;
    bool plain_max = false;
    bool any_precision = false;
};

// The 1 repair rule: a file with the plain pair and none of the precision keys means the plain pair everywhere.
// True when the fields were changed or already fit the rule, so mods of this weapon are mirrored too.
bool repair_burst(const BurstKeys& authored, BurstFields& fields);
// The settings of a repaired weapon after its mods. A mod that changed only the plain pair is mirrored; a
// precision value the mod itself set stays.
void mirror_burst(const BurstFields& base, BurstFields& modded);

struct FireRate
{
    double burst_share_min = 0; // of the magazine
    double burst_share_max = 0;
    double rest_scale_min = 1; // of the weapon's own rest
    double rest_scale_max = 1;
    double precision_bias = 0;
    bool own_burst = false; // true: the weapon's own burst, the shares are not used
    bool holds = false;     // true: no shot at all
};

struct LaneSettings
{
    double look_ahead_s = 0;
    double margin = 0;        // added to a friend's body radius
    double body_radius = 0;
    double body_height = 0;   // standing
    double beyond_target = 0; // bullets that miss go on
};

struct LoweringSettings
{
    double clear_s = 0; // the lane has to stay clear this long before the weapon comes up
    double raise_s = 0; // from low to ready
};

struct FireSettings
{
    std::map<std::string, FireRate, std::less<>> rates;
    LaneSettings lane;
    LoweringSettings lowering;
    double pause_ahead_s = 0; // how far ahead the next shot is moved at most, so the game does not start a rest
};

bool read_fire_settings(std::string_view text, FireSettings& out, Problems& problems);

struct FireRanges
{
    int burst_min = 1;
    int burst_max = 1;
    double rest_min = 0;
    double rest_max = 0;
};

// `own` is what the game worked out for this weapon and NPC. Null `rate`: unchanged. A weapon that fires single
// shots by design stays that way. Without `long_bursts` a burst never gets longer than the weapon's own.
FireRanges shape_fire(const FireRate* rate, const FireRanges& own, int clip_size, bool long_bursts);

// The 3 layers. Decision: `ceased` (ordered). Tick: `pause_until`. Bullet: `bullets_until`.
struct FireHold
{
    bool ceased = false;
    double pause_until = 0;
    double bullets_until = 0;
};

bool bullet_allowed(const FireHold& hold, double now);
// The next shot time to write this tick. Never earlier than `next_shot`.
double paused_next_shot(const FireHold& hold, double now, double next_shot, double pause_ahead_s);

struct Lane
{
    Vec3 from;
    Vec3 to;
    double spread_degrees = 0; // full angle
};

struct LaneBody
{
    Handle who = kNoHandle;
    Vec3 origin; // feet
    Vec3 velocity;
    double height = 0; // 0: the height of the settings
};

struct LaneHit
{
    bool blocked = false;
    Handle who = kNoHandle;
    double in_seconds = 0; // 0: in the lane now
};

// The first friend who is, or within the look-ahead time will be, where bullets may go.
LaneHit test_lane(const Lane& lane, const std::vector<LaneBody>& friends, Handle self, const LaneSettings& settings);
// Whether walking from `from` to `to` leads through somebody's lane.
bool way_crosses_lane(const Vec3& from, const Vec3& to, const Lane& lane, const LaneSettings& settings);

// Lowering for 1 soldier. Bullets stop in the same step in which the lane is blocked, whatever the clip does.
class WeaponLowering
{
  public:
    enum class Phase
    {
        up,
        low,
        raising
    };
    struct Input
    {
        double now = 0;
        bool blocked = false;
        int shots_left = 0; // of the running burst
        bool resting = false;
    };
    struct Output
    {
        bool stop_bullets = false;
        bool lower = false; // start the lowered clip
        bool raise = false; // end it
        int restore_shots = 0; // above 0: continue the burst that was cut
    };
    Output step(const Input& input, const LoweringSettings& settings);
    Phase phase() const
    {
        return phase_;
    }
    double since() const
    {
        return since_;
    }

  private:
    Phase phase_ = Phase::up;
    double since_ = 0;
    double last_blocked_ = 0;
    int cut_ = 0;
};
} // namespace npci
