// The guard posts and patrol paths somebody placed in the map: who gets them, and how he stands and walks there while
// nobody suspects anything. At the first suspicion he drops it, and he goes back to it when all is calm again.
// Engine-free.
#pragma once

#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "../actuation/actuation_api.hpp"
#include "../comms/facts.hpp"

namespace npci
{
// Which entities of the map are read. Classes of the editor are entities of an engine class with the key editorclass.
struct DutyClasses
{
    std::vector<std::string> classes;  // the class or editor class they were placed as
    std::vector<std::string> found_as; // the engine classes the script looks through for them
};

struct DutySettings
{
    bool enabled = true;
    double look = 0.25;     // seconds between 2 looks at everybody
    double read_again = 0;  // seconds between 2 readings of the map, 0: once in a level and when a script asks
    double still = 3;       // seconds a soldier stood around before he takes something that is open to anyone
    double arrive = 24;     // units from a place that count as there
    double home = 64;       // farther than this from his post he walks back
    double turn = 20;       // degrees off the direction of the post that count as facing it
    double turn_wait = 3;   // seconds after which he takes his stance even so
    double gap = 72;        // units between 2 men who walk a path together
    double wait = 8;        // seconds the first one waits at a point for the others
    double retry = 15;      // seconds after which a place nobody could get to is tried again
    DutyClasses posts, points;
    std::string name_key, next_key, owner_key; // of the entities
    std::vector<std::string> soldier_names;    // keys of a soldier an owner is compared with
    std::vector<std::string> squad_names;      // the same for a whole squad
    std::vector<std::string> engine_ways;      // keys that make the engine itself walk him along a path
};

// False: the file is unusable. What is wrong is named in `problems`.
bool read_duty_settings(std::string_view text, DutySettings& out, Problems& problems);

// 1 placed entity.
struct DutyNode
{
    std::string name, next, owner;
    Vec3 at;
    double yaw = 0;

    bool operator==(const DutyNode& other) const;
};

struct DutyPost
{
    Vec3 at;
    double yaw = 0;
    std::string owner; // name of a soldier or of a squad, empty: anyone
};

struct DutyWay
{
    std::vector<Vec3> points;
    int loop = -1; // the point after the last one, -1: he turns round there
    std::string owner;
    std::vector<std::string> names; // of its points
};

// Follows the links of the points. A point nobody links to begins a path; what is left are rings.
std::vector<DutyWay> ways_of(const std::vector<DutyNode>& points);

// 1 soldier at a look.
struct DutyMan
{
    Handle who = kNoHandle;
    std::uint32_t squad = 0;
    Vec3 at;
    double yaw = 0;
    bool calm = false;     // neither he nor his squad suspects anything
    bool free = false;     // on his feet, and nothing else has his body
    bool moving = false;
    bool scripted = false; // a clip has his body
    bool armed = true;
    std::vector<std::string> names, squads, engine_ways; // values of the keys of the settings
};

class DutyWorld
{
  public:
    // Seconds of the way there, below 0 when there is none.
    virtual double travel(const DutyMan& man, const Vec3& to) = 0;
    virtual bool go(Handle who, const Vec3& to, double arrive) = 0;
    virtual void stop(Handle who) = 0;
    virtual LegState leg(Handle who) const = 0;
    virtual void face(Handle who, const Vec3& post, double yaw, double seconds) = 0;
    // The stance of a guard. Asked again and again while he stands there.
    virtual void guard(Handle who, bool on) = 0;

  protected:
    ~DutyWorld() = default;
};

class DutyCore
{
  public:
    void configure(DutySettings settings);
    const DutySettings& settings() const
    {
        return settings_;
    }
    // Everything of the level is forgotten.
    void clear();
    // What the map holds. Nothing happens when it is what is known already.
    void placed(DutyWorld& world, std::vector<DutyNode> posts, std::vector<DutyNode> points);
    // What a script adds. The number takes it away again.
    int add_post(DutyPost post);
    int add_way(DutyWay way);
    bool remove(DutyWorld& world, int id);

    void tick(DutyWorld& world, const std::vector<DutyMan>& men, double now);

    bool holds(Handle who) const
    {
        return held_.count(who) != 0;
    }
    // 0 when he has none.
    int duty_of(Handle who) const;
    std::vector<Handle> men_of(int id) const;
    std::size_t posts() const;
    std::size_t ways() const;

  private:
    // How closely a duty is meant for a man. The higher one takes him from the lower one.
    enum class Claim
    {
        none,
        anyone,
        squad,
        name
    };
    struct Walker
    {
        Handle who = kNoHandle;
        bool sent = false;    // on his way to the point
        bool there = false;   // at the point, or he cannot get there
        bool guards = false;  // posts: he has taken his stance
        double since = 0;     // when he got there
        double retry_at = 0;
    };
    struct Duty
    {
        int id = 0;
        bool scripted = false; // a script added it, reading the map again leaves it alone
        bool is_post = false;
        DutyPost post;
        DutyWay way;
        std::vector<Walker> men;
        double retry_at = 0;
        std::size_t next = 0;
        bool backwards = false;
        Vec3 from;            // where the piece of the path they walk begins
        std::size_t failed = 0; // points in a row nobody got to
        double rest_until = 0;
    };
    struct Hold
    {
        int duty = 0;
        Claim claim = Claim::none;
        bool post = false;
    };

    const std::string& owner_of(const Duty& duty) const
    {
        return duty.is_post ? duty.post.owner : duty.way.owner;
    }
    Duty* find(int id);
    Claim claim_of(const Duty& duty, const DutyMan& man, double now) const;
    void hand_out(DutyWorld& world, const std::vector<DutyMan>& men, double now);
    bool take(DutyWorld& world, Duty& duty, const std::vector<DutyMan>& men, double now);
    void give(DutyWorld& world, Duty& duty, const DutyMan& man, Claim claim);
    void release(DutyWorld& world, Handle who, bool here);
    void drop(DutyWorld& world, Duty& duty);
    void stand(DutyWorld& world, Duty& duty, const std::vector<DutyMan>& men, double now);
    void walk(DutyWorld& world, Duty& duty, const std::vector<DutyMan>& men, double now);
    static void advance(Duty& duty);
    static std::size_t nearest_point(const DutyWay& way, const Vec3& at);

    DutySettings settings_;
    std::vector<DutyNode> known_posts_, known_points_;
    std::vector<Duty> duties_;
    std::map<Handle, Hold> held_; // in 1 order, a replay needs it
    std::map<Handle, double> still_since_;
    int last_id_ = 0;
};
} // namespace npci
