// Service "ordnance": what a soldier can throw or set off for a purpose, and doing it. The kinds and the purposes are
// rows of ordnance.json.
#pragma once

#include <string>
#include <vector>

#include "../kernel/types.hpp"

namespace npci
{
struct OrdnanceUse
{
    Handle npc = kNoHandle;
    std::string purpose; // a row of "purposes"
    Vec3 at;             // where it is to land
    Handle target = kNoHandle;
};

class Ordnance
{
  public:
    // Whether a loaded kind fits and the throw is safe, from an answer worked out before. The first question about a
    // new place is no until that is done, some ticks later: ask again.
    virtual bool can(const OrdnanceUse& use, std::string& kind) const = 0;
    // Hands him the weapon and lets him throw it, or sets the thing off. Works everything out again with everybody
    // where he is now. False with the reason.
    virtual bool use(const OrdnanceUse& use, std::string& error) = 0;
    // Whether he was told to throw something that is still in his hand, and how long it flies until it goes off.
    virtual bool throwing(Handle npc, double& burst_seconds) const = 0;
    // What he can use: loaded here, and not kept from him by his role.
    virtual std::vector<std::string> kinds(Handle npc) const = 0;
    // Whether he has a grenade left and no pause runs. Answered at once, says nothing about a place. An empty purpose
    // asks for any grenade.
    virtual bool ready(Handle npc, const std::string& purpose, std::string& why) const = 0;
    // Grenades he still has, below 0: without end.
    virtual int supply(Handle npc) const = 0;

  protected:
    ~Ordnance() = default;
};
} // namespace npci
