#pragma once
#include "formats/ui_preview.hpp"
namespace rsr
{
struct UiImageProfile
{
    std::string name;
    unsigned width = 0, height = 0, tiles_x = 0, tiles_y = 0;
    unsigned codec = 0;
    bool inline_low = false;
    std::string blocker;
    bool high_quality = false, mixed = false;
    unsigned compression = 0;
};
// UIIA is a tiled image, not an animation. Metadata inspection does not create
// a D3D device or decode pixels; only explicit preview/export reconstructs it.
UiImageProfile inspect_ui_image_profile(const Package &, const Asset &);
Bytes decode_ui_image_dds(const Package &, const Asset &);
ExportResult export_ui_image(const Package &, const Asset &);
// Native FONT v7/10 atlas glyph rectangles, including Unicode alias names.
UiPreview preview_font_atlas(const Package &, const Asset &);
}
