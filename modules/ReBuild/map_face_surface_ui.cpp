#include "modules/ReBuild/map_face_surface_ui.hpp"
#include "imgui.h"
#include "modules/ReBuild/map_number_fields.hpp"
namespace rsr::map
{
bool draw_face_surface_options(FaceSurfaceOptions &o, bool &changed)
{
    changed = false;
    ImGui::TextWrapped(
        "Create an editable surface from one selected four-corner brush face. This is native editor terrain geometry, "
        "not classic BSP displacement data.");
    int columns = static_cast<int>(o.columns), rows = static_cast<int>(o.rows);
    if (ImGui::SliderInt("Cells across", &columns, 1, 256))
    {
        o.columns = static_cast<unsigned>(columns);
        changed = true;
    }
    if (ImGui::SliderInt("Cells along", &rows, 1, 256))
    {
        o.rows = static_cast<unsigned>(rows);
        changed = true;
    }
    changed |= ImGui::InputDouble("Normal displacement", &o.normal_offset, 1, 16, "%.3f");
    changed |= ImGui::InputDouble("Noise amplitude", &o.noise_amplitude, 1, 16, "%.3f");
    changed |= ImGui::InputDouble("Noise scale", &o.noise_scale, 1, 16, "%.3f");
    changed |= ImGui::InputScalar("Noise seed", ImGuiDataType_U64, &o.noise_seed);
    changed |= ImGui::Checkbox("Anchor the boundary", &o.preserve_boundary);
    changed |= ImGui::Checkbox("Keep source brush", &o.keep_original_brush);
    if (o.keep_original_brush)
        ImGui::TextWrapped("The original solid remains. Use a positive offset to avoid overlapping its visible face.");
    else
        ImGui::TextWrapped(
            "Creating the surface removes the entire source brush. Other faces of that brush will also be removed.");
    ImGui::TextDisabled("Material %u x %u pixels (from the face material)", o.material_width, o.material_height);
    ImGui::TextDisabled("%llu vertices / %llu triangles", static_cast<unsigned long long>(o.columns + 1) * (o.rows + 1),
                        static_cast<unsigned long long>(o.columns) * o.rows * 2);
    return ImGui::Button("Create editable surface");
}
}
