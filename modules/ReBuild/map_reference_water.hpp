#pragma once
// Water exhibits of the reference map: 1 pool per kind of water the game ships, in shaped ground with its own props,
// effects and sounds. Data: foundation/profiles/rebuild/reference-water.json. UI thread only.
#include "formats/map_compile.hpp"
#include "modules/ReBuild/map_reference_exhibit.hpp"
#include <string>
#include <vector>
namespace rsr::map
{
std::vector<ReferenceExhibit> reference_water_exhibits();
// Fills a cell with a walled pool of plain water: walls up to just above the surface, stairs up to the rim on the near
// (low y) side and down again under water. `cell` gives the ground (minimum.z) and the footprint.
bool reference_water_basin(Editor &editor, CompileBounds cell, double depth, const std::string &water_material,
                           const std::string &wall_material, std::string &error);
// Every exhibit was made, and no water volume of the document stands free: ground, a wall or other water holds each
// side up to the surface. 1 line per fault.
std::vector<std::string> reference_water_check(const Document &document);
} // namespace rsr::map
