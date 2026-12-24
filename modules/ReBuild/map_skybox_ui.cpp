// Original width-fitting sky-camera authoring and explicit editor-preview panel.
#include "modules/ReBuild/map_skybox_ui.hpp"
#include "imgui.h"
#include "modules/ReBuild/map_number_fields.hpp"
#include "misc/cpp/imgui_stdlib.h"
#include <string>
namespace rsr::map
{
namespace
{
struct ScopedId
{
    explicit ScopedId(const char *label) { ImGui::PushID(label); }
    ~ScopedId() { ImGui::PopID(); }
};
struct Disabled
{
    explicit Disabled(bool disabled) { ImGui::BeginDisabled(disabled); }
    ~Disabled() { ImGui::EndDisabled(); }
};
struct Popup
{
    bool active{};
    ~Popup()
    {
        if (active)
            ImGui::EndPopup();
    }
};
void help(const char *text)
{
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
    {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 24);
        ImGui::TextUnformatted(text);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}
bool value(const char *label, const char *id, double &n)
{
    ImGui::TextWrapped("%s", label);
    ImGui::SetNextItemWidth(-1);
    return ImGui::InputDouble(id, &n, 0, 0, "%.9g");
}
bool vector(const char *label, const char *id, Vec3 &p)
{
    ScopedId scope(id);
    ImGui::TextWrapped("%s", label);
    double v[] = {p.x, p.y, p.z};
    ImGui::SetNextItemWidth(-1);
    if (!ImGui::InputScalarN("##xyz", ImGuiDataType_Double, v, 3, nullptr, nullptr, "%.9g"))
        return false;
    p = {v[0], v[1], v[2]};
    return true;
}
bool text(const char *label, const char *id, std::string &value)
{
    ImGui::TextWrapped("%s", label);
    ImGui::SetNextItemWidth(-1);
    return ImGui::InputText(id, &value);
}
void inspect(Editor &editor, MapSkyboxPanelState &s)
{
    SkyCameraInspection camera;
    std::string error;
    if (!inspect_sky_camera(editor.document(), camera, error))
    {
        s.status = error;
        return;
    }
    s.draft = std::move(camera.draft);
    s.inspected_id = camera.entity_id;
    s.inspected_revision = editor.revision();
    s.scale_alias_warning = camera.conflicting_scale_aliases;
    s.dirty = false;
    s.status = "Loaded native sky-camera settings. No map data changed.";
}
}
MapSkyboxPanelAction draw_map_skybox_panel(Editor &editor, MapSkyboxPanelState &s, Vec3 camera, bool can_edit)
{
    ScopedId scope("sky-camera-authoring");
    MapSkyboxPanelAction action = MapSkyboxPanelAction::None;
    ImGui::TextColored({.40f, .77f, .98f, 1}, "Sky camera");
    ImGui::TextWrapped(
        "Author camera and fog settings for a projected 3D skybox. This is separate from placing a vista model.");
    ImGui::TextColored({1.f, .72f, .30f, 1}, "Editor projection preview");
    ImGui::TextWrapped(
        "Preview an explicit set of sky objects behind the world, using the map camera's scale and parallax. Native "
        "sky-cell compilation and camera fog preview remain incomplete.");
    if (ImGui::CollapsingHeader("Projected sky preview", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::TextWrapped(
            "1. Add or update the map camera. 2. Select the miniature sky brushes, surface meshes or vista models. 3. "
            "Capture the selection below.");
        {
            Disabled disabled(!can_edit);
            if (ImGui::Button("Preview selected objects as sky", {-1, 0}))
            {
                std::string error;
                SkyPreviewSelection next;
                if (capture_sky_preview_selection(editor, editor.selection(), next, error))
                {
                    s.preview = std::move(next);
                    s.preview_enabled = true;
                    ++s.preview_serial;
                    s.status = "Sky preview set captured. This changes neither map data nor compilation.";
                }
                else
                    s.status = error;
            }
        }
        help("Uses the actual map camera, not unapplied draft values. Sky objects render in a separate GPU pass behind "
             "world geometry. Membership is session-only and pauses after a map edit; recapture to resume.");
        {
            Disabled disabled(s.preview.objects.empty());
            if (ImGui::Checkbox("Show projected sky preview", &s.preview_enabled))
                ++s.preview_serial;
        }
        if (!s.preview.objects.empty())
        {
            ImGui::TextWrapped("%zu sky objects captured", s.preview.objects.size());
            if (s.preview.revision != editor.revision())
                ImGui::TextColored({1, .72f, .3f, 1}, "Preview paused: map changed. Capture again.");
            if (ImGui::Button("Clear sky preview set", {-1, 0}))
            {
                s.preview = {};
                s.preview_enabled = false;
                ++s.preview_serial;
            }
        }
    }
    if (ImGui::CollapsingHeader("Saved projected sky region", ImGuiTreeNodeFlags_DefaultOpen))
    {
        const auto saved_count = editor.document().projected_sky.objects.size();
        ImGui::TextWrapped(
            "Save explicit miniature sky membership with this .rmap project. Assignment is undoable and follows object "
            "IDs through edits. Map builds support an experimental separate sky cell for explicit noncolliding "
            "prop_static members with exact provider bounds. Brush/terrain miniatures remain preview-only; in-game sky "
            "rendering is unvalidated.");
        ImGui::TextWrapped("%zu saved sky objects", saved_count);
        {
            Disabled disabled(!can_edit);
            if (ImGui::Button("Assign selected objects to saved sky region", {-1, 0}))
            {
                std::string error;
                if (assign_projected_sky_selection(editor, editor.selection(), editor.revision(), error))
                {
                    s.status =
                        "Saved sky membership in one undo step. Native projected compilation remains unavailable.";
                    action = MapSkyboxPanelAction::Changed;
                }
                else
                    s.status = error.empty() ? "Selected objects already match the saved sky region." : error;
            }
        }
        help("Uses the map's sole sky camera and expands selected brush entities into individual brush IDs. "
             "Trigger/fluid/camera markers and decals are refused. Save .rmap to retain membership.");
        {
            Disabled disabled(editor.document().projected_sky.objects.empty());
            if (ImGui::Button("Preview saved sky region", {-1, 0}))
            {
                std::string error;
                SkyPreviewSelection next;
                if (load_projected_sky_preview(editor, next, error))
                {
                    s.preview = std::move(next);
                    s.preview_enabled = true;
                    ++s.preview_serial;
                    s.status = "Loaded saved membership into the current revision's editor preview.";
                }
                else
                    s.status = error;
            }
        }
        {
            Disabled disabled(!can_edit || editor.document().projected_sky.objects.empty());
            if (ImGui::Button("Clear saved sky assignment", {-1, 0}))
            {
                std::string error;
                if (clear_projected_sky_selection(editor, editor.revision(), error))
                {
                    s.status = "Cleared saved sky membership. Geometry remains in the map as ordinary objects.";
                    action = MapSkyboxPanelAction::Changed;
                }
                else
                    s.status = error;
            }
        }
        help("One undo clears authoring membership only. It does not delete or relocate miniature geometry; ordinary "
             "compilation will include that geometry again.");
    }
    if (ImGui::Button("Inspect map camera", {-1, 0}))
    {
        if (s.dirty)
        {
            s.confirm_inspect = true;
            ImGui::OpenPopup("Discard draft changes?");
        }
        else
            inspect(editor, s);
    }
    help("Read the map's sole sky_camera without editing the document. Multiple cameras and unsupported fields are "
         "refused rather than guessed or discarded.");
    Popup popup;
    popup.active = ImGui::BeginPopupModal("Discard draft changes?", nullptr, ImGuiWindowFlags_AlwaysAutoResize);
    if (popup.active)
    {
        ImGui::TextWrapped("Replace unsaved draft values with the map camera's current settings?");
        if (ImGui::Button("Discard and inspect"))
        {
            inspect(editor, s);
            s.confirm_inspect = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Keep draft"))
        {
            s.confirm_inspect = false;
            ImGui::CloseCurrentPopup();
        }
    }
    // End the modal before drawing parent-window controls.
    if (popup.active)
    {
        ImGui::EndPopup();
        popup.active = false;
    }
    const bool stale = s.inspected_id && s.inspected_revision != editor.revision();
    if (s.inspected_id)
    {
        ImGui::TextWrapped("Camera object: %llu", static_cast<unsigned long long>(s.inspected_id));
        if (stale)
            ImGui::TextWrapped("The map changed. Inspect its camera again before selecting or updating it.");
    }
    if (s.scale_alias_warning)
        ImGui::TextWrapped(
            "Imported scale and skyscale differed. Native assignment order chose the last value; Update writes only "
            "skyscale.");
    if (s.dirty)
        ImGui::TextDisabled("Draft contains unapplied changes.");
    {
        Disabled disabled(stale || !s.inspected_id);
        if (ImGui::Button("Select and frame camera", {-1, 0}))
        {
            std::string error;
            const ObjectId id = s.inspected_id;
            if (editor.select_many(std::span<const ObjectId>(&id, 1), error))
            {
                action = MapSkyboxPanelAction::Selected;
                s.status = "Selected sky camera. Draft values are unchanged.";
            }
            else
                s.status = error;
        }
    }
    help("Select the inspected point entity and ask the editor to frame it. Does not move the camera entity or enable "
         "sky projection.");
    auto &d = s.draft;
    if (ImGui::CollapsingHeader("Camera placement", ImGuiTreeNodeFlags_DefaultOpen))
    {
        s.dirty |= vector("Origin (X / Y / Z)", "origin", d.origin);
        if (ImGui::Button("Use editor view position", {-1, 0}))
        {
            d.origin = camera;
            s.dirty = true;
        }
        help("Copy the editor camera's world position into this draft. Click Add or Update to change map data.");
        ImGui::TextWrapped("Sky scale ratio (world : sky)");
        ImGui::SetNextItemWidth(-1);
        s.dirty |= ImGui::InputScalar("##sky-scale", ImGuiDataType_U32, &d.sky_scale);
        help("Native integer skyscale; 1000 means one world unit is .001 sky-space units. This is not a vista model's "
             "scale.");
        s.dirty |= text("Camera name", "##targetname", d.targetname);
        s.dirty |= vector("Entity angles (degrees)", "angles", d.angles);
        ImGui::TextWrapped(
            "Entity angles are retained camera data; arbitrary sky-geometry rotation is not established.");
    }
    if (ImGui::CollapsingHeader("Fog source", ImGuiTreeNodeFlags_DefaultOpen))
    {
        s.dirty |= ImGui::Checkbox("Use world fog", &d.use_world_fog);
        s.dirty |= ImGui::Checkbox("Enable camera fog", &d.fog_enabled);
        s.dirty |= ImGui::Checkbox("Use entity angles for fog", &d.use_angles);
        s.dirty |= vector("Fog direction angles", "fog-angles", d.fog_angles);
    }
    if (ImGui::CollapsingHeader("Fog colors"))
    {
        s.dirty |= vector("Distance color (R / G / B, 0..255)", "distance-color", d.fog_color);
        s.dirty |= value("Distance color strength", "##distance-strength", d.fog_color_strength);
        s.dirty |= vector("Directional color (R / G / B, 0..255)", "direction-color", d.fog_direction_color);
        s.dirty |= value("Directional color strength", "##direction-strength", d.fog_direction_strength);
        s.dirty |= value("HDR color scale", "##hdr", d.fog_hdr_scale);
    }
    if (ImGui::CollapsingHeader("Fog range and density"))
    {
        s.dirty |= value("Bottom altitude", "##bottom", d.fog_bottom);
        s.dirty |= value("Top altitude", "##top", d.fog_top);
        s.dirty |= value("Half distance at bottom", "##bottom-distance", d.fog_half_distance_bottom);
        s.dirty |= value("Half distance at top", "##top-distance", d.fog_half_distance_top);
        s.dirty |= value("Distance offset", "##offset", d.fog_distance_offset);
        s.dirty |= value("Density scale", "##density", d.fog_density);
        s.dirty |= value("Directional half angle (degrees)", "##half-angle", d.fog_half_angle);
    }
    if (ImGui::CollapsingHeader("Retained metadata"))
    {
        s.dirty |= text("Spawn class (empty or reFog)", "##spawnclass", d.spawnclass);
        s.dirty |= text("Script name (optional)", "##scriptname", d.script_name);
    }
    std::string validation;
    const bool valid = validate_sky_camera_draft(d, validation);
    if (!valid)
        ImGui::TextWrapped("Fix draft: %s", validation.c_str());
    {
        Disabled disabled(!can_edit || !valid || s.inspected_id != 0);
        if (ImGui::Button("Add sky camera to map", {-1, 0}))
        {
            ObjectId id{};
            std::string error;
            if (place_sky_camera(editor, d, editor.revision(), id, error))
            {
                s.inspected_id = id;
                s.inspected_revision = editor.revision();
                s.dirty = false;
                s.scale_alias_warning = false;
                s.status = "Added camera data in one undo step. Projected rendering remains incomplete.";
                action = MapSkyboxPanelAction::Changed;
            }
            else
                s.status = error;
        }
    }
    help("Create one native sky_camera. Refuses an existing camera. Camera data alone is not a complete projected "
         "skybox.");
    {
        Disabled disabled(!can_edit || !valid || !s.inspected_id || stale);
        if (ImGui::Button("Update inspected camera", {-1, 0}))
        {
            std::string error;
            if (edit_sky_camera(editor, s.inspected_id, d, s.inspected_revision, error))
            {
                s.inspected_revision = editor.revision();
                s.dirty = false;
                s.scale_alias_warning = false;
                s.status = "Updated camera data in one undo step.";
                action = MapSkyboxPanelAction::Changed;
            }
            else if (error.empty())
            {
                s.dirty = false;
                s.status = "Camera settings already match; no undo entry created.";
            }
            else
                s.status = error;
        }
    }
    if (!can_edit)
        ImGui::TextWrapped("Finish the active editing gesture before applying camera data.");
    if (!s.status.empty())
        ImGui::TextWrapped("%s", s.status.c_str());
    return action;
}
}
