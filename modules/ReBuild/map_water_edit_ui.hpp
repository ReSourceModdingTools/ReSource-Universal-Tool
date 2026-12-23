#pragma once
#include "modules/ReBuild/map_water_document.hpp"
namespace rsr::map
{
struct MapWaterEditPanelState
{
    WaterVolumeInspection inspected;
    CompileBounds bounds;
    std::string material, status;
    std::uint64_t revision{};
    bool loaded{}, dirty{}, confirm_load{};
};
enum class MapWaterEditPanelAction
{
    None,
    Changed
};
// Host provides the width-fitting, vertically scrolling authoring pane.
MapWaterEditPanelAction draw_map_water_edit_panel(Editor &, MapWaterEditPanelState &, bool can_edit,
                                                  std::string_view selected_material);
void test_map_water_edit_ui();
}
