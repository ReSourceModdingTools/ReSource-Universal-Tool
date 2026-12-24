#pragma once

#include "../kernel/types.hpp"

namespace npci
{
// The service "idle": what soldiers do of their own while nothing is up.
class Pastime
{
  public:
    // He walks for something of his own. The order of a calm routine does not call him back meanwhile.
    virtual bool walks(Handle npc) const = 0;

  protected:
    ~Pastime() = default;
};
} // namespace npci
