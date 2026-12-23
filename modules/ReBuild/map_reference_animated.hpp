#pragma once
// The "animated" section of the reference map: a dynamic prop that plays a looping sequence, and another
// one that slides aside and back when a player uses it. Both models are chosen from the installed game by what their rigs, sequences and
// meshes do, in the background. UI thread only.
#include "modules/ReBuild/map_reference_exhibit.hpp"

#include <string>
#include <vector>

namespace rsr::map
{
// Starts a new run: the record check_reference_animated reads is cleared. The search runs once per session.
std::vector<ReferenceExhibit> reference_animated_exhibits();
// Every exhibit of the last run is in the document with a model whose data holds what it shows: a looping
// sequence that moves the mesh, and for the second also the name and use option that move it. False with 1 line per fault.
bool check_reference_animated(const Document &document, std::vector<std::string> &failures);
} // namespace rsr::map
