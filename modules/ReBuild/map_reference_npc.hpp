#pragma once
#include "formats/map_document.hpp"
#include "modules/ReBuild/map_reference_exhibit.hpp"
#include <string>
#include <vector>
namespace rsr::map
{
// The "npcs" section of the reference map (foundation/profiles/rebuild/reference-npc.json): the contained test area and the NPC
// entity showcases. NPC settings, Grunt models and cover props are picked from the installed game by capability.
std::vector<ReferenceExhibit> reference_npc_exhibits();
// True for a point only the AI or a script reads, which nobody sees in game: a node, hint, area, route point or jump.
bool npc_point_invisible(const Entity &entity);
// Checks the authored map: every NPC class of the catalog is shown or listed as unsupported, every exhibit object
// exists with its links and its own note, NPCs stay calm and inside an area, and every cover prop has an installed
// model with collision and a cover node behind it. Empty = all good; else 1 plain line per problem.
std::vector<std::string> reference_npc_check(const Document &document);
}
