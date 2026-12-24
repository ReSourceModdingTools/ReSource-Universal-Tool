// How wary a soldier is: relaxed, suspicious, combat. Small signs add up to suspicion, suspicion fades slowly, and
// only a perceived or reported opponent makes it combat. The boundaries up and down lie apart, so a soldier does
// not flicker between 2 states. Engine-free. The settings are alert.json.
#pragma once

#include <functional>
#include <map>
#include <string>
#include <string_view>

#include "knowledge_api.hpp"
#include "settings_section.hpp"

namespace npci
{
struct StimulusRow
{
    double weight = 0;
    double range = 0;     // the weight falls to 0 at this distance, 0 for no falloff
    double at_least = 0;  // suspicion does not stay below this after it
    bool contact = false; // goes straight to combat
    std::string says;     // event a soldier who is not in combat publishes about it, empty for none
    std::string sense;    // what the voice says it was: seen or heard
};

struct AlertSettings
{
    double suspicious_above = 0.4;
    double relaxed_below = 0.15;
    double hold = 4; // seconds before suspicion starts to fade
    double half_life = 20;
    double combat_hold = 12;        // seconds without contact and without a search until combat ends
    double stand_down_level = 0.8;  // suspicion right after combat
    double after_combat = 90;       // seconds after combat during which suspicion stays at least
    double after_combat_level = 0.4; // this high
    double report_contact = 0.5;    // a report at least this sure is a contact
    double report_share = 0.8;      // part of a speaker's suspicion the listener takes over
    bool raise_game_state = true;   // the game's own state of an idle soldier follows the ladder up and back
    double publish_interval = 1;    // the same soldier voices suspicion no more often than this
    std::map<std::string, StimulusRow, std::less<>> stimuli;
    std::map<std::string, std::string, std::less<>> conditions; // a condition of the game to the row it stands for
};

bool read_alert_settings(std::string_view text, AlertSettings& out, Problems& problems);

class AlertLadder
{
  public:
    // False when alert.json has no such row, or when it was too far away to matter.
    // `range` above 0 takes the place of the row's range.
    bool stimulus(const AlertSettings& settings, std::string_view name, float gap, double strength, const Vec3& where,
                  double now, double range = 0);
    // Suspicion taken over from somebody who said so.
    void told(const AlertSettings& settings, double suspicion_of_speaker, const Vec3& where, double now);
    void contact(const Vec3& where, double now);
    // A search that gave up or found nothing.
    void stand_down(const AlertSettings& settings, double now);
    // An order or a script: the ladder takes the step itself, so the change is reported like any other.
    void command(const AlertSettings& settings, AlertLevel level, const Vec3& where, double now);
    // Sets the suspicion. The level follows at the next update by its usual boundaries.
    void assume(double wanted, double now);
    void look_at(const Vec3& where, double now);
    // Combat does not run out while a search is on.
    void searching(bool on);
    // True when the level changed since the last call.
    bool update(const AlertSettings& settings, double now);
    AlertState state(const AlertSettings& settings, double now) const;
    // The level the last update left it at.
    AlertLevel reported() const;

  private:
    double suspicion(const AlertSettings& settings, double now) const;
    void raise(const AlertSettings& settings, double amount, double at_least, const Vec3& where, double now);
    void enter(AlertLevel level, double now);

    AlertLevel level_ = AlertLevel::relaxed;
    AlertLevel reported_ = AlertLevel::relaxed;
    double value_ = 0;
    double raised_ = 0;
    double since_ = 0;
    double last_contact_ = 0;
    double floor_until_ = 0;
    bool searching_ = false;
    Vec3 cause_;
    double cause_weight_ = 0;
    bool has_cause_ = false;
};
} // namespace npci
