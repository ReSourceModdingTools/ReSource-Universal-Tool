#pragma once
#include "modules/ReBuild/map_brush_primitives.hpp"
#include <functional>
namespace rsr::map
{
struct BrushPrimitiveUiState
{
    BrushPrimitiveOptions options;
    BrushPrimitiveGeometry preview;
    bool show_preview = true, dirty = true;
    bool edited = false; // a shape setting changed during the last draw_brush_primitives_ui call
    std::string error;
    std::function<bool(std::string &)> material_field; // the host's material picker; empty: a text field
};
// Root can update placement/material, set dirty, then call this before drawing preview.
void refresh_brush_primitive_preview(BrushPrimitiveUiState &);
// Contents only; true requests Create. Caller invokes apply_brush_primitive.
bool draw_brush_primitives_ui(BrushPrimitiveUiState &);
}
