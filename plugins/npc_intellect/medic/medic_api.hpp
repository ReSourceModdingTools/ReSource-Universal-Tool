// Service "medic": acts with the wounded and the dead. Who does what with whom, when, and with which clips are rows of
// medic.json; no act has code of its own. Engine-free. Entries are added, never renamed.
// Events it publishes:
//   "medic.act"   an act began, went to its next stage or ended. Source the first living part, subject who it is about.
//                 Texts act, stage, phase ("begin", "stage", "end" or "broken").
//                 Phase "failed" with a reason: nothing could be done with a man who is down, told once per reason.
//   the event of a "publish" effect in a row, with the same source, subject and texts.
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "../kernel/types.hpp"

namespace npci
{
// 1 clip of a row, and whether it can come up in this level.
struct ClipReport
{
    std::string clip;
    std::string act, stage, part;
    int shown = 0;      // times it was played in this level
    std::string reason; // why it has not been, empty once it was
};

class Medic
{
  public:
    // He takes part in an act now.
    virtual bool busy(Handle who) const = 0;
    // The act he takes part in, empty for none.
    virtual std::string_view act_of(Handle who) const = 0;
    virtual std::vector<ClipReport> coverage() = 0;

  protected:
    ~Medic() = default;
};
} // namespace npci
