// Listening in on a squad's net. By default only people near a speaker hear him. A tap sends the radio copy of 1
// squad's messages to the player who holds it, and to nobody else unless the data shares it. Engine-free.
#pragma once

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "../kernel/kernel.hpp"
#include "comms_api.hpp"
#include "facts.hpp"

namespace npci
{
enum class TapCarrier
{
    alive, // a living radio carrier, a hacked machine
    dead,  // the radio of a carrier who fell
    object // a comms object of the map
};

// When a tap keeps the squad from using its radio.
enum class RadioCut
{
    never,
    running, // as long as it runs: a jammer, a machine that changed sides
    noticed  // once the squad found out, it keeps off the radio for a while
};

enum class TapWho
{
    anyone,
    enemies, // players of another team than the squad
    allowed  // only players a script allowed
};

struct TapKind
{
    std::string id;
    TapCarrier carrier = TapCarrier::alive;
    TapWho who = TapWho::enemies;
    bool by_use = false;                 // starts with the use button near the carrier
    std::vector<std::string> by_events;  // or with an event: source the player, subject the carrier
    double range = 0;                    // to start it
    double facing = -1;                  // how straight the player has to look at it, 1 exactly, -1 any way
    double keep_range = 0;               // 0: once started the distance no longer matters
    double seconds = 0;                  // 0: no end by time
    bool needs_radio = false;            // the squad must have a living radio carrier the whole time
    std::vector<std::string> hears;      // kinds of messages that are passed on
    std::vector<std::string> not_hears;
    bool share_team = false;             // the player's whole team hears it
    bool copy_in_earshot = true;         // also while the player can hear the speaker himself
    double notice_chance = 0;            // whether the squad finds out
    NumberPair notice_after;             // seconds
    bool notice_ends = false;
    RadioCut cuts = RadioCut::never;
    bool cuts_squad = false;             // the whole squad, else only the carrier
    double cut_seconds = 0;              // how long they keep off the radio after they found out
    bool denies = false;                 // the player can deny a call for backup he listens to, with the use button
    // The trait of its carrier that works against it, 0 not at all to 1 it cannot be done. Empty: none does.
    std::string resist;
    // With the use button: how long the button is held longer against a resistance of a half. It grows to no end at 1.
    double resist_seconds = 0;
};

struct TapSettings
{
    bool enabled = true;
    double body_seconds = 0; // how long a dead carrier's radio works, 0: for ever
    std::vector<TapKind> kinds;
};

bool read_taps(const Json& object, TapSettings& out, Problems& problems);

// What the glue knows about a player and the thing he wants to tap.
struct TapSight
{
    bool player_alive = false;
    bool carrier_there = false;
    double distance = 0;
    double facing = 1;
    bool enemies = false; // the player and the squad are on different sides
    double resistance = 0; // of the trait the kind names, 0 to 1
};

struct FallenRadio
{
    Handle body = kNoHandle;
    SquadId squad = kNoSquad;
    Vec3 position;
    double time = 0;
};

// A carrier whose radio is jammed, and for how long.
struct Jammed
{
    Handle carrier = kNoHandle;
    double seconds = 0;
};

class Taps
{
  public:
    void configure(TapSettings settings);
    const TapSettings& settings() const;
    const TapKind* kind(std::string_view id) const;

    void set_carrier(Handle soldier, SquadId squad, bool carries);
    bool carrier(Handle soldier) const;
    const std::unordered_map<Handle, SquadId>& carriers() const;
    bool has_radio(SquadId squad) const;
    // A soldier died. When he carried a radio it stays where he fell.
    void died(Handle soldier, const Vec3& where, double now);
    // He laid down his arms: his radio stays where he stands, like that of a fallen man, and he is off the net.
    void leave_net(Handle soldier, const Vec3& where, double now);
    // He is armed again and picks his radio up when it still works.
    void join_net(Handle soldier);
    bool off_net(Handle soldier) const;
    void forget(Handle soldier);
    const std::vector<FallenRadio>& fallen() const;

    // Jams these carriers for some seconds, longer when they are jammed already. A squad without a carrier outside
    // of it loses its radio as a whole, the others only the radios inside. False when none of them carries 1.
    bool jam(const std::vector<Handle>& inside, Handle by, double seconds, double now);
    // The same with a time of its own for each: the squad is back as soon as the first of them is.
    bool jam(const std::vector<Jammed>& inside, Handle by, double now);
    bool jammed(SquadId squad, double now) const;
    // Follows a squad's call for backup by the events "backup.*". Who listens in when it is granted learns where and
    // when they land: "tap.landing", source the caller, subject the player.
    void follow_call(const Event& event, double now);
    // Denies the call that a tap of his lets him deny: "comms.call_denied", source he, subject the caller. False when
    // there is none.
    bool deny(Handle player, double now);
    // Whether anybody of the squad can still send.
    bool radio_works(SquadId squad, double now) const;
    void allow(Handle player, std::string_view kind, bool allowed);

