// Original existing-water inspector. No unsupported fluid runtime fields.
#include "modules/ReBuild/map_water_edit_ui.hpp"
#include "imgui.h"
#include "modules/ReBuild/map_number_fields.hpp"
#include "misc/cpp/imgui_stdlib.h"
#include <cmath>
#include <stdexcept>
namespace rsr::map
{
namespace
{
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
bool vector(const char *label, const char *id, Vec3 &p)
{
    ImGui::TextWrapped("%s", label);
    ImGui::SetNextItemWidth(-1);
    double values[] = {p.x, p.y, p.z};
    if (!ImGui::InputScalarN(id, ImGuiDataType_Double, values, 3, nullptr, nullptr, "%.9g"))
        return false;
    p = {values[0], values[1], values[2]};
    return true;
}
void load(Editor &editor, MapWaterEditPanelState &s)
{
    if (editor.selection().size() != 1)
    {
        s.status = "Select exactly one water entity or its box brush, then load it.";
        return;
    }
    WaterVolumeInspection inspected;
    std::string error;
    if (!inspect_water_volume(editor.document(), editor.selection().front(), inspected, error))
    {
        s.status = error;
        return;
    }
    s.inspected = std::move(inspected);
    s.bounds = s.inspected.bounds;
    s.material = s.inspected.material;
    s.revision = editor.revision();
    s.loaded = true;
    s.dirty = false;
    s.confirm_load = false;
    s.status = "Loaded water bounds and material. Draft edits need Update to change the map.";
}
}
MapWaterEditPanelAction draw_map_water_edit_panel(Editor &editor, MapWaterEditPanelState &s, bool can_edit,
                                                  std::string_view selected_material)
{
    ImGui::PushID("existing-water-volume");
    struct Pop
    {
        ~Pop() { ImGui::PopID(); }
    } pop;
    MapWaterEditPanelAction action = MapWaterEditPanelAction::None;
    if (!ImGui::CollapsingHeader("Edit existing water volume", ImGuiTreeNodeFlags_DefaultOpen))
        return action;
    ImGui::TextWrapped(
        "Select a water volume in the scene or Scene Outline, load its settings, then update the draft below.");
    ImGui::BeginDisabled(!can_edit);
    if (ImGui::Button("Load selected water", {-1, 0}))
    {
        if (s.dirty)
            s.confirm_load = true;
        else
            load(editor, s);
    }
    ImGui::EndDisabled();
    help(
        "Loads an axis-aligned resource_water_volume without moving it. Its sole box brush may also be selected. "
        "Reload after external document edits.");
    if (s.confirm_load)
    {
        ImGui::TextColored({1, .72f, .3f, 1}, "Replace unapplied draft changes?");
        ImGui::BeginDisabled(!can_edit);
        if (ImGui::Button("Discard draft and load", {-1, 0}))
            load(editor, s);
        ImGui::EndDisabled();
        if (ImGui::Button("Keep draft", {-1, 0}))
            s.confirm_load = false;
    }
    if (!s.loaded)
    {
        if (!s.status.empty())
            ImGui::TextWrapped("%s", s.status.c_str());
        return action;
    }
    const bool stale = s.revision != editor.revision();
    const bool matching_selection =
        editor.selection().size() == 1 &&
        (editor.selection().front() == s.inspected.entity || editor.selection().front() == s.inspected.brush);
    ImGui::TextWrapped("Water entity: %llu", static_cast<unsigned long long>(s.inspected.entity));
    if (stale)
        ImGui::TextColored({1, .72f, .3f, 1}, "Map changed. Load the volume again before updating.");
    else if (!matching_selection)
        ImGui::TextWrapped("Select this loaded water volume again, or load your current selection before updating.");
    s.dirty |= vector("Minimum X / Y / bottom Z", "##minimum", s.bounds.minimum);
    s.dirty |= vector("Maximum X / Y / surface Z", "##maximum", s.bounds.maximum);
    double depth = s.bounds.maximum.z - s.bounds.minimum.z;
    ImGui::TextUnformatted("Depth (surface minus bottom)");
    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputDouble("##depth", &depth, 0, 0, "%.9g"))
    {
        if (std::isfinite(depth) && depth > 0 && depth <= 2e7)
        {
            s.bounds.minimum.z = s.bounds.maximum.z - depth;
            s.dirty = true;
        }
        else
            s.status = "Depth must be positive and finite; the existing bottom was retained.";
    }
    help("Keeps surface Z fixed and changes bottom Z. Native box bounds must remain exactly representable as float32.");
    ImGui::TextUnformatted("Water material surface path");
    ImGui::SetNextItemWidth(-1);
    s.dirty |= ImGui::InputText("##material", &s.material);
    ImGui::BeginDisabled(selected_material.empty());
    if (ImGui::Button("Use selected material for draft", {-1, 0}))
    {
        s.material = std::string(selected_material);
        s.dirty = true;
    }
    ImGui::EndDisabled();
    help(
        "Copies the selected material path. A path alone does not establish a compatible S3 water shader or "
        "dependencies.");
    ImGui::BeginDisabled(!can_edit || stale || !matching_selection || !s.dirty);
    if (ImGui::Button("Update selected water", {-1, 0}))
    {
        std::string error;
        if (edit_water_volume(editor, s.inspected.entity, s.bounds, s.material, s.revision, error))
        {
            s.inspected.bounds = s.bounds;
            s.inspected.material = s.material;
            s.revision = editor.revision();
            s.dirty = false;
            s.confirm_load = false;
            s.status = "Updated water volume in one undo step.";
            action = MapWaterEditPanelAction::Changed;
        }
        else if (error.empty())
        {
            s.dirty = false;
            s.status = "Water values already match; no undo entry created.";
        }
        else
            s.status = error;
    }
    ImGui::EndDisabled();
    help(
        "Updates the loaded entity. Refuses stale edits, rotated/non-box volumes, overlap, invalid materials and "
        "unsupported face flags. IDs, other entity fields and face UVs are retained.");
    if (s.dirty)
        ImGui::TextDisabled("Draft contains unapplied changes.");
    if (!can_edit)
        ImGui::TextWrapped("Finish the active editing gesture before changing the volume.");
    if (!s.status.empty())
        ImGui::TextWrapped("%s", s.status.c_str());
    return action;
}
void test_map_water_edit_ui()
{
    struct Context
    {
        ImGuiContext *old = ImGui::GetCurrentContext();
        ImGuiContext *owned = ImGui::CreateContext();
        ~Context()
        {
            ImGui::DestroyContext(owned);
            ImGui::SetCurrentContext(old);
        }
    } context;
    ImGui::SetCurrentContext(context.owned);
    auto &io = ImGui::GetIO();
    io.IniFilename = io.LogFilename = nullptr;
    io.DisplaySize = {700, 900};
    io.DeltaTime = 1.f / 60;
    unsigned char *pixels{};
    int w{}, h{};
    io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
    Editor editor;
    auto next = editor.document();
    ObjectId id{};
    std::string error;
    if (!make_water_volume(next, {{0, 0, -32}, {128, 128, 0}}, "author/water", id, error) ||
        !editor.apply_document(std::move(next), error))
        throw std::runtime_error(error);
    editor.select(id);
    MapWaterEditPanelState s;
    load(editor, s);
    if (!s.loaded || s.inspected.entity != id || s.dirty)
        throw std::runtime_error("Water editor did not load selected volume");
    const auto revision = editor.revision();
    for (float width : {240.f, 600.f})
        for (bool enabled : {false, true})
        {
            io.DisplaySize = {width, 900};
            ImGui::NewFrame();
            ImGui::SetNextWindowPos({0, 0});
            ImGui::SetNextWindowSize(io.DisplaySize);
            ImGui::Begin("Water editing fixture", nullptr,
                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDecoration);
            if (draw_map_water_edit_panel(editor, s, enabled, "author/other") != MapWaterEditPanelAction::None)
                throw std::runtime_error("Idle water panel changed document");
            ImGui::End();
            ImGui::Render();
            if (!ImGui::GetDrawData() || !ImGui::GetDrawData()->TotalVtxCount || editor.revision() != revision)
                throw std::runtime_error("Water inspector layout failed or changed source");
        }
    editor.clear_selection();
    load(editor, s);
    if (!s.loaded || s.inspected.entity != id || s.status.find("exactly one") == std::string::npos)
        throw std::runtime_error("Invalid selection discarded loaded water draft");
}
}
