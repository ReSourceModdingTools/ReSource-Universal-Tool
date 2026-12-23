#pragma once
// World RUI exhibits of the reference map: 1 per way the script API draws a RUI in the world, and the Apex Screens.
// Data: foundation/profiles/rebuild/reference-rui.json. UI thread only.
#include "modules/ReBuild/map_reference_exhibit.hpp"

#include <string>
#include <utility>
#include <vector>

namespace rsr::map
{
// Starts a new run: the record check_reference_rui reads is cleared.
std::vector<ReferenceExhibit> reference_rui_exhibits();
// The objects with a model the last run placed, each with the height of the floor under it.
std::vector<std::pair<ObjectId, double>> reference_rui_models();
// Every exhibit of the last run is in the document with its keys and notes, its panels stay inside their floor and its
// scripts compile. False with 1 line per fault.
bool check_reference_rui(const Document &document, std::vector<std::string> &failures);
} // namespace rsr::map
