// How the plugin's groups sit on the engine's squads. A group fills 1 engine squad and then goes on in the next, and
// nobody is ever sent into a squad that is full, because the engine then drops another member. Engine-free.
#pragma once

#include <cstddef>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "group_core.hpp"

namespace npci
{
struct EngineSeat
{
    Handle who = kNoHandle;
    std::string squad; // the name of the engine squad he is in now, empty for none
};

struct EngineMove
{
    Handle who = kNoHandle;
    std::string to;
};

// Which engine squad of the group a name is: 0 the base itself. kNewSpan when the name does not belong to `base`.
std::size_t span_of(std::string_view name, std::string_view base);

// The side and the base name of every group that has a name in the engine.
using SquadBases = std::map<SquadId, std::pair<int, std::string>>;
// The group of that side a name belongs to. kNoSquad when there is none.
SquadId squad_named(const SquadBases& bases, std::string_view name, int team);
// Empty for a group without a name.
std::string squad_base(const SquadBases& bases, SquadId squad);

// Who has to change his engine squad so that the group sits in squads of its own base name. `members` counts the men
// of every engine squad by folded name, strangers included. A man who sits right stays where he is.
std::vector<EngineMove> seat_group(std::string_view base, const std::vector<EngineSeat>& men,
                                   std::map<std::string, std::size_t>& members, std::size_t capacity);

// The engine squad of `base` that has room for 1 more. Empty when the capacity is not known.
std::string open_squad(std::string_view base, const std::map<std::string, std::size_t>& members,
                       std::size_t capacity);
} // namespace npci