    // Empty when it may start, else why not.
    std::string refusal(const TapRequest& request, const TapSight& sight) const;
    std::string start(const TapRequest& request, const TapSight& sight, double now, Random& random);
    // How much longer than a press the use button is held to start it against this resistance.
    static double hold_seconds(const TapKind& kind, double resistance);
    // A jam that ends by itself is made shorter by a resistance. Every other tap takes longer to start, or fails.
    static bool shortened(const TapKind& kind);
    bool stop(Handle player, SquadId squad, std::string_view reason, double now);
    // `sight` is asked for each running tap.
    template <class Sight> void update(double now, Sight&& sight)
    {
        // A copy: ending a tap changes the list.
        const std::vector<Running> all = running_;
        for (const Running& tap : all)
            step(tap, sight(tap.view), now);
        while (settings_.body_seconds > 0 && !fallen_.empty() &&
               now - fallen_.front().time > settings_.body_seconds)
            fallen_.erase(fallen_.begin());
    }
    // Two squads became 1: their taps and radios go along.
    void merged(SquadId from, SquadId into);
    void clear();

    // Works out who has no working radio now, from the taps and from silence(). `members` gives the living soldiers of
    // a squad. Returns whose radio changed: true, it works again.
    template <class Members> std::vector<std::pair<Handle, bool>> update_radios(double now, Members&& members)
    {
        by_tap_.clear();
        cuts_.erase(std::remove_if(cuts_.begin(), cuts_.end(), [now](const Cut& row) { return now >= row.ends; }),
                    cuts_.end());
        const std::vector<Cut> all = cuts(now);
        tell_jams(all, now);
        for (const Cut& row : all)
            if (row.carrier != kNoHandle)
                by_tap_.insert(row.carrier);
            else
                for (const Handle who : members(row.squad))
                    by_tap_.insert(who);
        std::unordered_set<Handle> cut = by_tap_;
        cut.insert(forced_.begin(), forced_.end());
        cut.insert(off_net_.begin(), off_net_.end());
        std::vector<std::pair<Handle, bool>> changed;
        for (const Handle who : cut)
            if (told_.count(who) == 0)
                changed.emplace_back(who, false);
        for (const Handle who : told_)
            if (cut.count(who) == 0)
                changed.emplace_back(who, true);
        told_ = std::move(cut);
        // The sets have no order of their own, and a replay needs 1.
        std::sort(changed.begin(), changed.end());
        return changed;
    }
    // Whether his radio is cut. A shout still reaches him.
    bool silent(Handle soldier) const;
    // Cuts his radio until it is given back, whatever the taps do.
    void silence(Handle soldier, bool on);
    bool silenced(Handle soldier) const;

    // Players who get the radio copy of a message of this kind, with whether their team shares it.
    struct Receiver
    {
        Handle player = kNoHandle;
        bool share_team = false;
        bool copy_in_earshot = true;
    };
    std::vector<Receiver> receivers(SquadId squad, std::string_view kind) const;
    bool tapped(SquadId squad) const;
    bool tapped_by(SquadId squad, Handle player) const;
    std::vector<TapView> views() const;
    // "tap.started", "tap.stopped" (text reason) and "tap.noticed", with source the player, subject the carrier.
    // "comms.jammed" (source who jams it, number seconds, 0: until he stops) and "comms.restored" of a squad.
    std::vector<Event> take_events();

  private:
    struct Running
    {
        TapView view;
        double notice_at = -1; // below 0: never
    };
    struct Cut
    {
        Handle carrier = kNoHandle; // none: the whole squad
        SquadId squad = kNoSquad;
        double ends = 0;
        Handle by = kNoHandle;
        bool jams = false; // the squad did not choose it
    };
    struct Call
    {
        Handle caller = kNoHandle;
        double id = 0;
        double ends = 0; // 0: unknown
    };
    // The cuts of running taps and those that last by themselves.
    std::vector<Cut> cuts(double now) const;
    void tell_jams(const std::vector<Cut>& all, double now);
    static Cut cut_of(const TapKind& kind, const TapView& tap, double ends);
    void step(const Running& tap, const TapSight& sight, double now);
    void report(const char* kind, const TapView& tap, std::string_view reason, double now);

    TapSettings settings_;
    std::vector<Running> running_;
    std::unordered_map<Handle, SquadId> carriers_;
    std::vector<FallenRadio> fallen_;
    std::unordered_map<Handle, std::unordered_set<std::string>> allowed_;
    std::vector<Event> events_;
    std::vector<Cut> cuts_;              // of taps that were found out, and of jam()
    std::set<SquadId> jams_told_;
    std::map<SquadId, Call> calls_; // for backup, that run now
    std::unordered_set<Handle> off_net_;
    std::unordered_set<Handle> forced_;  // by silence()
    std::unordered_set<Handle> by_tap_;  // by a tap, as of the last update
    std::unordered_set<Handle> told_;    // whom update_radios() reported as cut
};
} // namespace npci
