#pragma once
#include "foundation/core.hpp"
#include <optional>
namespace rsr::map
{
// Register before first NewFrame; persistence uses the host's existing ImGui INI.
void initialize_map_recent_projects();
// Safe before ImGui context creation: queued opens merge after saved history loads.
void remember_map_recent_project(const fs::path &path);
// Contents for BeginMenu("Recent projects"); caller handles dirty-document prompts.
std::optional<fs::path> draw_map_recent_projects();
}
