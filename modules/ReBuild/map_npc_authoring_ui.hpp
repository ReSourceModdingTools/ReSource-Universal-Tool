#pragma once
#include "formats/map_npc_authoring.hpp"
#include "modules/ReBuild/map_ai_graph_inspect_ui.hpp"
namespace rsr::map
{
struct MapNpcPanelState
{
    NpcPointDraft draft;
    ObjectId inspected_id{};
    std::uint64_t inspected_revision{};
    std::string status, class_search, pending_class;
    bool dirty{};
    const Editor *route_owner{};
    std::uint64_t route_revision{}, route_selection{};
    std::vector<std::size_t> route_indices;
    std::string route_status;
    bool close_route{}, replace_targets{};
    MapAiGraphInspectorState graph_inspector;
};
enum class MapNpcPanelAction
{
    None,
    Selected,
    Changed
};
// Host provides scrolling and handles rebuild/focus for Selected/Changed.
MapNpcPanelAction draw_map_npc_panel(Editor &, MapNpcPanelState &, Vec3 view_position, bool can_edit = true);
}
