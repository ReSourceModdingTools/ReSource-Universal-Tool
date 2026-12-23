#pragma once
#include "foundation/core.hpp"
#include <span>
namespace rsr
{
// One authored texture slot of a material. `name` is the texture the material's game pixel shader declares at that
// bind point (empty when the shader set is not loaded or the shader does not sample that slot).
struct MaterialTextureSlot
{
    unsigned slot = 0;
    std::uint64_t guid = 0;
    std::string name;
};
// Every texture slot of a MATL with its shader-declared name, read with the same reflection the model renderer uses.
// No device needed. When the shader cannot be read, slots keep empty names and `note` receives the reason.
std::vector<MaterialTextureSlot> material_texture_slots(std::span<const Package> loaded, const Package &, const Asset &,
                                                        std::string *note = nullptr);
}
