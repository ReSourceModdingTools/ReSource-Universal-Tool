// The first sign of a hit on the screen of the player who sits at this machine. Service "jolts".
#pragma once

#include "../kernel/types.hpp"

#include <string>

namespace npci
{
class Jolts
{
  public:
    // The use of repertoire.json whose clips it shows. Empty while it is off or cannot work here.
    virtual const std::string& use() const = 0;
    // Keeps the next clip at hand for a soldier, so a hit needs no server tick to show. `may` false: none for now.
    virtual void ready(Handle npc, bool may) = 0;
    // Shows a clip with the next picture unless 1 runs. The seconds of the clip that shows it, 0 when none does.
    virtual double show(Handle npc) = 0;
    // Nobody but the player at this machine is in the game, so nobody needs the clip from the server.
    virtual bool alone() const = 0;

  protected:
    ~Jolts() = default;
};
} // namespace npci
