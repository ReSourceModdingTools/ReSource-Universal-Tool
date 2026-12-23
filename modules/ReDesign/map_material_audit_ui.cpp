// Original cached scan/selection/repair controls for the existing Surface pane.
#include "formats/map_material_audit.hpp"
#include "engine/map_asset_preview.hpp"
#include "imgui.h"
#include "misc/cpp/imgui_stdlib.h"
#include <algorithm>
#include <stdexcept>

namespace rsr::map
{
namespace
{
struct AuditId
{
    explicit AuditId(int id) { ImGui::PushID(id); }
    ~AuditId() { ImGui::PopID(); }
};
struct Snapshot
{
    std::vector<MaterialAuditProvider> providers;
    MaterialAuditCatalog catalog;
    Snapshot()
    {
        const auto &source = map_assets_catalog();
        for (const auto &item : source)
            if (item.kind == MapAssetKind::Material)
            {
                providers.push_back({item.name, item.package, item.blocker, item.dependency_blocker, item.guid,
                                     item.missing_dependencies, item.ambiguous_dependencies});
            }
        catalog = {map_assets_catalog_revision(), map_assets_have_packages(), map_assets_catalog_ready(), providers};
    }
};
}
MaterialAuditAction draw_map_material_audit_panel(Editor &editor, MapMaterialAuditState &state,
                                                  const std::string &chosen_material)
{
    MaterialAuditAction action = MaterialAuditAction::None;
    bool scan = ImGui::Button("Find missing materials", {-1, 0});
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Faces and terrain slots whose material is missing or unassigned.");
    if (scan)
    {
        try
        {
            Snapshot snapshot;
            MaterialAuditReport report;
            std::string error;
            if (scan_material_audit(editor.document(), editor.revision(), snapshot.catalog, report, error))
            {
                state.report = std::move(report);
                state.selected.clear();
                for (std::size_t i = 0; i < state.report.entries.size(); ++i)
                    if (material_audit_problem(state.report.entries[i].status))
                        state.selected.push_back(i);
                state.scanned = true;
                state.status = "Scan complete. Offline availability is separate from runtime residency.";
            }
            else
            {
                state.scanned = false;
                state.status = "Scan failed: " + error;
            }
        }
        catch (const std::exception &e)
        {
            state.scanned = false;
            state.status = e.what();
        }
    }
    if (!state.scanned)
    {
        if (!state.status.empty())
            ImGui::TextWrapped("%s", state.status.c_str());
        return action;
    }
    bool stale = state.report.document_revision != editor.revision() ||
                 state.report.catalog_revision != map_assets_catalog_revision();
    if (stale)
    {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4{1, .55f, .25f, 1});
        ImGui::TextDisabled("Map changed, scan again");
        ImGui::PopStyleColor();
    }
    if (!map_assets_have_packages())
        ImGui::TextDisabled("Load game packages to check");
    else if (!map_assets_catalog_ready())
        ImGui::TextDisabled("Indexing game packages");
    ImGui::TextWrapped("%zu faces, %zu terrain slots checked", state.report.face_count,
                       state.report.terrain_slot_count);
    ImGui::Checkbox("Show issues only", &state.issues_only);
    for (std::size_t i = 0; i < state.report.entries.size(); ++i)
    {
        const auto &entry = state.report.entries[i];
        if (state.issues_only && !material_audit_problem(entry.status))
            continue;
        AuditId id{int(i)};
        bool checked = std::find(state.selected.begin(), state.selected.end(), i) != state.selected.end();
        if (ImGui::Checkbox("##select-audit-row", &checked))
        {
            if (checked)
                state.selected.push_back(i);
            else
                std::erase(state.selected, i);
        }
        ImGui::SameLine();
        ImGui::TextWrapped("%s", entry.material.empty() ? "(unassigned)" : entry.material.c_str());
        ImGui::TextColored(material_audit_problem(entry.status) ? ImVec4{1, .64f, .3f, 1} : ImVec4{.55f, .75f, .85f, 1},
                           "%s%s", material_audit_status_label(entry.status), entry.decal ? ", decal layer" : "");
        ImGui::TextWrapped("%zu faces, %zu terrain slots. %s", entry.faces.size(), entry.terrain_slots.size(),
                           entry.detail.c_str());
        if (!entry.required_path.empty())
            ImGui::TextWrapped("Required: %s", entry.required_path.c_str());
        ImGui::Separator();
    }
    ImGui::BeginDisabled(stale || state.selected.empty());
    if (ImGui::Button("Select", {-1, 0}))
    {
        std::string error;
        if (select_material_audit(editor, state.report, state.selected, map_assets_catalog_revision(), error))
        {
            state.status = "Selected affected brushes / terrain layers without changing materials.";
            action = MaterialAuditAction::Selected;
        }
        else
            state.status = error;
    }
    ImGui::EndDisabled();
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##audit-replacement", "Replacement material", &state.replacement);
    if (ImGui::Button("Use current material", {-1, 0}))
        state.replacement = chosen_material;

    ImGui::BeginDisabled(stale || state.selected.empty() || state.replacement.empty());
    if (ImGui::Button("Repair checked", {-1, 0}))
    {
        try
        {
            Snapshot snapshot;
            std::string error;
            if (repair_material_audit(editor, state.report, state.selected, state.replacement, snapshot.catalog, error))
            {
                state.status = "Assignments repaired in one undo step. Scan again to refresh results.";
                action = MaterialAuditAction::Repaired;
            }
            else
                state.status = error.empty() ? "Assignments already match; no undo entry created." : error;
        }
        catch (const std::exception &e)
        {
            state.status = e.what();
        }
    }
    ImGui::EndDisabled();
    if (!state.status.empty())
        ImGui::TextWrapped("%s", state.status.c_str());
    return action;
}
}
