#pragma once
#include <filesystem>
#include <string>
#include "formats/map_document.hpp"
namespace rsr
{
// Explicit, local, data-only terrain handoff. No process or window automation.
void draw_map_blender_bridge();
void shutdown_map_blender_bridge();
namespace map
{
// Shared strict receive validator; replaces only terrain IDs already in base.
// Entity/brush content and IDs are copied unchanged from base.
bool apply_blender_terrain_reply(const Document &base, std::uint64_t current_revision, std::string_view session,
                                 std::string_view request, std::uint64_t expected_revision, std::string_view message,
                                 Document &output, std::string &error);
void test_map_blender_bridge();
}
}
