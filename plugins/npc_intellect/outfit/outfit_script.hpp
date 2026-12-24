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

// Both have to outlive the registry's entries.
void register_outfit(Registry& registry, OutfitBook& book, AssignRole assign, Problems* problems);
} // namespace npci
