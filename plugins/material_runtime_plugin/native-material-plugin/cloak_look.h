#pragma once

#include <cstdint>

namespace resource::materials::native
{

// Draws the cloak of an entity, and of all that moves with it, with the look of the enabled mod that brings one.
// Client thread. False when no mod brings a look or this client has another cloak than the look was made for.
bool SetCloakLook(std::uint32_t entityHandle, bool on) noexcept;
void ClearCloakLooks() noexcept;
// Gives the engine its own shader and callback back.
void RemoveCloakLook() noexcept;

}
