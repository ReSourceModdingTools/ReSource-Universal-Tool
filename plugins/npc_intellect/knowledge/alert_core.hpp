// How wary a soldier is: relaxed, suspicious, combat. Small signs add up to suspicion, suspicion fades slowly, and
// only a perceived or reported opponent makes it combat and all of it. He remembers where something disturbed him:
// the next time around there worries him more, for longer. The boundaries up and down lie apart, so a soldier does
// not flicker between 2 states. Engine-free. The settings are alert.json.
#pragma once

#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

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

// What earlier disturbances do to a soldier.
struct AlertMemory
{
    double seconds = 0;  // a disturbance is remembered that long, 0: not at all
    double radius = 0;   // units around it that count as the same neighbourhood
    double apart = 0;    // seconds of quiet after which the next sign there is a new disturbance
    double least = 0;    // suspicion a sign has to be worth to be remembered
    double stronger = 0; // each earlier one there makes a sign that much stronger, as a share
    double stronger_most = 1;
    double slower = 0; // and the suspicion fade that much slower
    double slower_most = 1;
    double longer = 0; // and the search that much longer
    double longer_most = 1;
    double lasting = 0; // suspicion that stays for each one while it is remembered, anywhere
    double lasting_most = 0;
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
    double unconfirmed_most = 0.95; // as far as signs alone bring him. All of it is for an opponent he knows is there
    double report_contact = 0.5;    // a report at least this sure is a contact
    double report_share = 0.8;      // part of a speaker's suspicion the listener takes over
    bool raise_game_state = true;   // the game's own state of an idle soldier follows the ladder up and back
    double publish_interval = 1;    // the same soldier voices suspicion no more often than this
    AlertMemory memory;
    std::map<std::string, StimulusRow, std::less<>> stimuli;
    std::map<std::string, std::string, std::less<>> conditions; // a condition of the game to the row it stands for
};

// What an area somebody marked does to signs that come from there. 1 changes nothing.
struct AreaWeight
{
    double suspicion = 1;
    double search = 1; // how much longer the search takes
};

// A ball, or a box when it has a size, turned by `yaw` degrees.
struct MarkedArea
{
    Vec3 centre;
    double radius = 0;
    Vec3 half; // of the box
    double yaw = 0;
    AreaWeight weight;
    bool holds(const Vec3& where) const;
    double room() const; // how big it is, to compare 2 of them
};

bool read_alert_settings(std::string_view text, AlertSettings& out, Problems& problems);

class AlertLadder
{
  public:
    // False when alert.json has no such row, or when it was too far away to matter.
    // `range` above 0 takes the place of the row's range.
    bool stimulus(const AlertSettings& settings, std::string_view name, float gap, double strength, const Vec3& where,
                  double now, double range = 0, const AreaWeight& area = {});
    // Suspicion taken over from somebody who said so, and how thoroughly he wants to look.
    void told(const AlertSettings& settings, double suspicion_of_speaker, const Vec3& where, double now,
              double search = 1);
    void contact(const Vec3& where, double now);
    // A search that gave up or found nothing.
    void stand_down(const AlertSettings& settings, double now);
    // An order or a script: the ladder takes the step itself, so the change is reported like any other.
    void command(const AlertSettings& settings, AlertLevel level, const Vec3& where, double now);
    // Sets the suspicion. The level follows at the next update by its usual boundaries. 0 also makes him forget what
    // disturbed him before.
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
    // A place where something was, and how many times.
    struct Disturbance
    {
        Vec3 where;
        double last = 0;
        int count = 1;
    };
    // How many earlier ones he remembers around there. `add`: this one is remembered from now on.
    int remember(const AlertSettings& settings, const Vec3& where, double now, bool add);
    double lasting(const AlertSettings& settings, double now) const;
    void wary(const AlertSettings& settings, int earlier, double search);
    double suspicion(const AlertSettings& settings, double now) const;
    void raise(const AlertSettings& settings, double before, double amount, double at_least, const Vec3& where,
               double now);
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
    double fades_ = 1;  // how much slower than usual, until he is relaxed again
    double search_ = 1; // how much longer he looks, until then
    std::vector<Disturbance> disturbances_;
};
} // namespace npci
