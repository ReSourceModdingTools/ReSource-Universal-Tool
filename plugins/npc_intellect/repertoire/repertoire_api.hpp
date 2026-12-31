// Which clip a soldier plays for a purpose. A behaviour names a use of repertoire.json and never a clip.
// Service "repertoire".
#pragma once

#include <string>
#include <vector>

#include "clip_facts.hpp"

namespace npci
{
struct ClipAsk
{
    std::string use;
    Handle npc = kNoHandle;
    std::vector<Handle> partners; // who plays the other parts, in the order of the use's actors
    Vec3 toward;                  // direction in the world, its height does not count
    double travel = 0;            // units he should come that way, 0 when it does not matter
    bool has_toward = false;
    double urgency = 0; // 0 takes his time, 1 takes the shortest
    std::string action = kPlainAction; // what the pick is for, see ClipPick
};

struct ClipPick
{
    using Part = ClipPart;
    std::vector<Part> parts;
    double seconds = 0;
    Vec3 ends_at;            // where the asker stands after it
    std::string ends_stance; // row of stances in repertoire.json, empty when unknown
    // What play needs besides.
    std::string use;
    Vec3 at;
    double yaw = 0;
    bool layer = false;
    bool hold_death = false;
    bool holds = false; // set by the asker who ends it himself: loops go on until then
    std::string action = kPlainAction; // set by the asker: what may take its place
};

class Repertoire
{
  public:
    // False with the reason in `why_not` when nothing fits, for example while the clips of a model are still read.
    virtual bool pick(const ClipAsk& ask, ClipPick& out, std::string& why_not) const = 0;
    virtual bool play(const ClipPick& pick, std::string& error) = 0;
    // Somebody else shows the pick: for the next pick it counts as played.
    virtual void showed(const ClipPick& pick) = 0;
    virtual std::vector<std::string> uses() const = 0;

  protected:
    ~Repertoire() = default;
};
} // namespace npci
