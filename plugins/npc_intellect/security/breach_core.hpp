#pragma once

// A squad whose way leads through a shut door goes in as a team: they stack up beside it, open it by force on a
// countdown, go in 1 after the other to both sides and turn through every corner of the room. Free of the engine.
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../../../foundation/ai_spatial/clearing.hpp"
#include "security_core.hpp"

namespace npci
{
// 1 way to get a door open.
struct BreachMethod
{
    std::string id;
    std::string needs;      // ability of outfit.json, empty: everybody
    double weight = 1;
    bool locked = true;     // it opens locked doors
    bool closed = true;     // and is used on doors that are only shut
    bool countdown = true;
    double seconds = 0;     // the work at the door before the countdown
    double stands = 0;      // units in front of the door he works from, 0: from his place in the stack
    bool back = false;      // he goes back to the stack before the countdown
    RepairClips clips;
    std::string wait_clip;  // during the countdown
    std::string strike_clip; // and what opens it, `strike_at` seconds into the clip
    double strike_at = 0;
    std::string script_row; // the whole row, for the scripts that do it
};

// Before they go in somebody throws what the purposes of ordnance.json allow, and all wait until it has gone off.
struct BreachGrenades
{
    bool enabled = false;
    double enemy = 0;     // how likely when an enemy is known to be in there
    double suspected = 0; // or when only what alerted them came from there
    double unknown = 0;   // or when nobody knows what is in there
    double depth = 0;     // units behind the doorway that count as in there
    int most = 0;
    std::vector<std::string> purposes; // 1 grenade each, in this order
    bool corners = false; // also into the corners nobody sees from outside, off a wall when it has to be
    double ask = 0;       // seconds somebody may take to find a throw to 1 place
    double stands = 0;    // units in front of the doorway for who finds none from the stack, 0: he stays there
    double after = 0;     // seconds from the detonation, and the end of its fire or gas, until they go in
    double longest = 0;   // a throw nothing is heard of any more is over after so long
};

// Who does what depends on how many they are: the row with the most men they can fill counts.
struct BreachTeam
{
    int men = 1;
    int rear = 0; // so many stay at the door and watch where they came from, the others go in
};

struct BreachSettings
{
    bool enabled = false;
    double think = 0;       // seconds between 2 looks of a squad for a door in its way
    double within = 0;      // units from the squad to what it is after
    double known = 0;       // seconds an enemy may be out of sight and still be a reason
    double gather = 0;      // units from which soldiers come to the door
    double locked = 0;      // how likely they breach a locked door, and one that is only shut
    double closed = 0;
    // A locked door is found out by trying it: 1 man goes there, tells the others, and they plan.
    bool tries = false;
    double try_stands = 0;  // units in front of the door
    double try_seconds = 0; // to get there
    std::string try_clip;
    double try_at = 0;      // seconds into the clip the door rattles
    Between answer;         // until he says that it is locked
    Between planning;       // and until the others are told where to stand
    std::string try_row;    // for the scripts
    double again = 0;       // seconds until the same door is thought of again
    int least = 1, most = 0; // soldiers it takes, and the most who go, 0: no limit
    double priority = 0;
    double reach = 0;       // units from his place that count as there
    double look = 0;        // units above the ground of a corner he looks at
    double stack_seconds = 0; // for all to get to the door
    Between ready;          // seconds the stack stands before the work begins
    int count = 0;          // steps of the countdown, and seconds of each
    double count_seconds = 0;
    double opens_in = 0;    // seconds the door may take to be open
    double entry_delay = 0; // seconds after it opened until the first goes in
    double entry_gap = 0;   // and between 2 of them
    double entry_seconds = 0; // for 1 to get to his place inside
    bool breacher_last = true;
    std::string moves;      // kinds of orders in member.json's sense: on the way in, and to stay at a place
    std::string holds;
    Between dwell;          // seconds he looks into 1 corner or direction
    double cone = 0;        // degrees round his gun in which he sees into a corner
    double turn = 0;        // degrees between 2 directions of his sector
    double corner_seconds = 0; // for a pair to look into a corner nobody could see
    double corner_reach = 0;   // units from which it is done
    double hold_seconds = 0;   // they stay so long after the room is clear
    double open = 0;       // how likely they go through a doorway without a shut door as a team
    BreachGrenades grenades;
    std::string ready_clip, go_clip; // the hand signals of whoever leads
    std::vector<BreachTeam> teams; // fewest men first
    std::vector<BreachMethod> methods;
};

// False: the file is unusable, the reasons are in `problems`.
bool read_breach_settings(std::string_view text, BreachSettings& out, Problems& problems);

class BreachWorld
{
  public:
    virtual ~BreachWorld() = default;
    // The door closes the way through `at`.
    virtual bool shut(Handle door, const Vec3& at, const Vec3& inward) = 0;
    virtual bool locked(Handle door) = 0;
    virtual spatial::ClearingPlan plan(const Vec3& from, const Vec3& through, std::size_t people) = 0;
    virtual bool can(Handle who, const std::string& ability) const = 0;
    virtual bool in_view(Handle who, const Vec3& at, double cone) = 0;
    virtual bool send(Handle who, const std::string& kind, const Vec3& at, double seconds, double priority) = 0;
    virtual bool stay(Handle who, const std::string& kind, double seconds, double priority) = 0; // where he is
    virtual void stop_going(Handle who) = 0;
    virtual void own(Handle who, double until) = 0; // 0 lets him go
    virtual void look(Handle who, const Vec3& at, double seconds, bool turn) = 0;
    virtual double clip_seconds(Handle who, const std::string& clip) const = 0;
    virtual bool play(Handle who, const std::string& clip, const Vec3& facing) = 0;
    virtual void clear_clip(Handle who) = 0;
    // He rattles at it.
    virtual void try_door(Handle who, Handle door, const std::string& row) = 0;
    // The charge is on the door, or whatever the row says. Then it goes off.
    virtual void prepare(Handle who, Handle door, const std::string& row, double seconds, const Vec3& inward) = 0;
    virtual void open(Handle who, Handle door, const std::string& row, const Vec3& at, const Vec3& inward) = 0;
    // Whether he can throw something for that purpose there now. Asked again and again: the answer takes some ticks.
    virtual bool can_throw(Handle who, const std::string& purpose, const Vec3& at) = 0;
    // Whether he has something left for it and may throw now, wherever to.
    virtual bool may_throw(Handle who, const std::string& purpose) = 0;
    virtual bool throwing(Handle who) = 0; // it is still in his hand
    virtual bool throw_in(Handle who, const std::string& purpose, const Vec3& at) = 0;
    // What is said about it: an occasion of security.json.
    virtual void say(Handle who, const std::string& occasion, const Vec3& at) = 0;
};

class BreachCore
{
  public:
    enum class Phase
    {
        probe,   // 1 man goes to the door
        rattle,  // and tries it
        planning, // it is locked
        gather,  // all to the door
        ready,   // all are there
        approach, // the breacher goes in front of it
        work,    // and is at it
        back,    // to the stack again
        count,
        strike,
        opens,
        grenades, // they go in first
        enter,
        corners, // what nobody could see from his place
        hold
    };

