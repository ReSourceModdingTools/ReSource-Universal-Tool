#pragma once
#include "modules/ReBuild/map_skybox.hpp"
namespace rsr::map
{
struct MapSkyboxPanelState
{
    SkyCameraDraft draft;
    ObjectId inspected_id{};
    std::uint64_t inspected_revision{};
    std::string status;
    bool dirty{}, confirm_inspect{}, scale_alias_warning{};
    SkyPreviewSelection preview;
    bool preview_enabled{};
    std::uint64_t preview_serial{};
};
enum class MapSkyboxPanelAction
{
    None,
    Selected,
    Changed
};
// Host provides the scrollable side pane and handles rebuild/focus after an
// explicit Selected action. Draft controls fit their available width. This
// authors native camera data and explicit session-only preview membership.
// The host performs the separate GPU pass; native sky-cell compile is separate.
MapSkyboxPanelAction draw_map_skybox_panel(Editor &, MapSkyboxPanelState &, Vec3 view_position, bool can_edit = true);
}
