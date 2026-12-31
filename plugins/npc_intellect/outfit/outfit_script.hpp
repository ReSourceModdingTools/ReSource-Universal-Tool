// What script can read and call of the outfits. Engine-free.
#pragma once

#include <functional>
#include <string>

#include "../kernel/registry.hpp"
#include "outfit_core.hpp"

namespace npci
{
// Gives the soldier another role by script. False with the reason.
using AssignRole = std::function<bool(Handle soldier, const std::string& role, std::string& error)>;

// The name of the model of an NPC.
using ModelOf = std::function<std::string(Handle npc)>;

// The soldier keeps a body that would give way to another one of his class. False with the reason.
using KeepBody = std::function<bool(Handle soldier, std::string& error)>;

// All have to outlive the registry's entries. wear gives a skin by name.
void register_outfit(Registry& registry, OutfitBook& book, AssignRole assign, AssignRole wear, ModelOf model,
                     KeepBody keep, Problems* problems);
} // namespace npci
