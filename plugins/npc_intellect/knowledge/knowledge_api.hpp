// Service "knowledge": what soldiers and squads know about their opponents, how alert they are and how far a
// search got. Everything here was seen, heard, felt or told. Nothing is looked up from the game, so an answer can
// be wrong, and its error radius says by how much.
// Engine-free. Entries are added, never renamed.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../kernel/types.hpp"

namespace npci
{
struct WeaponFacts; // actuation/actuation_api.hpp

enum class KnownBy
{
    seen,
    heard,
    hurt,    // it damaged or touched the soldier
    told,    // somebody said so
    inferred, // concluded, or given by an engine rule
    script    // a script said so. Never passed off as something that was perceived
};

// 1 opponent as 1 soldier or 1 squad knows it, at the time of the question.
struct Contact
{
    Handle who = kNoHandle;
    Vec3 position;          // where it was perceived last, never where it is
    Vec3 velocity;          // from perceived positions only
    float error_radius = 0; // grows while nobody perceives it
    double confidence = 0;  // 0 to 1, fades while nobody perceives it
    double first = 0;       // game time of the first perception
    double perceived = 0;   // game time of the last perception
    double last_seen = -1;  // game time somebody saw it, below 0 when nobody did
    KnownBy by = KnownBy::inferred;
    Handle told_by = kNoHandle;
    int hops = 0;           // how often it was passed on by word
    bool visible = false;   // seen by this holder right now
    bool disputed = false;  // 2 reports place it too far apart to both be right; each is a contact of its own
    double threat = 0;      // 0 to 1, from traits that were seen
    std::string threat_class; // a row of knowledge.json, empty until its traits were seen
};

// A fact that is not a position: a compromised cover, a dangerous route, the state of a squadmate.
struct Fact
{
    std::string kind; // a row of facts in knowledge.json
    std::uint64_t subject = 0;
    Vec3 position;
    double value = 0;
    double confidence = 0;
    double time = 0;
    Handle told_by = kNoHandle;
    KnownBy by = KnownBy::told;
};

enum class AlertLevel
{
    relaxed,
    suspicious,
    combat
};

struct AlertState
{
    AlertLevel level = AlertLevel::relaxed;
    double suspicion = 0; // 0 to 1
    double since = 0;     // game time the level was entered
    Vec3 cause;           // where the strongest stimulus came from
    bool has_cause = false;
    double search = 1;    // how much longer than usual he looks around for it
    int disturbances = 0; // earlier ones he remembers, wherever they were
};

// A place an opponent could be in. The world module or the squad module supplies them.
struct SearchPlace
{
    std::uint32_t id = 0;
    Vec3 position;
    std::uint32_t sector = 0;
    double hiding = 1;                      // how well it hides somebody, 0 to 1
    std::uint32_t spots = 1;                // parts that each have to be seen before the place counts as clear
    std::vector<std::uint32_t> neighbours;  // ids a person can move to from here
};

struct BeliefPlace
{
    std::uint32_t id = 0;
    Vec3 position;
    double weight = 0; // all weights of a belief sum to 1
    bool cleared = false;
};

// Where an opponent may be now. While it is not lost there is 1 place: where it was perceived.
struct Belief
{
    Handle who = kNoHandle;
    std::vector<BeliefPlace> places;
    Vec3 centre;
    float radius = 0;       // around `centre`, holds the core share of the weight
    double uncertainty = 1; // share of the places needed for the core share of the weight
    bool lost = false;      // nobody of the squad perceives it now
    double since = 0;       // game time it was lost, or perceived last while it is not
};

enum class SearchPhase
{
    none,
    running,
    found,
    given_up,
    cleared // every place was seen and nobody was there
};

struct SearchSector
{
    std::uint32_t id = 0;
    std::uint32_t spots = 0;
    std::uint32_t seen = 0;
    bool clear = false; // only when every spot of every place in it was seen
    double reported = -1; // game time it was called out, below 0 when nobody did
};

struct SearchState
{
    SearchPhase phase = SearchPhase::none;
    Handle target = kNoHandle;
    double started = 0;
    double last_evidence = 0;
    double uncertainty = 1;
    std::vector<SearchSector> sectors;
};

// What a pair of searchers should look at next. `cover` is kNoHandle for a soldier without a partner.
struct SearchTask
{
    std::uint32_t place = 0;
    Vec3 position;
    Handle check = kNoHandle;
    Handle cover = kNoHandle;
};

// What a soldier could tell about an opponent's means from what was perceived. Never the real numbers.
struct ResourceEstimate
{
    double reloading = 0;     // 0 to 1, how likely it is reloading now
    double magazine = 1;      // 0 to 1, guessed from the shots that were counted
    double hurt = 0;          // 0 to 1, damage that was seen to land, fading as it can recover
    double ability_ready = 1; // 0 to 1, for the ability it was seen to use last
    bool ability_seen = false; // false: nobody saw it use one, `ability_ready` is then only an assumption
    double confidence = 0;
    double reload_left = 0;    // seconds
    double healing = 0;        // 0 to 1, how likely it is healing now
    double heal_left = 0;      // seconds
    double shield = 1;         // share of it that was left when it was seen last
    bool shield_known = false; // false: nobody saw it for a while, `shield` is then only an assumption
    double shield_broken = 0;  // 1 when it was seen to break, falling to 0 while it can come back
};

// The weapon somebody saw in an opponent's hands or knew by its sound.
struct SeenWeapon
{
    std::string name;         // as the game calls it
    std::string weapon_class; // empty when the game's data gives none
    int magazine = 0;         // 0 when unknown
    double reload_time = 0;   // seconds, 0 when unknown
    double seen_at = 0;
    double confidence = 1;    // fades, as it can change hands unseen
};

// How much an opponent knows about a soldier, judged by what the soldier sees of the opponent.
struct Awareness
{
    double level = 0;       // 0 unaware, 1 certain
    bool aimed_at = false;  // it is aiming at the soldier now
    bool pre_aimed = false; // it aimed at the soldier's place before it could see it
    bool unaware = true;    // too little to know of him, see awareness.unaware_below
    double pre_aimed_since = 0; // game time, while pre_aimed
};

struct WatchedSoldier
{
    Handle soldier = kNoHandle;
    Awareness state;
};

// What a player may do next: push, hold, retreat, flank, peek, heal, reload or ability.
struct Prediction
{
    std::string what;
    double chance = 0;     // all chances sum to 1
    double confidence = 0; // 0 to 1, more moves seen is more
};

// A habit seen often enough to count on.
struct Habit
{
    std::string what;
    double share = 0;      // how often it was this and not another choice of the same kind
    double confidence = 0; // 0 to 1, more evidence is more
};

// What makes an opponent easy to hurt for a while, as a squad believes it.
struct Vulnerability
{
    std::string kind;      // a row of vulnerabilities in knowledge.json
    double strength = 0;   // 0 to 1
    double since = 0;      // game time the squad learned of it
    double until = 0;      // game time it probably ends
    double confidence = 0; // 0 to 1
};

// 1 thing a player was perceived to do. Feeds the remarks of the comms module and the habits.
struct Observation
{
    Handle observer = kNoHandle;
    SquadId squad = kNoSquad;
    Handle player = kNoHandle;
    double time = 0;
    KnownBy by = KnownBy::seen;
    std::string what;          // a row of observations in knowledge.json
    double amount = 0;
    Handle victim = kNoHandle;
    std::string weapon_class;  // empty when it could not be told
    Vec3 position;
    float error_radius = 0;
    double confidence = 1;
};

class Knowledge
{
  public:
    // Opponents known to a soldier or a squad, the best known first. Empty when nothing is known.
    virtual std::vector<Threat> threats_of_member(Handle member) const = 0;
    virtual std::vector<Threat> threats_of_squad(SquadId squad) const = 0;
    virtual std::vector<Contact> contacts_of_member(Handle member) const = 0;
    virtual std::vector<Contact> contacts_of_squad(SquadId squad) const = 0;
    // False when the holder knows nothing of `who`.
    virtual bool contact_of_member(Handle member, Handle who, Contact& out) const = 0;
    virtual bool contact_of_squad(SquadId squad, Handle who, Contact& out) const = 0;
    virtual std::vector<Fact> facts_of_squad(SquadId squad, std::string_view kind) const = 0;

