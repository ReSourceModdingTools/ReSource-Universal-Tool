#pragma once

#include "../kernel/types.hpp"

namespace npci
{
// The service "duty": the guard posts and patrol paths of the map, and who has them.
class Duties
{
  public:
    // He has a guard post or walks a patrol path. It counts only while neither he nor his squad suspects anything.
    virtual bool holds(Handle npc) const = 0;

  protected:
    ~Duties() = default;
};
} // namespace npci
