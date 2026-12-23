#pragma once
#include "modules/ReBuild/map_prop_scatter.hpp"
namespace rsr::map
{
struct MapPropScatterState
{
    PropScatterOptions options;
    PropScatterResult preview;
    std::string status;
    bool options_changed{true};
};
enum class MapPropScatterAction
{
    None,
    Preview,
    Create
};
// Host executes callbacks only for Preview and commits only for Create. Store the
// current Editor::document_state_id() in preview.source_state_id after generation.
MapPropScatterAction draw_map_prop_scatter_panel(MapPropScatterState &, Vec3 view_target,
                                                 std::string_view browser_model, std::uint64_t document_state,
                                                 bool can_edit = true);
}
