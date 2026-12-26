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

// Gives an NPC a skin by name, on another model when one is named. False with the reason.
using WearSkin = std::function<bool(Handle npc, const std::string& skin, const std::string& model, std::string& error)>;

// The name of the model of an NPC.
using ModelOf = std::function<std::string(Handle npc)>;

// All have to outlive the registry's entries. wear gives a skin by name.
void register_outfit(Registry& registry, OutfitBook& book, AssignRole assign, WearSkin wear, ModelOf model,
                     Problems* problems);
} // namespace npci
