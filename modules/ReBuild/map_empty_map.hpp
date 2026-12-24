#pragma once
// The empty map, the default: 1 brush floor, 1 player spawn and 1 skybox, all named by
// foundation/profiles/rebuild/empty-map.json.
#include "formats/map_document.hpp"
#include <filesystem>
#include <string>
#include <vector>

namespace rsr::map
{
struct EmptyMapProfile
{
    double floor_size{}, floor_thickness{}, sky_camera_lift{}, sun_lift{};
    std::string floor_material, spawn_class, sky_map;
};
bool load_empty_map_profile(EmptyMapProfile &profile, std::string &error);
// Adds the floor and the spawn to an empty document and starts reading the skybox from the installed game on a
// background worker; empty_map_poll adds it. False, with nothing added, when the profile cannot be used.
bool author_empty_map(Editor &editor, std::string &error);
// Editing thread, once per frame. True when the skybox was added to the document in this call.
bool empty_map_poll(Editor &editor);
// The skybox of this document is still being read.
bool empty_map_pending(const Editor &editor);
// Why this document got no skybox; empty when it has one or is still waiting.
std::string empty_map_problem(const Editor &editor);
// Exact contents, the skybox arriving without an edit to undo or save, and a map opened before it arrives.
// save_to (optional): also writes the finished empty map there as a project.
void test_empty_map(const std::filesystem::path &save_to = {});
}
