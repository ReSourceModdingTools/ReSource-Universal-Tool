#pragma once
// Scripted scene exhibits of the reference map: documents and scripts made with ReDirect, attached to the map the way a
// user attaches one. Data: foundation/profiles/rebuild/reference-sequences.json and foundation/profiles/rebuild/sequences. UI thread only.
#include "modules/ReBuild/map_reference_exhibit.hpp"
#include <string>
#include <vector>
namespace rsr::map
{
std::vector<ReferenceExhibit> reference_sequence_exhibits();
// Every shipped scene has an exhibit, its anchor and its script are in the document, and the compiled map starts it.
// 1 line per fault.
std::vector<std::string> reference_sequence_check(const Document &document);
} // namespace rsr::map