    virtual AlertState alert_of_member(Handle member) const = 0;
    virtual AlertState alert_of_squad(SquadId squad) const = 0;

    // Where the squad thinks `who` may be. False when it knows nothing of it.
    virtual bool belief(SquadId squad, Handle who, Belief& out) const = 0;
    virtual ResourceEstimate resources(SquadId squad, Handle who) const = 0;
    virtual Awareness awareness(Handle opponent, Handle soldier) const = 0;
    // What the soldiers of the squad who are alive learned of a player: the word of the 1 who noticed most.
    virtual std::vector<Habit> habits(SquadId squad, Handle player) const = 0;

    // The soldiers by how aware the opponent is of them, the least first.
    virtual std::vector<WatchedSoldier> watched(Handle opponent, const std::vector<Handle>& soldiers) const = 0;
    // The widest arc around the opponent's known place without a soldier it is aware of, in degrees: the middle of the
    // arc and half its width. False when it is aware of nobody or nobody knows its place.
    virtual bool blind_arc(Handle opponent, const std::vector<Handle>& soldiers, float& yaw, float& half) const = 0;
    // The place out of the soldier's sight where a lost opponent is most likely, seen from him. `share` is the weight
    // of the belief there. False when the squad knows nothing of it or nothing is out of his sight.
    virtual bool reveal_point(SquadId squad, Handle who, Handle soldier, Vec3& out, double& share) const = 0;
    // The circle of this radius that holds the most of the belief.
    virtual bool best_area(SquadId squad, Handle who, float radius, Vec3& centre, double& share) const = 0;
    virtual bool seen_weapon(SquadId squad, Handle who, SeenWeapon& out) const = 0;
    // The data of that weapon: its damage over distance, range and spread. `confidence` is that of seen_weapon. False
    // when the squad does not know the weapon or no data of it is loaded. Only on the game's thread.
    virtual bool seen_curve(SquadId, Handle, WeaponFacts&, double& /*confidence*/) const
    {
        return false;
    }
    // What that weapon does to somebody in the open: distance and expected damage per second, misses and rests
    // counted, the nearest first and the end of its range last. False as for seen_curve.
    virtual bool weapon_curve(SquadId, Handle, std::vector<std::pair<double, double>>&) const
    {
        return false;
    }
    // The likeliest first, empty while nobody of the squad who is alive saw the player do anything.
    virtual std::vector<Prediction> predictions(SquadId squad, Handle player) const = 0;
    // Factor for the score of a plan against the player the squad fights, from how that plan did before. Draws anew at
    // every call, so ask once per choice.
    virtual double tactic_weight(SquadId squad, std::string_view plan) = 0;
    // -1 ease off to 1 press harder, 0 while the band is off or kept.
    virtual double challenge(SquadId squad) const = 0;
    // Records at or after `since`, oldest first.
    virtual std::vector<Observation> observations(SquadId squad, double since) const = 0;

