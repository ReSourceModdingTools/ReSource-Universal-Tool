#pragma once

namespace resource::materials::native
{

// Materials with a small material text at the end of their constants (RePort's port_vmt_live.py) follow the running game:
// the engine itself runs the proxies of that text for each thing that it draws, and the results go to the constants.
bool StartLiveMaterials() noexcept;
// Off: every live material shows its values at rest. For tests, and on from the start.
void EnableLiveMaterials(bool on) noexcept;
// Gives the engine its own functions and constants back.
void StopLiveMaterials() noexcept;

}
