#pragma once
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace rsr
{
// Headless map capture controls (map-capture CLI). Applied by render_map_editor_preview once the loaded
// map has fully settled (scene build, streamed models, texture streaming, loading screen), so framing uses
// the real built bounds; the capture then re-settles for the new view before reading back.
struct MapCaptureOptions
{
    std::string frame_query;     // entity id, classname or targetname (all matches); empty = whole map
    bool frame = false;          // frame frame_query (or the whole map) after the first settle
    std::string shading;         // toolbar shading mode name (wire, solid, textured, lit); empty keeps the editor's
    std::string hidden_prefixes; // editor "hide classnames" list (comma-separated classname prefixes)
    bool hide_triggers = false;  // editor "hide triggers" toggle
    bool viewport_only = true;   // crop the PNG to the 3D viewport rectangle
    bool strict = false;         // fail instead of capturing when texture streaming has not settled in time
    unsigned budget_seconds = 0; // settle budget; 0 = RSR_PREVIEW_SECONDS / default
    // Called each time the loaded map has fully settled, before framing. Returns true after it opened another map
    // in the same process (map-switch checks); the render loop then settles that map under a fresh budget.
    std::function<bool()> map_settled;
    // Results
    std::string status; // editor status line at capture (asset-load errors surface here)
    std::string probe;  // JSON object: centre-of-view pick (object, material, resolved binding)
    unsigned framed_objects = 0;
    double camera[5]{}; // final eye X,Y,Z and Source-style PITCH,YAW degrees (reusable with --camera)
    double bounds[6]{}; // framed bounds (min XYZ, max XYZ); zero when --camera was given
    bool textures_settled = false;
    double seconds = 0;
};
// Render the real map workspace and host menu to a fresh PNG using an isolated
// ImGui context and hardware-only D3D11 device. No HWND, desktop capture or GUI launch.
// Intended for the fresh-process diagnostic CLI, not an already running GUI.
void render_map_editor_preview(const std::filesystem::path &output, unsigned width = 1912, unsigned height = 1020,
                               bool demo_effects = false, MapCaptureOptions *capture = nullptr);
// CLI: --map-capture MAP --out PNG [options]; see the usage text in map_editor_preview.cpp.
int run_map_capture(const std::vector<std::string> &args);
}
