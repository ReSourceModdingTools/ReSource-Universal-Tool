#pragma once
#include "formats/map_document.hpp"
namespace rsr::map
{
struct BrushClipOptions
{
    Vec3 normal{1, 0, 0};
    double distance{};
    bool keep_negative = true;
    std::string cap_material = "common/caulk";
};
// Original convex halfspace clipping. Retains source planes, UVs and IDs;
// creates one explicitly materialled cap. No intersection is a no-op with an
// empty error. Erasing a whole brush is refused; use explicit Delete instead.
// Output remains unchanged on refusal/no-op, including aliased input/output.
bool clip_brush(const Brush &, const BrushClipOptions &, Brush &, std::string &error);
// Applies the same world plane atomically to selected brushes. Entities and
// terrain are deliberately refused rather than silently flattened or ignored.
bool clip_selected_brushes(Editor &, const BrushClipOptions &, std::string &error);
void test_map_brush_clip();
}
