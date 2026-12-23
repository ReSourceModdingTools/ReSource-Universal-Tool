#pragma once
// The "showcase" section of the reference map: modular pipes and fences set together from their parts, parked vehicles,
// and crates by material. rebuild/reference-props.json lists the installed models and what stands with what; ends,
// heights, collision and spacing come from the models (rsr/map_model_parts.hpp). UI thread only.
#include "modules/ReBuild/map_reference_exhibit.hpp"

#include <string>
#include <vector>

namespace rsr::map
{
// Starts a new run. The models are read once per session, in the background.
std::vector<ReferenceExhibit> reference_props_exhibits();
// Every exhibit of the last run is in the document as solid static props, connected parts meet face to face with the
// angles the map stores, nothing sinks into the floor and nothing leaves its ground. 1 line per fault.
std::vector<std::string> reference_props_check(const Document &document);
// Reads the data file and tests the arranging with models built in memory. Throws with the first fault.
void test_reference_props();
} // namespace rsr::map
