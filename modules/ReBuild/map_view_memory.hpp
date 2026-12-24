#pragma once
#include "foundation/core.hpp"
#include "formats/map_document.hpp"
#include <optional>
#include <string>
namespace rsr::map
{
// Where the camera was when a project was last open, per project file, kept in the host's ImGui INI beside the recent
// projects. The document itself never changes for it.
struct SavedMapView
{
    Vec3 eye{};
    double yaw{}, pitch{};
    // A view set by axes (an axis view, a camera imported as a matrix) instead of yaw and pitch.
    bool custom{};
    Vec3 forward{}, right{}, up{};
};
// Register before the first NewFrame. capture runs before every save and stores the open project's current view.
void initialize_map_view_memory(void (*capture)());
// Saved views are known: the INI has been read. A project opened before that asks again on its first frame.
bool map_views_loaded();
void remember_map_view(const fs::path &project, const SavedMapView &view);
std::optional<SavedMapView> saved_map_view(const fs::path &project);
std::string encode_map_view(const SavedMapView &view);
std::optional<SavedMapView> decode_map_view(std::string_view text);
} // namespace rsr::map
