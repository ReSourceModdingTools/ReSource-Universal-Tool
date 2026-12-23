#pragma once
#include "modules/ReBuild/map_reference_exhibit.hpp"
#include <string>
#include <vector>
namespace rsr::map
{
// Section "sky" of the reference map: 1 walk-in fog_volume per fog setting of the game, and notes on the sky and sun of
// the whole map (which the map's own "skybox" item applies). Data: rebuild/reference-sky.json.
std::vector<ReferenceExhibit> reference_sky_exhibits();
// 1 line per fault of the exhibits made by the last reference_sky_exhibits(); empty when all are right.
std::vector<std::string> reference_sky_check(const Document &);
} // namespace rsr::map
