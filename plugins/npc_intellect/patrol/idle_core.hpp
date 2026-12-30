// What a soldier does while he suspects nothing and nobody wants anything of him: he sits down, works at a desk, plays
// with his knife. Every such habit is a row of idle.json. It ends at the first suspicion. Engine-free.
#pragma once

#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "../actuation/actuation_api.hpp"
#include "../comms/facts.hpp"
#include "../kernel/kernel.hpp"

namespace npci
{
// 1 part of a habit. The first clip his model has is played, or 1 of those at random while he stays.
struct IdlePhase
{
    std::vector<std::string> clips;
    std::string use;    // asked of the repertoire when his model has none of them. Empty: nothing is
    double until = 0;   // seconds after which the clip is over for him, 0: at its end
    NumberPair seconds; // how long clips follow each other. 0: 1 clip

    bool given() const
    {
        return !clips.empty() || !use.empty();
    }
};

// A walk round the place where he belongs. From each point to the next, and `stay` of the row at each of them.
struct IdleRound
{
    NumberPair points; // how many places he walks to. 0: the row has no walk
    NumberPair radius; // units from the place where he belongs
};

enum class IdleArms
{
    any,
    yes, // only with a weapon
    no   // only without one
};

struct IdleRow
{
    std::string id;
    double weight = 1; // against the other rows he could take
    double chance = 1; // to do anything when it is his turn
    double still = 0;  // seconds he stood around before
    double alone = 0;  // no mate within this distance
    double with = 0;   // above 0: a mate who is free too within this distance takes part
    NumberPair pause;  // seconds after it before he thinks of anything again
    std::string place; // row of world.json "clip_places". Empty: where he stands
    double within = 0; // how far he goes for it
    double visit = 0;  // above 0: he walks to a free mate this far away, and `with` is where he stops
    IdleRound round;
    IdleArms arms = IdleArms::any;
    IdlePhase enter, stay, leave, alarm;
};

struct IdleSettings
{
    bool enabled = true;
    double look = 0.25;     // seconds between 2 looks at everybody
    double alarm_retry = 1; // how long he tries to jump up when he is alarmed
    double arrive = 16;     // units from the place that count as there
    double home = 0;        // farther than this from where he belongs he walks back when he is done. 0: he stays
    std::vector<std::string> routines; // plans of npc-tactics.json that leave him free to pass the time
    std::vector<IdleRow> rows;
};

// False: the file is unusable. A row that is wrong is left out and named in `problems`.
bool read_idle_settings(std::string_view text, IdleSettings& out, Problems& problems);

// 1 soldier at a look.
struct IdleMan
{
    Handle who = kNoHandle;
    Vec3 at;
    bool calm = false;     // neither he nor his squad suspects anything
    bool free = false;     // alive, on his feet, and nothing else has his body
    bool moving = false;
    bool scripted = false; // a clip has his body
    bool ordered = false;  // his squad wants him somewhere
    bool wanted = false;   // a guard post or patrol path of the map waits for him: he ends what he does
    bool armed = true;
    bool pastimes = true; // a machine has none: it stands where it belongs
};

struct IdlePlace
{
    Vec3 at;
    double yaw = 0;
};

class IdleWorld
{
  public:
    // Seconds of a clip of his model, 0 without it.
    virtual double clip_seconds(Handle who, const std::string& clip) const = 0;
    virtual bool play(Handle who, const std::string& clip, const double* yaw) = 0;
    virtual bool knows_use(const std::string& use) const = 0;
    // A clip of the repertoire for the use, for him and perhaps a mate. `seconds` receives its length.
    virtual bool play_use(Handle who, Handle mate, const std::string& use, double& seconds) = 0;
    virtual void clear(Handle who) = 0;
    virtual bool find_place(const IdleMan& man, const std::string& kind, double within,
                            const std::vector<Vec3>& taken, IdlePlace& out) = 0;
    // A point he can walk to, that far from `home` in this direction or nearer.
    virtual bool find_round(const IdleMan& man, const Vec3& home, double radius, double degrees, Vec3& out) = 0;
    virtual bool go(Handle who, const Vec3& to, double arrive) = 0;
    virtual LegState leg(Handle who) const = 0;

  protected:
    ~IdleWorld() = default;
};

class IdleLife
{
  public:
    enum class Phase
    {
        none,
        going,
        enter,
        stay,
        leave,
        alarm,
        back // to where he belongs
    };

    explicit IdleLife(Kernel& kernel) : kernel_(kernel)
    {
    }
    void configure(IdleSettings settings);
    const IdleSettings& settings() const
    {
        return settings_;
    }
    void clear()
    {
        lives_.clear();
    }
    void gone(Handle who)
    {
        lives_.erase(who);
    }
    // Whoever is not in the list is forgotten.
    void tick(IdleWorld& world, const std::vector<IdleMan>& men, double now);
    Phase phase(Handle who) const;
    // The id of the row he follows, empty: none.
    std::string doing(Handle who) const;
    // He walks for something of his own, so no order of a routine moves him.
    bool walks(Handle who) const;

  private:
    struct Life
    {
        Phase phase = Phase::none;
        std::size_t row = 0;
        Handle mate = kNoHandle; // who takes part, or whose part he takes
        bool follows = false;    // the mate leads
        IdlePlace place;
        bool has_place = false;
        double still_since = -1;
        double next = 0;      // of the next thought, or the end of the clip
        double stay_until = 0;
        double alarm_until = 0;
        bool seen_scripted = false;
        Vec3 home; // where he stood the first time he was calm
        bool has_home = false;
        int points = 0;     // of the round that are left
        double bearing = 0; // of the next one, degrees
        double turn = 0;    // to the one after it
        double radius = 0;
    };

    const IdleRow& row_of(const Life& life) const
    {
        return settings_.rows[life.row];
    }
    void consider(IdleWorld& world, const std::vector<IdleMan>& men, const IdleMan& man, Life& life, double now);
    bool begin(IdleWorld& world, const std::vector<IdleMan>& men, const IdleMan& man, Life& life, double now);
    bool able(const IdleWorld& world, Handle who, const IdlePhase& phase) const;
    bool perform(IdleWorld& world, const IdleMan& man, Life& life, const IdlePhase& phase, double now);
    Handle free_mate(const std::vector<IdleMan>& men, const IdleMan& man, double within, Handle rather) const;
    void bind(Handle mate, const Life& life, Handle who);
    bool next_point(IdleWorld& world, const IdleMan& man, Life& life);
    bool goes_home(IdleWorld& world, const IdleMan& man, Life& life);
    void wind_up(IdleWorld& world, const IdleMan& man, Life& life, double now);
    void follow_on(IdleWorld& world, const IdleMan& man, Life& life, double now);
    void alarmed(IdleWorld& world, const IdleMan& man, Life& life, double now);
    void finish(Handle who, Life& life, double now);

    Kernel& kernel_;
    IdleSettings settings_;
    std::map<Handle, Life> lives_; // in 1 order, a replay needs it
};
} // namespace npci
