#pragma once
#include "modules/ReBuild/map_ai_graph_inspect.hpp"
#include <memory>
namespace rsr::map
{
struct MapAiGraphInspectorState
{
    struct Impl;
    std::unique_ptr<Impl> impl;
    MapAiGraphInspectorState();
    ~MapAiGraphInspectorState();
    MapAiGraphInspectorState(MapAiGraphInspectorState &&) noexcept;
    MapAiGraphInspectorState &operator=(MapAiGraphInspectorState &&) noexcept;
    MapAiGraphInspectorState(const MapAiGraphInspectorState &) = delete;
    MapAiGraphInspectorState &operator=(const MapAiGraphInspectorState &) = delete;
};
struct AiGraphInspectionOverlay
{
    std::shared_ptr<const AiGraphInspection> graph;
    unsigned hull{};
    bool path_nodes{true}, path_links{true}, script_nodes{true}, clusters{};
    int script_bit{-1};
    bool nonzero_link_byte{};
};
class Editor;
// A null editor keeps the browser in inspection mode. True means a single
// undoable import was committed during this draw.
bool draw_map_ai_graph_inspector(MapAiGraphInspectorState &, Editor *editor = nullptr);
// UI-thread accessor; immutable snapshot. Empty unless the user explicitly
// enables overlay. Loading never imports nodes into the current map document.
AiGraphInspectionOverlay map_ai_graph_inspection_overlay(const MapAiGraphInspectorState &);
}
