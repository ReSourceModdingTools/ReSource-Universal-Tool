#pragma once
#include "modules/ReBuild/map_reference_exhibit.hpp"
#include <functional>
#include <string>
#include <vector>
namespace rsr::map
{
// Section "terrarium" of the reference map: a walled garden that shows 1 or more of every organism model of the
// installed game's maps, in beds with their own ground. Data: rebuild/reference-terrarium.json (what counts as which
// kind, the beds and the sizes); the models, their sizes and their materials come from the game's packages.
// `wall_material` names the solid material the walls and beams are built from; it is asked when authoring.
std::vector<ReferenceExhibit> reference_terrarium_exhibits(std::function<std::string()> wall_material);
// 1 line per fault of the exhibit made by the last reference_terrarium_exhibits(); empty when all is right.
std::vector<std::string> reference_terrarium_check(const Document &);
} // namespace rsr::map
