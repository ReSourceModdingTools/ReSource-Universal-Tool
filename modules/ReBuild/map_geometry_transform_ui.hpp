#pragma once
#include "modules/ReBuild/map_geometry_transform.hpp"
namespace rsr::map
{
enum class GeometryTransformPanelAction
{
    None,
    Changed
};
enum class GeometryTransformPivotMode
{
    SelectionCenter,
    WorldOrigin,
    Custom
};
struct GeometryTransformPanelState
{
    GeometryTransformOptions options;
    GeometryTransformStats stats;
    std::string status;
    GeometryTransformPivotMode pivot_mode{GeometryTransformPivotMode::SelectionCenter};
    Vec3 selection_center{};
    bool center_ready{};
    std::uint64_t center_revision{};
    std::vector<ObjectId> center_selection;
};
// Host provides a vertically scrolling pane. No document scan/copy occurs
// unless the user captures a center or applies the transform. Center captures
// expire when revision/selection changes; options.pivot is the custom pivot.
GeometryTransformPanelAction draw_geometry_transform_panel(Editor &, GeometryTransformPanelState &,
                                                           bool can_edit = true);
void test_map_geometry_transform_ui();
}
