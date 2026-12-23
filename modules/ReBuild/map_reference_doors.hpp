#pragma once
// Door exhibits of the reference map: every door type the installed game can run, each in a wall built from the door
// model's own bounds, plus a loot vault with its key. Data: foundation/profiles/rebuild/reference-doors.json. UI thread only.
#include "modules/ReBuild/map_reference_exhibit.hpp"

#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace rsr::map
{
struct ReferenceDoorOptions
{
    // Material of the walls, asked for when an exhibit is authored. Empty (or none): the material of the floor there.
    std::function<std::string()> wall_material;
    // True once the package build keeps the shipped name of models whose name a game script compares.
    bool shipped_model_names = false;
};
// 1 exhibit per door type. Starts a new run: the record check_reference_doors reads is cleared.
std::vector<ReferenceExhibit> reference_door_exhibits(ReferenceDoorOptions options = {});
// Notes of the objects made so far (also added to the document when each exhibit is authored). A caller that replaces
// the document's notes must add these to its own; ids are the document's and may need renumbering.
const std::vector<Annotation> &reference_door_notes();
// Door types the game scripts name that this map does not hold: type, reason.
std::vector<std::pair<std::string, std::string>> reference_door_unsupported();
// Every exhibit of the last reference_door_exhibits() run is in the document with its doors, frame, links, vault
// binding and 1 note per object. False with 1 line per fault.
bool check_reference_doors(const Document &document, std::vector<std::string> &failures);
} // namespace rsr::map
