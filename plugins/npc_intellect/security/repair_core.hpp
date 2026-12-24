#pragma once

// Soldiers who come across something the enemy hacked put it right again. Free of the engine.
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "security_core.hpp"

namespace npci
{
struct BrokenThing
{
    Handle prop = kNoHandle;
    Vec3 at;
    int against = 0;   // the side that broke it does not mend it, 0: nobody's
    double until = 0;  // when it works again by itself, 0: never
};

class RepairWorld
{
  public:
    virtual ~RepairWorld() = default;
    virtual bool sees(Handle who, const Vec3& at) = 0;
    virtual void tell(Handle who, const SecurityNews& news, const Vec3& where) = 0;
    // Sends him to the thing. False: he cannot get there.
    virtual bool go(Handle who, const Vec3& at, double seconds) = 0;
    virtual void stop_going(Handle who) = 0;
    virtual void own(Handle who, double until) = 0; // 0 lets him go
    virtual double clip_seconds(Handle who, const std::string& clip) const = 0;
    virtual bool play(Handle who, const std::string& clip, const Vec3& facing) = 0;
    virtual void clear_clip(Handle who) = 0;
    virtual void mended(Handle prop, Handle by) = 0;
};

class RepairCore
{
  public:
    explicit RepairCore(Kernel& kernel) : kernel_(kernel)
    {
    }
    void configure(RepairSettings settings);
    void clear();
    void broken(const BrokenThing& thing);
    // It works again without them, or is gone.
    void forget(RepairWorld& world, Handle prop);
    void tick(RepairWorld& world, const std::vector<SecuritySquad>& squads, double now);
    // Somebody is told to mend it now, whether he saw it or not.
    bool order(RepairWorld& world, Handle prop, Handle who, double now);
    std::size_t count() const
    {
        return things_.size();
    }
    Handle worker(Handle prop) const;

  private:
    enum class Phase
    {
        waits,
        walks,
        begins,
        works,
        ends
    };
    struct Job
    {
        BrokenThing thing;
        Phase phase = Phase::waits;
        Handle worker = kNoHandle;
        double until = 0;               // of the phase
        double loop_at = 0;             // when the loop is played again
        const RepairClips* clips = nullptr;
        std::map<SquadId, double> next; // when a squad that let it be thinks of it again
        std::map<SquadId, bool> knows;
    };

    void look(RepairWorld& world, Job& job, const std::vector<SecuritySquad>& squads, double now);
    bool send(RepairWorld& world, Job& job, Handle who, double now);
    void work(RepairWorld& world, Job& job, const SecurityMan& man, double now);
    void release(RepairWorld& world, Job& job);
    void say(const char* kind, const Job& job, Handle who, double now);
    bool busy(Handle who) const;
    double play(RepairWorld& world, const Job& job, const std::string& clip) const;

    Kernel& kernel_;
    RepairSettings settings_;
    std::map<Handle, Job> things_;
};
} // namespace npci
