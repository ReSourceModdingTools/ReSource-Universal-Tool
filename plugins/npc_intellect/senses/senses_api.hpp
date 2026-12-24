// Service "senses": what a soldier perceives now, how long it takes to notice something, and which reports of the
// engine's own memory sharing are let through.
// Engine-free. Entries are added, never renamed.
#pragma once

#include <vector>

#include "../kernel/types.hpp"

namespace npci
{
enum class Sense
{
    sight,
    hearing,
    pain, // hurt or touched by it
    word, // the engine's own sharing of what a teammate knows
    given // the level's script or an engine rule said so
};

// 1 thing a soldier perceived.
struct Percept
{
    Handle observer = kNoHandle;
    Handle target = kNoHandle;
    Sense sense = Sense::sight;
    Vec3 position;          // as the soldier perceived it, already off by the error of the sense
    float error_radius = 0;
    double time = 0;
    Handle speaker = kNoHandle; // for Sense::word
    Vec3 heard_from;            // for Sense::hearing: the opening the sound came in by
    bool has_heard_from = false; // false when it came straight or nobody could say
};

// What the world module knows about the line between 2 people. Every share is 0 to 1.
struct LookConditions
{
    double exposed = 1; // share of the target's body that can be seen
    double light = 1;   // 0 dark, 1 bright
};

// What can be observed about an ability or a hazard. Never which ability it is.
struct ZoneTraits
{
    Vec3 position;
    float radius = 0;
    bool harms = false;         // staying in it hurts
    bool blocks_sight = false;  // smoke, a wall
    bool conceals_user = false; // its user is hard to see
    bool displaces = false;     // its user is somewhere else afterwards
    Vec3 exit;                  // seen end of the displacement
    bool has_exit = false;
};

// What the traits call for. The planner decides how; several can be true.
struct ZoneAnswer
{
    bool leave = false;           // get out of `keep_out`
    bool hold_sector = false;     // keep the last perceived position and the exits under watch or fire
    bool search_near = false;     // the target is believed close to where it was perceived last
    bool watch_exit = false;      // believe it at the seen end of the displacement
    float keep_out = 0;           // radius around the zone
    float notice_distance = 0;    // a concealed person can be noticed inside this, 0 for no change
    std::vector<Vec3> watch;      // places to watch, empty when none was perceived
};

// A noise the game has now.
struct LiveNoise
{
    Handle owner = kNoHandle; // kNoHandle: a thing, or nobody knows
    Vec3 at;
    double range = 0; // units it carries
    double until = 0; // game time it is over
};

class Senses
{
  public:
    // Opponents the soldier sees now, after its notice time.
    virtual std::vector<Handle> seen_now(Handle observer) const = 0;
    virtual bool sees(Handle observer, Handle target) const = 0;
    // 0 not looked at yet, below 1 still working out what it is, 1 noticed.
    virtual double notice_progress(Handle observer, Handle target) const = 0;

    // Everything perceived in this tick, for the knowledge module. Valid until the next tick.
    virtual const std::vector<Percept>& percepts() const = 0;

    // Lets the world module say how well a target can be seen. Holds until it is said again or the look ends.
    virtual void set_look(Handle observer, Handle target, const LookConditions& look) = 0;
    // Under fire people see less at the edge and notice later.
    virtual void set_pressure(Handle observer, double pressure) = 0;

    virtual ZoneAnswer answer_zone(Handle observer, const ZoneTraits& zone, const Vec3* last_perceived) const = 0;

    // Whether the engine's instant sharing is held back in this game build. When false, soldiers know what their
    // squad knows at once, and a report by voice adds nothing.
    virtual bool shares_gated() const = 0;
    // Gives a soldier's engine memory a report that reached it by voice. False when the engine cannot take it.
    virtual bool tell_engine(Handle receiver, Handle speaker, Handle target, const Vec3& position) = 0;

    // The share of the usual range his shots carry now, below 1 with a suppressor.
    virtual double shot_share(Handle) const
    {
        return 1;
    }
    // Whether a noise that carries `range` is lost in the lasting noises around an ear.
    virtual bool drowned(const Vec3& /*ear*/, const Vec3& /*source*/, double /*range*/) const
    {
        return false;
    }

    // What can be told apart by an ear at this place, of the noises the game has now. `keenness` scales how far they
    // carry for it. For a thing that listens; a soldier hears with his own ears.
    virtual std::vector<LiveNoise> noises_at(const Vec3& /*ear*/, double /*keenness*/) const
    {
        return {};
    }

  protected:
    ~Senses() = default;
};
} // namespace npci
