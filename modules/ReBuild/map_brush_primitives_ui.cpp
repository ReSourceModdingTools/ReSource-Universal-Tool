#include <limits>
#include "modules/ReBuild/map_brush_primitives_ui.hpp"
#include "imgui.h"
#include "modules/ReBuild/map_number_fields.hpp"
#include "misc/cpp/imgui_stdlib.h"
namespace rsr::map
{
void refresh_brush_primitive_preview(BrushPrimitiveUiState &s)
{
    if (!s.dirty)
        return;
    s.dirty = false;
    if (!make_brush_primitive(s.options, s.preview, s.error))
        s.preview = {};
}
bool draw_brush_primitives_ui(BrushPrimitiveUiState &s)
{
    auto &o = s.options;
    bool edited = false;
    int kind = static_cast<int>(o.kind);
    if (ImGui::Combo("Shape", &kind, "Curved wall\0Arch / curved ribbon\0Cylinder\0Cone / tapered column\0"))
    {
        o.kind = static_cast<BrushPrimitiveKind>(kind);
        if (o.kind == BrushPrimitiveKind::Arch)
        {
            o.axis = BrushPrimitiveAxis::Y;
            o.start_angle = 0;
            o.end_angle = 180;
        }
        else if (o.kind == BrushPrimitiveKind::CurvedWall)
        {
            o.axis = BrushPrimitiveAxis::Z;
            o.start_angle = 0;
            o.end_angle = 90;
        }
        edited = true;
    }
    int axis = static_cast<int>(o.axis);
    if (ImGui::Combo("Extrusion axis", &axis, "X\0Y\0Z\0"))
    {
        o.axis = static_cast<BrushPrimitiveAxis>(axis);
        edited = true;
    }
    double pivot[]{o.pivot.x, o.pivot.y, o.pivot.z};
    if (ImGui::InputScalarN("Pivot", ImGuiDataType_Double, pivot, 3))
    {
        o.pivot = {pivot[0], pivot[1], pivot[2]};
        edited = true;
    }
    edited |= ImGui::Checkbox("Snap pivot to grid", &o.snap_pivot);
    edited |= ImGui::InputDouble("Grid step", &o.grid, 1, 16, "%.3f");
    edited |= ImGui::InputDouble("Outer / base radius", &o.radius, o.grid, o.grid * 4, "%.3f");
    bool ring = o.kind == BrushPrimitiveKind::CurvedWall || o.kind == BrushPrimitiveKind::Arch;
    if (ring)
    {
        edited |= ImGui::InputDouble("Radial thickness", &o.thickness, o.grid, o.grid * 4, "%.3f");
        edited |= ImGui::InputDouble("Start angle", &o.start_angle, 5, 45, "%.2f");
        edited |= ImGui::InputDouble("End angle", &o.end_angle, 5, 45, "%.2f");
    }
    else if (o.kind == BrushPrimitiveKind::Cone)
        edited |= ImGui::InputDouble("Top radius (0 = point)", &o.top_radius, o.grid, o.grid * 4, "%.3f");
    edited |= ImGui::InputDouble(ring ? "Extrusion depth / height" : "Height", &o.height, o.grid, o.grid * 4, "%.3f");
    int segments = static_cast<int>(o.segments);
    if (ImGui::DragInt(ring ? "Curve segments" : "Sides", &segments, 1.f, ring ? 1 : 3,
                       (std::numeric_limits<int>::max)()))
    {
        o.segments = static_cast<unsigned>(segments);
        edited = true;
    }
    edited |= s.material_field ? s.material_field(o.material) : ImGui::InputText("Material", &o.material);
    ImGui::Checkbox("Show preview", &s.show_preview);
    edited |= ImGui::Checkbox("Group as one brush entity", &o.group_as_entity);
    if (o.group_as_entity)
        edited |= ImGui::InputText("Group classname", &o.group_classname);
    s.edited = edited;
    s.dirty |= edited;
    refresh_brush_primitive_preview(s);
    (void)0;
    if (!s.error.empty())
        ImGui::TextWrapped("%s", s.error.c_str());
    else
        ImGui::Text("%zu brushes", s.preview.brushes.size());
    ImGui::BeginDisabled(!s.error.empty() || s.preview.brushes.empty());
    bool create = ImGui::Button("Create brushes");
    ImGui::EndDisabled();
    return create;
}
}