    // Whether a blast or a stun still troubles the soldier, until when (game time) and how much now, 0 to 1.
    virtual bool disoriented(Handle, double& /*until*/, double& /*strength*/) const
    {
        return false;
    }
    // What the squad perceived that makes the opponent easy to hurt now, the strongest first.
    virtual std::vector<Vulnerability> vulnerabilities(Handle /*opponent*/, SquadId) const
    {
        return {};
    }
    // The strongest of them times how sure the squad is of it, 0 for none.
    virtual double vulnerable(Handle /*opponent*/, SquadId) const
    {
        return 0;
    }

    // Who belongs together and who leads. Replaces what was known of the squad's membership. A soldier that joins
    // brings what it knows by word, which takes time. An empty list ends the squad.
    virtual void set_squad(SquadId squad, Handle leader, const std::vector<Handle>& members) = 0;
    // A soldier without comms keeps what it knows to itself and hears nothing.
    virtual void set_comms(Handle member, bool works) = 0;
    // Something a module worked out from what soldiers perceived.
    virtual void note_fact(SquadId squad, const Fact& fact) = 0;
    virtual void note_observation(const Observation& observation) = 0;
    // A thing that makes a soldier wary: a row of stimuli in alert.json. `strength` scales it, 1 as written.
    virtual void note_stimulus(Handle member, std::string_view stimulus, const Vec3& where, double strength) = 0;

    // Starts a search for an opponent the squad knows, from where it was perceived last. False when the squad
    // never perceived it or there is no place to look at.
    virtual bool begin_search(SquadId squad, Handle target, const std::vector<SearchPlace>& places) = 0;
    virtual SearchState search(SquadId squad) const = 0;
    // 1 task per pair of `members`, no place twice. Reserves the places until they were seen or released.
    virtual std::vector<SearchTask> search_tasks(SquadId squad, const std::vector<Handle>& members) = 0;
    // A soldier looked at 1 part of a place and nobody was there. `see_chance` is how likely it would have seen
    // somebody, 1 for a clear look.
    virtual void spot_seen(SquadId squad, std::uint32_t place, std::uint32_t spot, Handle by, double see_chance) = 0;
    virtual void release_search(SquadId squad, Handle member) = 0;
    virtual void end_search(SquadId squad) = 0;

  protected:
    ~Knowledge() = default;
};
} // namespace npci
