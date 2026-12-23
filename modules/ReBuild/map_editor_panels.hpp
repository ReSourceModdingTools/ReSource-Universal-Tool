#pragma once
// ReBuild panel registry and layout presets (ui1 WP0). Pure data plus the docking recipe; no editor State.
// Every panel has a stable ImGui window id ("Title###rb.<key>") so dock layouts and presets survive label changes.
// Presets are JSON (format "rut-map-layout"), stored beside the keyboard shortcut file and exchanged the same way.
#include <array>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>
#include <imgui.h>

namespace rsr::map_layout
{

enum class MapPanel : int
{
    Viewport,
    Outliner,
    Properties,
    Content,
    Tools,
    AssetShelf,
    Orthographic,
    Log,
    Problems,
    Stats,
    Place,
    ActivityBar,
    Build,
    Picker, // materials, models and colours for the brush and every field that asks for one
    Count
};
enum class PropTab : int
{
    Tool,
    Object,
    Material,
    Surface,
    Terrain,
    Authoring,
    NavMesh,
    Lighting,
    View,
    Build,
    Triggers,
    Assets,
    Models,
    Skybox,
    Notes,
    Count
};
enum class Arrangement : int
{
    Docked,
    Floating,
    Hidden
};
// Dock slots of the recipe; the viewport always takes Center.
enum class Slot : int
{
    Center,
    Rail,
    Left,
    LeftBottom,
    Right,
    RightBottom,
    Bottom,
    Under, // directly below the viewport, between the side columns
    Count
};
// Workspace tabs of the command bar; each remembers its own preset and Docked or Floating choice.
enum class Workspace : int
{
    Layout,
    Terrain,
    Gameplay,
    Lighting,
    Build,
    Count
};
constexpr int panel_count = int(MapPanel::Count);
constexpr int workspace_count = int(Workspace::Count);

struct PanelInfo
{
    MapPanel id;
    const char *key;     // stable id used in JSON and window ids ("outliner")
    const char *title;   // tab title
    const char *window;  // docked window name "Outliner###rb.outliner"
    const char *card;    // floating card window name "Outliner###rb.outliner.card"
    const char *icon;    // TODO(WP1): icon font glyph; empty until the icon font lands
    ImVec2 default_size; // floating card size in pixels at 100 percent text
    bool can_float;      // the viewport cannot float
    // Shown only while something uses it. Always has a dock, also in presets saved without it and while a workspace
    // floats its other panels.
    bool on_demand = false;
};
const PanelInfo &panel_info(MapPanel panel);
const PanelInfo *find_panel(std::string_view key);
const char *workspace_name(Workspace workspace);
const char *prop_tab_name(PropTab tab);

struct CardRect
{
    float x = .02f, y = .06f, w = .22f, h = .5f;
}; // fractions of the viewport rect
struct Placement
{
    Arrangement arrangement = Arrangement::Hidden;
    Slot slot = Slot::Center;
    CardRect card{};
    bool collapsed = false;
};
// A preset is a docking recipe: slot sizes as ratios of the dock space plus where each panel lives.
struct Preset
{
    std::string name;
    bool builtin = false;
    bool floating = false;         // default Docked or Floating choice for a workspace that adopts the preset
    bool bottom_full_width = true; // bottom drawer spans the whole width (split first)
    float left = .16f, right = .24f, bottom = .2f; // fractions of the dock space
    float left_split = .5f, right_split = .42f;    // top share of a split column
    float under = 0;                               // height below the viewport; 0: sized to its content
    float rail = .025f;                            // narrow far-left column (activity bar, Place rail)
    std::array<Placement, panel_count> panels{};
    Placement &at(MapPanel p) { return panels[std::size_t(p)]; }
    const Placement &at(MapPanel p) const { return panels[std::size_t(p)]; }
};

// Built-in presets: Studio (default), Workspace, Canvas, Properties strip, Single sidebar, Workbench.
const std::vector<Preset> &builtin_presets();
// Built-ins (with user overrides applied) followed by user presets.
std::vector<const Preset *> presets();
const Preset *find_preset(std::string_view name);
bool is_builtin_name(std::string_view name);
bool has_override(std::string_view name);

// JSON. A single preset exports as {"format":"rut-map-layout",...}; the user file stores overrides, user presets
// and the per-workspace choices.
std::string export_json(const Preset &preset);
bool import_json(std::string_view json, Preset &out, std::string &error);

// Session: active workspace and its choices, persisted to the user file.
struct WorkspaceChoice
{
    std::string preset = "Studio";
    bool floating = false;
};
Workspace active_workspace();
void set_workspace(Workspace workspace); // switches preset and arrangement when they differ
const WorkspaceChoice &choice(Workspace workspace);
const Preset &active_preset();             // never null; falls back to Studio
void select_preset(std::string_view name); // for the active workspace; requests a dock rebuild
void set_floating(bool floating);          // for the active workspace
bool floating();
// Edits: Save current stores the measured preset under its name (a built-in name becomes an override).
bool save_preset(Preset preset, std::string &error);
bool duplicate_preset(std::string_view name, std::string &error);
bool rename_preset(std::string_view from, std::string_view to, std::string &error);
bool delete_preset(std::string_view name, std::string &error);
void reset_preset(std::string_view name); // drops the override of a built-in; rebuilds the dock
bool import_file(const std::filesystem::path &path, std::string &error);
bool export_file(const std::filesystem::path &path, std::string_view name, std::string &error);
std::filesystem::path pick_file(bool save, std::string_view suggested); // Windows file dialog; empty when cancelled

// Rebuild requests (preset change, Reset). The host consumes one per frame.
void request_rebuild();
bool consume_rebuild();
// Builds the dock tree for a preset (DockBuilder only here, never per frame).
void build_dock(ImGuiID dockspace, ImVec2 size, const Preset &preset);
// Measures the live dock tree into a copy of base (ratios, slots, arrangements). open[i]: panel i was submitted.
Preset capture(ImGuiID dockspace, const Preset &base, const std::array<bool, panel_count> &open,
               const std::array<CardRect, panel_count> &cards);

// User file (defaults to resource-map-layouts.json beside the keyboard shortcut file; empty = memory only).
void set_user_file(std::filesystem::path path);
const std::filesystem::path &user_file();

int self_test(); // headless; throws std::runtime_error on failure, returns 0
}
