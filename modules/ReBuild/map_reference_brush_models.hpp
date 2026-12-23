#pragma once
// Brush entity exhibits of the reference map. Data: foundation/profiles/rebuild/reference-brush-models.json. UI thread only.
#include "modules/ReBuild/map_reference_exhibit.hpp"
#include <functional>
#include <string>
#include <vector>
namespace rsr::map
{
// `wall_material` names the material of the brushes; it is asked when an exhibit is authored.
std::vector<ReferenceExhibit> reference_brush_model_exhibits(std::function<std::string()> wall_material);
// Every exhibit was made as 1 brush entity with all its brushes. 1 line per fault.
std::vector<std::string> reference_brush_model_check(const Document &document);
} // namespace rsr::map
