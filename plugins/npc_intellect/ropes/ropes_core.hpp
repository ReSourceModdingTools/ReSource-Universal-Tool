#pragma once

// Soldiers who come down ropes from heights they cannot jump from, and shoot a zipline to places they cannot walk to.
// Nobody does so unless the settings or a script allow it. Free of the engine.
#include <deque>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "../security/security_core.hpp"

namespace npci
{
enum class RopeKind : std::uint8_t
{
    rappel, // down from an edge
    zipline // shot from where he stands
};

struct RopeWay
{
    bool everyone = false; // else only who has the ability, or whom a script allowed it
    std::string ability;
    Between size;        // the fall, or the length of the line
    double height = 0;   // of the rope above the ground where it is fixed
    double foot = 0;     // and at the other end
    double seconds = 0;  // to fix or to shoot it
    double at = 0;       // after so many of them it hangs
    double speed = 0;    // of the ride, for the comparison with the way on foot
    std::vector<std::string> clips;
    std::string model, end_model, sound, end_sound;
    // rappel: how he looks for an edge
    double search = 0, step = 0, spread = 0, over = 0, side = 0;
    int directions = 0;
    // zipline: how he looks for a landing
    std::vector<double> rings;
    int points = 0;
};

struct RopeSettings
{
    bool enabled = true;
    double look = 0;
    Between retry;           // seconds until he thinks of it again when there was no way
    Between again;           // and between 2 ropes of a squad
    double goal_least = 0;   // nearer than this he needs none
    double detour = 0;       // the way on foot takes this many times as long
    double saves = 0;        // and this many seconds more
    double lasts = 0;        // seconds a rope stays, 0: for good
    std::string breaks;      // effect when it goes
    double walk = 0;         // longest walk to the rope
    double priority = 0;
    double reach = 0, reach_up = 0;
    double ride_most = 0;    // seconds after which a ride counts as failed
    bool in_combat = false;
    int tries = 0;           // edges or landings looked at in 1 look
    int unfinished = 0;      // looks more in 1 search while the ways to and from a rope had no time to be found
    double body = 0;         // height above the ground at which the way of his body has to be free
    double follow_within = 0, follow_gap = 0; // mates who take the rope after him
    int follow_most = 0;
    RopeWay rappel, zipline;
};

bool read_rope_settings(std::string_view text_in, RopeSettings& out, Problems& problems);

struct RopeMan
{
    Handle who = kNoHandle;
    Vec3 at;
    std::string_view unable; // why he can use no rope for longer: downed, stood_down or led
    bool fit = false; // his body is free too, and he in his right mind: no clip, no jump, no line and no daze
    bool rappel = false, zipline = false; // has the ability, or a script said so
    bool has_goal = false;
    Vec3 goal;         // where he wants to be
};

struct RopeSquad
{
    SquadId id = kNoSquad;
    AlertLevel level = AlertLevel::relaxed;
    std::vector<RopeMan> men;
};

struct RopeOrder
{
    Handle who = kNoHandle;
    RopeKind kind = RopeKind::rappel;
    Vec3 on;   // where he stands
    Vec3 top;  // the rope, from its first end
    Vec3 foot; // to its other
    Vec3 off;  // where he lands
};

class RopeWorld
{
  public:
    virtual ~RopeWorld() = default;
    virtual bool ground(const Vec3& at, Vec3& out) = 0;                       // the next place to stand
    virtual bool free(const Vec3& from, const Vec3& to, Vec3* stop) = 0;      // nothing of the level in between
    virtual double walk(Handle who, const Vec3& from, const Vec3& to) = 0;    // seconds, below 0: no way
    virtual bool walk_open() const = 0; // the last walk() had no time to end, so its answer says nothing
    virtual double run_speed() const = 0;
    virtual bool go(Handle who, const Vec3& at, double seconds) = 0;
    virtual void stop_going(Handle who) = 0;
    virtual void own(Handle who, double until) = 0; // 0 lets him go
    virtual double clip_seconds(Handle who, const std::string& clip) const = 0;
    virtual bool play(Handle who, const std::string& clip, const Vec3& facing) = 0;
    virtual void clear_clip(Handle who) = 0;
    virtual bool can_make() = 0;
    virtual Handle make(const RopeOrder& rope, const RopeWay& way) = 0; // the line, or none
    virtual void unmake(Handle line) = 0;
    virtual bool there(Handle line) const = 0;
    virtual bool ride(Handle who, Handle line, RopeKind kind, const Vec3& on, const Vec3& off) = 0;
    virtual bool riding(Handle who) const = 0;
};

class RopesCore
{
  public:
    explicit RopesCore(Kernel& kernel) : kernel_(kernel)
    {
    }
    void configure(RopeSettings settings);
    void clear();
    void tick(RopeWorld& world, const std::vector<RopeSquad>& squads, double now);
    // He takes a rope to that place now if there is a way for one, whether he may otherwise or not, and also when it is
    // no shorter than the way on foot.
    void order(Handle who, const Vec3& goal);
    // What a script says about 1 soldier, above the settings.
    void allow(Handle who, RopeKind kind, bool on);
    bool allowed(const RopeMan& man, RopeKind kind) const;
    // Somebody told to use a rope has none yet. Its search is short work a look, so it goes on in every server tick.
    bool pressed() const;
    bool busy(Handle who) const;
    std::size_t count() const
    {
        return ropes_.size();
    }
    const RopeSettings& settings() const
    {
        return settings_;
    }

