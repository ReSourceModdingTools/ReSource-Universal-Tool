#pragma once
#include "formats/map_document.hpp"
#include "modules/ReBuild/map_reference_exhibit.hpp"
#include <string>
#include <vector>
namespace rsr::map
{
// The "paths" section of the reference map (foundation/profiles/rebuild/reference-paths.json): 1 of everything that
// moves along a path or turns.
std::vector<ReferenceExhibit> reference_path_exhibits();
// Every object is in the map with its links and note, and the path evaluator finds no error in what moves.
// Empty = all good; else 1 plain line per problem.
std::vector<std::string> reference_path_check(const Document &document);
} // namespace rsr::map
