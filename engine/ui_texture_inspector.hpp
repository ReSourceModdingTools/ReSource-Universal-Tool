#pragma once
// S4: shared Texture inspector (ui3 design 3.8). One widget for ReSearch, RePort, RePackage, Atlas and ReDesign.
// Zoom and pan to pixel level (pixel grid from 400 percent), RGBA or solo R, G, B, A over a checkerboard,
// mip strip and selector, size, format, colour space, file size, source, off-thread histogram, pixel readout,
// compare modes (Single, Side by side, Onion), atlas placement info and export (PNG of a mip, all mips, DDS).
// Decoding, channel views and histograms run on the thumbnail worker pool; the UI thread only uploads results.
#include "engine/ui_thumbnails.hpp"
namespace rsr::ui
{

struct TexturePlacement
{
    float uv[4] = {0, 0, 1, 1};
    int padding = 0, extrude = 0;
}; // atlas UV rect x0 y0 x1 y1

struct TextureView
{
    ThumbKey key = 0;           // identity (thumb_key); a new key resets the view
    ThumbSource source;         // DDS preferred (real mips and format); file, RGBA or renderer also work
    const char *name = nullptr; // shown in the info rows
    const TextureView *compare = nullptr;
    const char *compare_label = nullptr;         // neighbouring frame or previous revision
    const TexturePlacement *placement = nullptr; // Atlas frames
    const char *export_name = nullptr;           // default file stem for export (name when null)
};

enum InspectorResult : int
{
    InspectorNone = 0,
    InspectorDoubleClicked = 1, // caller may fill the centre with the inspector (design 3.8)
    InspectorExported = 2,
    InspectorPending = 4,
};

struct InspectorOptions
{
    bool show_info = true;    // bottom info rows and histogram
    bool show_toolbar = true; // zoom, channels, compare, view menu, export
    bool allow_export = true;
    bool transparent_canvas = false;
};

// Draws the inspector into the given size (0 = fill the remaining region). Cheap when idle: no allocation,
// no texture work. State lives per ImGui id (at most 6 inspectors keep decoded mips; the oldest is released).
int texture_inspector(const char *id, const TextureView &view, ImVec2 size = {0, 0},
                      const InspectorOptions &options = {});

// Full canvas with a mip strip and optional detail rows for RePackage.
int packing_texture_inspector(const TextureView &view);

// Atlas shares its mode selector with the inspector toolbar.
void atlas_inspector(const TextureView &view, ImVec2 size, int &mode, float initialZoom);

// Releases decoded mips and display textures of every inspector (call on device loss or memory pressure).
void texture_inspector_release_all();
}
