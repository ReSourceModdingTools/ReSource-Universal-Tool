// How a soldier sees and hears (S22): how long it takes to notice somebody, what a noise tells and how far off it
// is heard to be, and which of the engine's own memory writes stand for a perception. Engine-free.
// The settings are senses.json.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "../knowledge/settings_section.hpp"
#include "senses_api.hpp"

namespace npci
{
enum class Vigilance
{
    idle,
    alert,
    combat
};

struct NoticeSettings
{
    double least = 0.25; // no human notices faster, whatever the rest says. Above 0.
    double identify = 0.4; // time to make out what it is, up close in good conditions
    double near_distance = 300;
    double far_distance = 2000;
    double far_factor = 2.5; // at far_distance and beyond
    double idle_factor = 3;
    double alert_factor = 1.75;
    double combat_factor = 1;
    double spread = 0.25;       // people differ by up to this share
    double centre_angle = 30;   // degrees off the view direction up to which nothing is lost
    double edge_angle = 65;     // half the view cone, where side_factor holds
    double side_factor = 2;
    double pressure_narrowing = 0.7; // the cone under full pressure
    double dark_factor = 2.5;   // in the dark
    double disoriented_factor = 1; // when a blast or a stun hit him with full strength
    double least_exposed = 0.15; // less of a body than this cannot be made out
    double exposed_factor = 2.5; // when just that much shows
    double fast_speed = 300;    // movement at this speed catches the eye
    double moving_factor = 0.7;
    double still_speed = 20;    // and somebody this still is missed more easily
    double still_factor = 1.4;
    double reacquire_factor = 0.7; // somebody known to be around
    double forget_after = 1.5;     // out of sight for this long starts over
    double glimpse_at = 0.5;       // this far into noticing, a soldier feels that something is there
    double remember = 20;          // noticed within this many seconds counts as known to be around
};

struct HearingSettings
{
    double error_share = 0.15; // error of the place per unit of distance
    double least_error = 40;
    double react = 0.3; // seconds between a noise and the reaction to it. Above 0.
    double repeat_after = 2; // the same source is a new sign after this
    double walk_range = 200;  // units. A player's walking step is heard no farther than this
};

// A kind of noise by the engine's own sound bits.
struct NoiseRow
{
    std::vector<std::string> bits; // names of values in bindings.json, group sound
    std::string stimulus;          // row of alert.json
    bool places = false;           // tells where its owner is
    bool own_range = false;        // carries as far as the engine says, not as far as alert.json does
    bool footstep = false;         // of a player, it carries by how he moves
};

// How a player moves when his step sounds. Sliding and sprinting are both Loud.
enum class Gait
{
    Loud,
    Walking,
    Crouched
};

// How far a player's step carries: the game's own range when loud, walk_range at most when walking. Below 0: no
// one hears it.
double step_range(Gait gait, double engine_range, double walk_range);

struct ShareSettings
{
    bool gate_squad = true;   // hold back what the engine passes from 1 teammate to another
    bool gate_spotting = true; // and what it gives the whole team without a speaker
    bool needs_weapon = true; // only soldiers who carry a weapon talk; anything else keeps the engine's sharing
    bool blur_heard = true;   // the engine writes the exact place of a noise; give it the place as it is heard
};

struct ZoneSettings
{
    double margin = 120;         // keep this far out of a harmful zone
    double conceal_notice = 200; // a concealed person can be noticed inside this distance
};

struct SensesSettings
{
    NoticeSettings notice;
    HearingSettings hearing;
    ShareSettings sharing;
    ZoneSettings zones;
    std::vector<NoiseRow> noises; // the first row whose bit is set names the noise
};

bool read_senses_settings(std::string_view text, SensesSettings& out, Problems& problems);

// Everything about 1 look at somebody. Negative angle: unknown, counts as straight ahead.
struct Look
{
    float distance = 0;
    double angle = -1;  // degrees off the view direction
    Vigilance vigilance = Vigilance::idle;
    double exposed = 1;
    double light = 1;
    double speed = 100;
    double pressure = 0;
    double disoriented = 0; // 0 to 1
    bool known = false; // was noticed not long ago
    bool concealed = false;
    double person = 0;  // -1 to 1, how much slower than others this soldier is
    double reaction = 1; // his trait of that name, 1 is average and more is slower
};

// Whether the look can end in noticing at all.
bool can_notice(const SensesSettings& settings, const Look& look);
// Seconds until it is noticed under these conditions. Never below NoticeSettings::least.
double notice_time(const NoticeSettings& settings, const Look& look);

// 1 observer looking at 1 target. The conditions may change while the look goes on.
class Notice
{
  public:
    // To be called at every look that has a free line. True from the moment the target is noticed.
    bool look(const SensesSettings& settings, Look look, double now);
    // Puts the look at a point between 0 and 1. The least notice time counts again from here, and noticing still
    // takes a look with a free line.
    void assume(double share, double now);
    double progress(const NoticeSettings& settings, double now) const;
    bool noticed(const NoticeSettings& settings, double now) const;
    // When nothing can depend on it any more.
    bool over(const NoticeSettings& settings, double now) const;

  private:
    double progress_ = 0;
    double began_ = 0;
    double last_ = 0;
    double noticed_ = 0;
    bool looking_ = false;
    bool ever_ = false;
};

// Where a noise is heard to come from. `error_x` and `error_y` are random, -1 to 1.
struct HeardPlace
{
    Vec3 position;
    float error_radius = 0;
};
// `travelled` is how far the sound went through the open, below 0 when nobody could say; then the straight line counts.
HeardPlace heard_place(const HearingSettings& settings, const Vec3& listener, const Vec3& source, double error_x,
                       double error_y, double travelled = -1);

// What a write into a soldier's enemy memory stands for. The numbers come from bindings.json.
struct WriteReasons
{
    int seen = 0;
    int heard = 0;
    std::vector<std::int64_t> hurt;
    int told = 0;
    int given = 0;
};

enum class WriteAnswer
{
    pass, // the engine goes on
    blur, // the same with the place as it is heard
    hold  // the engine does not write; a voice has to tell it
};

struct MemoryWrite
{
    int reason = 0;
    bool has_reporter = false;
    bool own_report = false; // the plugin itself delivers what a voice said
    bool talks = false;      // the receiver belongs to the soldiers who talk
};

Sense sense_of(const WriteReasons& reasons, const MemoryWrite& write);
WriteAnswer answer_write(const ShareSettings& settings, const WriteReasons& reasons, const MemoryWrite& write);

// What a hazard or an ability calls for, from what can be observed about it. `last` is the place its user was
// perceived last, null when it never was.
ZoneAnswer answer_zone(const ZoneSettings& settings, const ZoneTraits& zone, const Vec3* last);
} // namespace npci
