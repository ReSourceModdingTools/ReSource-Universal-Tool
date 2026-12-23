#pragma once
#include "formats/map_document.hpp"
#include <unordered_set>
namespace rsr::map
{
bool is_editor_brush_group(const Entity &);
ObjectId group_selected_brushes(Editor &, std::string name, std::string &error);
// Returns group and brush entity members to the world. A group or entity left without brushes is removed.
bool ungroup_selected_brushes(Editor &, std::string &error);
bool ungroup_brush_entities(Document &, const std::unordered_set<ObjectId> &brushes);
bool rename_brush_group(Editor &, ObjectId group, std::string name, std::string &error);
}
