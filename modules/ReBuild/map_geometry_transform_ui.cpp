// Original numerical transform panel; edits use the shared atomic backend.
#include "modules/ReBuild/map_geometry_transform_ui.hpp"
#include "modules/ReBuild/map_move_targets.hpp"
#include "imgui.h"
#include "modules/ReBuild/map_number_fields.hpp"
#include <algorithm>
#include <exception>
#include <numeric>
#include <unordered_set>

namespace rsr::map
{
namespace
{
struct Scope
{
    Scope() { ImGui::PushID("geometry-numerical-transform"); }
    ~Scope() { ImGui::PopID(); }
};
void vector_inputs(const char *label, Vec3 &value)
{
    ImGui::TextWrapped("%s", label);
    ImGui::PushID(label);
    double *fields[] = {&value.x, &value.y, &value.z};
    const char *axes[] = {"X", "Y", "Z"};
    for (int i = 0; i < 3; ++i)
    {
        ImGui::PushID(i);
        ImGui::TextUnformatted(axes[i]);
        ImGui::SameLine();
        ImGui::SetNextItemWidth((std::max)(1.f, ImGui::GetContentRegionAvail().x));
        ImGui::InputDouble("##value", fields[i], 0, 0, "%.6g");
        ImGui::PopID();
    }
    ImGui::PopID();
}
bool capture_center(Editor &editor, GeometryTransformPanelState &state)
{
    try
    {
        if (editor.selection().empty())
        {
            state.status = "Select brushes, mesh layers or entities.";
            return false;
        }
        MoveSnapBounds bounds;
        std::vector<MoveSnapBounds> targets;
        std::vector<ObjectId> excluded;
        std::string error;
        if (!collect_move_targets(editor.document(), editor.selection(), bounds, targets, excluded, error))
        {
            state.status = "Cannot capture selection center: " + error;
            return false;
        }
        std::vector<ObjectId> selection = editor.selection();
        const Vec3 center{std::midpoint(bounds.minimum.x, bounds.maximum.x),
                          std::midpoint(bounds.minimum.y, bounds.maximum.y),
                          std::midpoint(bounds.minimum.z, bounds.maximum.z)};
        state.center_selection.swap(selection);
        state.selection_center = center;
        state.center_revision = editor.revision();
        state.center_ready = true;
        state.status =
            "Selection center captured. Apply uses this pivot while this selection and revision remain current.";
        return true;
    }
    catch (const std::exception &)
    {
        state.status = "Insufficient resources to capture the selection center.";
        return false;
    }
}
}
GeometryTransformPanelAction draw_geometry_transform_panel(Editor &editor, GeometryTransformPanelState &state,
                                                           bool can_edit)
{
    Scope scope;
    ImGui::SeparatorText("Numerical transforms");
    ImGui::TextWrapped(
        "Rotate or scale selected brushes, meshes, groups and entities with one undo step. Entities without brushes "
        "or a model scale only change position; model scale is uniform.");
    vector_inputs("Rotation XYZ (degrees)", state.options.rotation_degrees);
    ImGui::Spacing();
    {
        // One factor for every axis (keeps proportions); the XYZ rows below set axes on their own.
        auto &k = state.options.scale;
        double all = k.x == k.y && k.x == k.z ? k.x : 0;
        ImGui::TextWrapped("Scale all axes (positive factor)");
        ImGui::SetNextItemWidth((std::max)(1.f, ImGui::GetContentRegionAvail().x));
        if (ImGui::InputDouble("##scale-all", &all, 0, 0, all > 0 ? "%.6g" : "mixed") && all > 0)
            k = {all, all, all};
    }
    vector_inputs("Scale per axis (positive factors)", state.options.scale);
    ImGui::TextWrapped(
        "Scale first, then rotate around world X, Y and Z. Use positive scale factors; 1 leaves an axis unchanged.");
    ImGui::SeparatorText("Pivot");
    const char *modes[] = {"Selection center", "World origin", "Custom coordinates"};
    int mode = static_cast<int>(state.pivot_mode);
    if (mode < 0 || mode > 2)
    {
        mode = 0;
        state.pivot_mode = GeometryTransformPivotMode::SelectionCenter;
    }
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##pivot-mode", modes[mode]))
    {
        for (int i = 0; i < 3; ++i)
            if (ImGui::Selectable(modes[i], mode == i))
                state.pivot_mode = static_cast<GeometryTransformPivotMode>(i);
        ImGui::EndCombo();
    }
    bool center_current = state.center_ready && state.center_revision == editor.revision() &&
                          state.center_selection == editor.selection();
    Vec3 pivot{};
    if (state.pivot_mode == GeometryTransformPivotMode::SelectionCenter)
    {
        ImGui::BeginDisabled(!can_edit);
        if (ImGui::Button("Use selection center", {-1, 0}))
            center_current = capture_center(editor, state);
        ImGui::EndDisabled();
        pivot = state.selection_center;
        if (!center_current)
            ImGui::TextWrapped(
                "Capture the center of the current selection before applying. Changing the selection or document "
                "requires a new capture.");
        if (state.center_ready)
            ImGui::TextWrapped("Captured pivot: X %.6g, Y %.6g, Z %.6g", pivot.x, pivot.y, pivot.z);
    }
    else if (state.pivot_mode == GeometryTransformPivotMode::Custom)
    {
        vector_inputs("Pivot coordinates (world units)", state.options.pivot);
        pivot = state.options.pivot;
    }
    else
        ImGui::TextWrapped("Pivot: X 0, Y 0, Z 0");
    ImGui::Spacing();
    const bool enabled = can_edit && !editor.selection().empty() &&
                         (state.pivot_mode != GeometryTransformPivotMode::SelectionCenter || center_current);
    GeometryTransformPanelAction action = GeometryTransformPanelAction::None;
    ImGui::BeginDisabled(!enabled);
    if (ImGui::Button("Apply transform", {-1, 0}))
    {
        auto options = state.options;
        options.pivot = pivot;
        std::string error;
        if (transform_selected_geometry(editor, options, state.stats, error))
        {
            state.status = transform_summary(state.stats);
            action = GeometryTransformPanelAction::Changed;
        }
        else
            state.status = error.empty() ? "No geometry changed." : "Transform refused: " + error;
    }
    ImGui::EndDisabled();
    if (!can_edit)
        ImGui::TextWrapped("Finish the active edit before applying a transform.");
    if (!state.status.empty())
        ImGui::TextWrapped("%s", state.status.c_str());
    if (state.stats.changed_brushes || state.stats.changed_meshes)
        ImGui::TextWrapped("Last transform: %zu brushes, %zu meshes, %zu moved points.", state.stats.changed_brushes,
                           state.stats.changed_meshes, state.stats.changed_points);
    ImGui::TextWrapped(
        "Materials, UV fields and object IDs are retained. Brush projection fields remain in world space; this does "
        "not lock texture pixels to transformed faces.");
    return action;
}
}
