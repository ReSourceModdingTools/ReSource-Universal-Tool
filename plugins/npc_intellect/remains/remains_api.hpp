// Service "remains": where the dead lie, for as long as they can be found. Every managed soldier who dies becomes a
// record. One who lay on the ground already, downed or by a dying clip, also leaves a body: an entity with his model
// that lies as he lay and can play the clips of a body. Engine-free. Null when the module is off.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "../kernel/types.hpp"

// windows.h makes this word a macro.
#ifdef near
#undef near
#endif

namespace npci
{
struct Remain
{
    std::uint64_t id = 0; // never given twice in a level
    Vec3 place;
    Handle was = kNoHandle; // who it was, for comparing only: the entity is gone
    SquadId squad = kNoSquad;
    int team = 0;
    double died = 0; // game time
    bool found = false;
};

class Remains
{
  public:
    virtual std::vector<Remain> near(const Vec3& place, float radius) const = 0;
    // False when it is unknown or was found before.
    virtual bool mark_found(std::uint64_t id, Handle by) = 0;

    // Every one there is, the oldest first.
    virtual std::vector<Remain> all() const
    {
        return {};
    }
    // The entity that lies there. kNoHandle: only the place is known.
    virtual Handle body(std::uint64_t) const
    {
        return kNoHandle;
    }
    virtual bool is_body(Handle) const
    {
        return false;
    }
    // Plays a clip with a body from that place and direction. After `until_s` seconds, 0 for the clip's own end, it
    // stays as it lies then.
    virtual bool pose_body(Handle, const std::string&, const Vec3&, double, double)
    {
        return false;
    }
    // Forgets it and takes its body away.
    virtual bool remove(std::uint64_t)
    {
        return false;
    }

  protected:
    ~Remains() = default;
};
} // namespace npci