  private:
    struct Search;
    // Why there is no way for a rope. The later, the nearer it came to one.
    enum class Refusal : std::uint8_t
    {
        none,
        no_ground,
        near_by,
        no_edge,
        too_short,
        too_long,
        wall,
        no_room,
        too_deep,
        no_landing,
        no_way_to_rope,
        rope_too_far,
        no_way_on,
        unfinished
    };
    static const char* name_of(Refusal why);
    static void refuse(Search& job, Refusal why);
    struct Plan
    {
        RopeOrder rope;
        double seconds = -1; // of the whole way with it
    };
    struct Search
    {
        Handle who = kNoHandle;
        Vec3 from, goal;
        double on_foot = -1;
        bool ordered = false;
        bool rappel = false, zipline = false;
        std::size_t next = 0; // of the directions, then of the landings
        int asked = 0;        // looks spent again on one because its ways had no time to end
        Plan best;
        Refusal why = Refusal::none; // of the one that came nearest to a way
    };
    enum class Phase : std::uint8_t
    {
        walks,
        fixes,
        rides
    };
    struct Rider
    {
        Handle who = kNoHandle;
        Phase phase = Phase::walks;
        double until = 0, from = 0;
        bool sent = false;
    };
    struct Rope
    {
        SquadId squad = kNoSquad;
        RopeOrder at;
        Vec3 goal;
        bool ordered = false;
        Handle line = kNoHandle;
        double hangs = 0; // since when
        std::deque<Rider> riders;
    };

    const RopeWay& way_of(RopeKind kind) const
    {
        return kind == RopeKind::rappel ? settings_.rappel : settings_.zipline;
    }
    void think(RopeWorld& world, const RopeSquad& squad, double now);
    Refusal begin(RopeWorld& world, const RopeSquad& squad, const RopeMan& man, const Vec3& goal, bool ordered);
    void search(RopeWorld& world, const RopeSquad& squad, double now);
    // False: the ways to and from it had no time to end, so it says nothing yet.
    bool look_for_edge(RopeWorld& world, Search& job, double yaw) const;
    bool look_for_landing(RopeWorld& world, Search& job, const Vec3& at) const;
    double lift_of(RopeWorld& world, const RopeOrder& rope) const;
    bool take(RopeWorld& world, Search& job, const RopeOrder& rope) const;
    void start(RopeWorld& world, const RopeSquad& squad, const Search& job, double now);
    bool step(RopeWorld& world, Rope& rope, const RopeSquad* squad, double now); // false: it is over
    // Null: he goes on with it, else why he does not.
    const char* step_rider(RopeWorld& world, Rope& rope, Rider& rider, const RopeMan& man, AlertLevel level,
                           double now);
    void let_go(RopeWorld& world, const Rider& rider) const;
    void say(const char* kind, Handle who, Handle line, const Vec3& at, double now, std::string_view why = {});

    Kernel& kernel_;
    RopeSettings settings_;
    std::map<SquadId, Search> searches_;
    std::map<SquadId, double> next_rope_;
    std::map<Handle, double> next_try_;
    std::map<Handle, Vec3> orders_;
    std::map<Handle, std::map<RopeKind, bool>> allowed_;
    std::vector<Rope> ropes_;
};
} // namespace npci
