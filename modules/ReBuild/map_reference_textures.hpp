#pragma once
#include "modules/ReBuild/map_reference_exhibit.hpp"
#include <string>
#include <string_view>
#include <vector>
namespace rsr::map
{
// Section "textures" of the reference map: 1 surface per way the game animates a material, with a real material of the
// installed game found by reading its shaders and constants in the background. Data: rebuild/reference-textures.json.
std::vector<ReferenceExhibit> reference_textures_exhibits();
// How far the shader of a material moves the surface it is on, in units; 0 for one that moves none. Known once the
// exhibits are ready.
double reference_material_bulge(std::string_view material);
// 1 line per fault of the exhibits made by the last reference_textures_exhibits(); empty when all are right.
std::vector<std::string> reference_textures_check(const Document &);
} // namespace rsr::map