    explicit BreachCore(Kernel& kernel) : kernel_(kernel)
    {
    }
    void configure(BreachSettings settings);
    const BreachSettings& settings() const
    {
        return settings_;
    }
    void clear(BreachWorld& world);
    void tick(BreachWorld& world, const std::vector<SecuritySquad>& squads, double now);
    // The soldier's squad breaches that door now, whatever the chances say. Done with the next tick.
    void order(Handle soldier, Handle door, const Vec3& at);
    std::size_t count() const
    {
        return jobs_.size();
    }
    // What he threw went off and its effect lasts so long, or it never left his hand.
    void burst(Handle who, double seconds, double now);
    void held_back(Handle who);
    bool phase_of(SquadId squad, Phase& out) const;
    static const char* name(Phase phase);

  private:
    struct Look
    {
        Vec3 at;
        bool corner = false;
    };
    struct Man
    {
        Handle who = kNoHandle;
        Vec3 at;
        Vec3 spot;               // in the stack
        Vec3 goal;               // where he stands now or goes
        bool called = false;     // he takes part already
        bool there = false;
        bool rear = false;
        bool goes = false;       // there is a place for him inside
        bool inside = false;     // he was told to go in
        double due = 0;          // when he goes in, and then until when he may take
        std::vector<Look> looks; // left to do, the next one first
        double look_until = 0;
    };
    struct Corner
    {
        Vec3 at;
        bool seen = false;
        Handle checker = kNoHandle, cover = kNoHandle;
        double until = 0;
    };
    struct Thrown
    {
        Handle who = kNoHandle;
        double lost = 0; // when nobody waits for it any more
    };
    using Key = std::pair<Handle, std::uint64_t>; // the door, or the doorway without one
    struct Job
    {
        Key key{};
        Handle door = kNoHandle;
        Vec3 at;     // the middle of the doorway
        Vec3 inward;
        spatial::ClearingPlan plan;
        Phase phase = Phase::gather;
        double until = 0;
        std::size_t method = 0;
        std::vector<std::size_t> tried;
        Handle breacher = kNoHandle;
        double loop_at = 0;
        bool rattled = false;
        bool ended = false;      // the last clip of the work has begun
        int left = 0; // of the countdown
        std::vector<Man> men; // in the order they go in
        std::vector<Corner> corners;
        bool open = false;       // nothing closes the doorway
        std::vector<Thrown> thrown;
        std::vector<std::string> purposes; // left to throw for
        std::vector<Vec3> targets; // where they are to land, the first one next
        Vec3 target;               // the one that matters most
        Handle stepped = kNoHandle; // in front of the doorway to throw
        double clear_at = 0;     // when the last effect is over
    };
    struct Wanted
    {
        Handle soldier = kNoHandle, door = kNoHandle;
        Vec3 at;
        double until = 0; // unset: he has not been looked for
    };

