#pragma once
// Shared pane layout: resizable pane extents persisted in the ImGui layout ini, the drag bar between panes,
// and labelled tabs that wrap instead of clipping. Every resizable pane in every module uses these.
#include "engine/ui_kit.hpp"
namespace rsr::ui
{
// Registers the [ReSourcePane] ini section. Call before the first frame (appearance_register does).
void pane_settings_register();
// Where a pane lies relative to the content it borders.
enum class PaneSide
{
    Left,
    Right,
    Top,
    Bottom
};
// The pane's persisted extent, or `fallback` until the user resizes it; clamped to [least,most]
// (least wins when they cross). The limits are remembered for the pane's drag bar.
float pane_extent(const char *id, float fallback, float least, float most);
// True once the user has resized the pane (false again after a double-click on its bar).
bool pane_resized(const char *id);
// Drag bar that takes room in the layout at the cursor, for the pane `id` last sized by pane_extent. `length` is the
// bar's length and `thickness` the room it takes. It is an ordinary item, so item queries work after it.
// Double-click returns the pane to its automatic extent. Returns the extent to use from here on.
float pane_bar(const char *id, PaneSide side, float length, float thickness);
// Drag bar across the content width at the cursor. The pane sits above the bar (pane_above) or below it.
// Dragging stores the new extent for `id` and marks the layout ini dirty. Returns the extent to use this frame.
float pane_splitter(const char *id, float extent, float least, float most, bool pane_above);
// Height the bar takes in the layout.
float pane_splitter_size();
// Drag edge that takes no room: a grab zone centred on the shared edge of a pane on `side` of the area at `at`
// (screen position) with `size`. `gap` is the space the layout leaves between the pane and its content. Call it before
// the panes are drawn: it then takes the pointer before anything inside them. Returns the pane's extent.
float pane_edge(const char *id, PaneSide side, ImVec2 at, ImVec2 size, float fallback, float least, float most,
                float gap = 0);
// The same for a pane already sized this frame by pane_extent or pane_fit.
float pane_edge(const char *id, PaneSide side, ImVec2 at, ImVec2 size, float gap = 0);
// One side pane: automatic extent and the least extent its content needs. A null id is a hidden pane.
struct PaneSpec
{
    const char *id = nullptr;
    float fallback = 0, least = 0;
};
struct PaneSizes
{
    float first = 0, second = 0, rest = 0;
};
// Panes on both sides of flexible content (left and right, or top and bottom when `stacked`). Each pane can grow until
// the content and the other pane are at their least extent; an area too small for all of them shares what it has.
PaneSizes pane_fit(ImVec2 size, PaneSpec first, PaneSpec second, float rest_least, float gap = 0, bool stacked = false);
// pane_fit with the panes' drag edges, for an area at the screen position `at`.
PaneSizes pane_sides(ImVec2 at, ImVec2 size, PaneSpec first, PaneSpec second, float rest_least, float gap = 0,
                     bool stacked = false);
// Least width of a pane that lists things: a label column with its icon and action.
float pane_list_least();
// Least width of a pane of labelled fields: a label column beside a control column of the same width.
float pane_form_least();
// The same with the vertical tab rail of properties_column_begin.
float pane_props_least();
// Labelled underline tabs with optional count badges (badges[i] < 0 hides one). Tabs that do not fit the width
// continue on another row. Returns true when the active tab changes. `problems` says for each tab what its badge counts
// when that is something to look at: the badge then carries the warning sign and colour, and the tab says it on hover.
bool text_tabs(const char *id, const char *const *labels, const int *badges, int count, int *active,
               const char *const *problems = nullptr);
}
