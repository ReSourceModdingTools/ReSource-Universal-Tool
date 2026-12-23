#pragma once
// Lighting and cubemap lessons of the reference map: closed halls with bays side by side, where 1 thing changes from bay
// to bay. Data: foundation/profiles/rebuild/reference-lighting.json. UI thread only.
#include "modules/ReBuild/map_reference_exhibit.hpp"
#include <string>
#include <vector>
namespace rsr::map
{
std::vector<ReferenceExhibit> reference_lighting_exhibits();
// Every hall was made, every lamp in it is one the build bakes, and every shiny surface has the cubemap its lesson
// needs as its nearest. 1 line per fault.
std::vector<std::string> reference_lighting_check(const Document &document);
} // namespace rsr::map