    void think(BreachWorld& world, const SecuritySquad& squad, double now);
    bool start(BreachWorld& world, const SecuritySquad& squad, spatial::ClearingPlan plan, double now);
    // False when nobody left can do anything about the door.
    bool choose(BreachWorld& world, Job& job, bool locked);
    bool find_out(BreachWorld& world, Job& job, double now);
    // False: it is over.
    bool step(BreachWorld& world, const SecuritySquad& squad, Job& job, double now);
    void stand(BreachWorld& world, Job& job, double now);
    // To a place, on his own feet.
    bool move(BreachWorld& world, Man& man, const Vec3& goal, double seconds);
    bool call(BreachWorld& world, Job& job, double now); // all to the stack
    Man* man_in(Job& job, Handle who);
    Vec3 in_front(const Job& job, double units) const;
    void loop(BreachWorld& world, Job& job, const std::string& clip, double now);
    std::size_t rear_of(std::size_t men) const;
    // Somebody fell inside: a man from the door takes his place, or his mates share what he still had to look at.
    void replace(Job& job, const Man& fallen, double now);
    // The way is open: grenades when it is dangerous in there, else they go.
    void go(BreachWorld& world, const SecuritySquad& squad, Job& job, double now);
    bool in_there(const Job& job, const Vec3& at) const;
    void throw_grenades(BreachWorld& world, Job& job, bool fight, double now);
    void begin_entry(BreachWorld& world, Job& job, double now);
    void enter(BreachWorld& world, Job& job, bool fight, double now);
    void sweep(BreachWorld& world, Job& job, Man& man, double now);
    bool check_corners(BreachWorld& world, Job& job, double now);
    void stay(BreachWorld& world, const Man& man); // as long as the whole thing can take
    void release(BreachWorld& world, Man& man);
    void finish(BreachWorld& world, Job& job, const char* kind, const char* why, double now);
    void signal(BreachWorld& world, const Job& job, const std::string& clip, const char* occasion);
    void tell(const char* kind, const Job& job, Handle who, double now, const char* why = nullptr, int number = -1);
    Vec3 eyes_on(const Vec3& corner) const;

    Kernel& kernel_;
    BreachSettings settings_;
    std::map<SquadId, Job> jobs_;
    std::map<SquadId, double> next_;   // when it looks for a door again
    std::map<Key, double> rested_;     // doors nobody thinks of before
    std::vector<Wanted> wanted_;
};
} // namespace npci
