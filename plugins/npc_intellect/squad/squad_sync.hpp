// The squads of the engine under the groups of the plugin. A squad name of a map or a script makes a group; when the
// coordinator merges or splits groups the men move in the engine too. The engine drops a member of a squad that is
// already full, so that is refused before it happens and the group goes on in a second engine squad.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

#include "../core/module.hpp"
#include "coordinator_core.hpp"
#include "engine_squads_core.hpp"

namespace npci
{
class SquadSync
{
  public:
    // False, with the reason logged, when this game build does not let the plugin see the engine's squads.
    bool load(Host& host);
    void clear();
    void forget(Handle who);

    // The group an NPC belongs to because of its squad in the engine. kNoSquad: the coordinator knows better than
    // the engine, or nothing changed. `known` is false for an NPC of no group yet.
    SquadId wanted(Coordinator& core, void* npc, Handle who, int team, bool known, double now);
    // Moves men in the engine until every group sits in squads of its own.
    void settle(Host& host, Coordinator& core);

    // A group by the squad name of the map. kNoSquad when there is none.
    SquadId named(std::string_view name, int team) const;
    std::string name_of(SquadId squad) const;

  private:
    std::unordered_map<Handle, std::string> last_; // his engine squad when it was last looked at
    SquadBases bases_;
};
} // namespace npci
