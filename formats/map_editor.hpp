#pragma once
#include "formats/map_document.hpp"
#include <filesystem>
struct ID3D11Device;
struct HWND__;
struct ImFont;
namespace rsr
{
// Original authoring workspace, sharing the host's D3D11 device.
void draw_map_editor(ID3D11Device *device);
// Compact editor chrome; host calls the menu hook inside its main menu bar.
void push_map_editor_style();
void pop_map_editor_style();
void map_editor_set_font(ImFont *font);
void draw_map_editor_menu();
// Host package loading, published each frame; the editor shows it in its menu bar and Problems panel.
struct MapEditorHostLoad
{
    bool loading{};
    float fraction{};
    std::size_t done{}, total{};
    double seconds{};
    std::string file, stage, error;
};
inline MapEditorHostLoad map_editor_host_load;
// Select the shared inspector by its stable lowercase name.
bool map_editor_select_inspector(std::string_view name);
std::string map_editor_window_title();
void shutdown_map_editor();
// Closing the window: asks about a map with unsaved changes. False keeps ReBuild open; a save it starts answers later.
bool map_editor_confirm_close(HWND__ *owner);
// Cancels and joins the background viewport build (call before shutdown_map_assets; never under the asset mutex).
void cancel_map_editor_build();
// One canonical editor document for module handoffs; borrowed until next mutation.
const map::Editor &map_editor_session();
// Select a build diagnostic's source object only while its snapshot is current.
bool map_editor_select_build_object(map::ObjectId object, std::uint64_t source_revision);
bool map_editor_load_text(std::string_view text, std::string &error);
bool map_editor_load_path(const std::filesystem::path &, std::string &error);
bool map_editor_set_camera(map::Vec3 eye, map::Vec3 target, std::string &error);
// Replaces the selection (headless previews use it to show selection rendering).
bool map_editor_select_objects(const std::vector<map::ObjectId> &ids, std::string &error);
bool map_editor_replace_document(map::Document document, std::string &error);
// An undoable edit to the current project; preserves its path and history.
bool map_editor_apply_document(map::Document document, std::string &error);
// Hardware GPU draw/readback check; does not create a window.
// Diagnostic renderer requests a real six-face capture at the next viewport frame.
void map_editor_enable_demo_effects();
void test_map_editor_canvas();
// Layout presets and the docked host (headless frames for every built-in preset).
void test_map_editor_docked_layout();
void test_map_live_terrain_paint();
// Per-object splice of brush, terrain and marker edits matches a full build (large generated map; prints timings).
void test_map_rebuild_splice();
void test_map_editor_handoffs();
void test_map_editor_recovery();
void test_map_editor_start();
}
