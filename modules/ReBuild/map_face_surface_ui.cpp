#include "modules/ReBuild/map_face_surface_ui.hpp"
#include "imgui.h"
#include "modules/ReBuild/map_number_fields.hpp"
#include <limits>
namespace rsr::map
{
bool draw_face_surface_options(FaceSurfaceOptions &o, bool &changed)
{
    changed = false;
    int columns = static_cast<int>(o.columns), rows = static_cast<int>(o.rows);
    const int most = std::numeric_limits<int>::max();
    if (ImGui::DragInt("Squares across", &columns, .25f, 1, most, "%d", ImGuiSliderFlags_AlwaysClamp))
    {
        o.columns = static_cast<unsigned>(columns);
        changed = true;
    }
    ImGui::SetItemTooltip("More squares give finer shapes");
    if (ImGui::DragInt("Squares along", &rows, .25f, 1, most, "%d", ImGuiSliderFlags_AlwaysClamp))
    {
        o.rows = static_cast<unsigned>(rows);
        changed = true;
    }
    ImGui::SetItemTooltip("More squares give finer shapes");
    changed |= ImGui::InputDouble("Lift (u)", &o.normal_offset, 1, 16, "%.1f");
    ImGui::SetItemTooltip("How far the surface stands off the face. Above 0 keeps the face from showing through");
    changed |= ImGui::InputDouble("Bump height (u)", &o.noise_amplitude, 1, 16, "%.1f");
    ImGui::SetItemTooltip("0 keeps it flat");
    ImGui::BeginDisabled(o.noise_amplitude == 0);
    changed |= ImGui::InputDouble("Bump size (u)", &o.noise_scale, 1, 16, "%.1f");
    changed |= ImGui::InputScalar("Bump pattern", ImGuiDataType_U64, &o.noise_seed);
    ImGui::SetItemTooltip("The same number gives the same bumps");
    ImGui::EndDisabled();
    changed |= ImGui::Checkbox("Keep the edge in place", &o.preserve_boundary);
    changed |= ImGui::Checkbox("Keep the brush", &o.keep_original_brush);
    ImGui::SetItemTooltip("Off removes the whole brush, with all its faces");
    return ImGui::Button("Create surface");
}
}
