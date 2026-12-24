// Grapple and climb checkboxes for the Surface pane.
#include "modules/ReBuild/map_gameplay_surface_ui.hpp"
#include "modules/ReBuild/map_face_smoothing.hpp"
#include <bit>
#include "imgui.h"
#include "modules/ReBuild/map_number_fields.hpp"
#include "imgui_internal.h"
#include <unordered_set>
namespace rsr::map
{
namespace
{
// Reads the same targets an edit would write: the picked face, else selected brush faces and solid terrain.
void read_target(const Editor &editor, GameplaySurfacePanelState &state, const std::optional<FaceRef> &face)
{
    const bool same_face = face.has_value() == state.face.has_value() &&
                           (!face || (face->brush_id == state.face->brush_id && face->face_index == state.face->face_index));
    if (state.source == &editor && state.revision == editor.revision() && same_face &&
        state.selection == editor.selection())
        return;
    state.source = &editor;
    state.revision = editor.revision();
    state.selection = editor.selection();
    state.face = face;
    state.status.clear();
    int shading = 0;
    auto shade = [&](const Face &f) { shading |= !f.smoothing ? 1 : *f.smoothing ? 4 : 2; };
    int grapple = 0, climb = 0; // bit 1 = an allowing target seen, bit 2 = a blocking one
    auto add = [&](GameplayContents contents) {
        grapple |= (contents & GameplayContents::NoGrapple) == GameplayContents::None ? 1 : 2;
        climb |= (contents & GameplayContents::NoClimb) == GameplayContents::None ? 1 : 2;
    };
    const std::unordered_set<ObjectId> wanted(state.selection.begin(), state.selection.end());
    for (const auto &e : editor.document().entities)
        for (const auto &b : e.brushes)
            if (face)
            {
                if (b.id == face->brush_id && face->face_index < b.faces.size())
                {
                    add(b.faces[face->face_index].gameplay_contents);
                    shade(b.faces[face->face_index]);
                }
            }
            else if (wanted.contains(b.id))
                for (const auto &f : b.faces)
                {
                    add(f.gameplay_contents);
                    shade(f);
                }
    if (!face)
        for (const auto &t : editor.document().terrains)
            if (t.kind == TerrainMeshKind::Surface && wanted.contains(t.id))
                for (const auto &triangle : t.triangles)
                    add(triangle.gameplay_contents);
    state.grapple = grapple;
    state.climb = climb;
    state.shading = shading;
}
}
bool draw_gameplay_surface_panel(Editor &editor, GameplaySurfacePanelState &state, bool can_edit,
                                 std::optional<FaceRef> face, std::uint64_t face_revision)
{
    // Checked = allowed. A click applies at once to the picked face, else the selection; mixed becomes allowed.
    read_target(editor, state, face);
    ImGui::PushID("gameplay-surface-contents");
    bool changed = false;
    auto apply = [&](GameplayContents bit, bool block) {
        GameplayContentsEdit edit;
        edit.write_mask = bit;
        if (block)
            edit.values = bit;
        std::string error;
        changed = face ? assign_face_gameplay_contents(editor, std::span<const FaceRef>(&*face, 1), face_revision, edit,
                                                       state.stats, error)
                       : assign_gameplay_contents(editor, edit, state.stats, error);
        state.status = changed || error.empty() ? std::string{} : error;
    };
    auto box = [&](const char *name, int &mode, GameplayContents bit, const char *tip) {
        const bool usable = can_edit && mode != 0;
        bool allowed = mode == 1;
        ImGui::BeginDisabled(!usable);
        ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, mode == 3);
        if (ImGui::Checkbox(name, &allowed))
        {
            apply(bit, !allowed);
            if (changed)
                mode = allowed ? 1 : 2;
        }
        ImGui::PopItemFlag();
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", mode == 0 ? "Select brushes or solid terrain, or pick a face" : tip);
    };
    box("Grapple", state.grapple, GameplayContents::NoGrapple, "Checked: players can grapple this surface");
    const auto &style = ImGui::GetStyle();
    ImGui::SameLine(0, style.ItemSpacing.x * 3);
    if (ImGui::GetContentRegionAvail().x <
        ImGui::GetFrameHeight() + style.ItemInnerSpacing.x + ImGui::CalcTextSize("Climb").x)
        ImGui::NewLine();
    box("Climb", state.climb, GameplayContents::NoClimb, "Checked: players can climb this surface");
    {
        // Shading across the edges of the target faces.
        static constexpr const char *names[]{"Automatic shading", "Hard edges", "Smooth shading"};
        static constexpr const char *tips[]{"Smooth on curves, hard at corners", "Every edge stays hard",
                                            "Smooth into neighbor faces that are also smooth"};
        const bool one = std::has_single_bit(unsigned(state.shading));
        const int current = one ? std::countr_zero(unsigned(state.shading)) : -1;
        ImGui::BeginDisabled(!can_edit || !state.shading);
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##shading", current >= 0 ? names[current] : state.shading ? "Mixed shading" : names[0]))
        {
            for (int i = 0; i < 3; ++i)
            {
                if (ImGui::Selectable(names[i], i == current) && i != current)
                {
                    std::string error;
                    const auto value = i == 0 ? std::optional<std::uint32_t>{} : std::optional<std::uint32_t>(i - 1);
                    const auto targets = face ? std::span<const FaceRef>(&*face, 1) : std::span<const FaceRef>{};
                    if (assign_face_smoothing(editor, targets, face_revision, value, error))
                        changed = true;
                    state.status = error;
                }
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("%s", tips[i]);
            }
            ImGui::EndCombo();
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", state.shading ? "How light runs across the edges of these faces"
                                                  : "Select brushes, or pick a face");
    }
    if (!state.status.empty())
        ImGui::TextColored({1, .72f, .28f, 1}, "%s", state.status.c_str());
    ImGui::PopID();
    return changed;
}
}
