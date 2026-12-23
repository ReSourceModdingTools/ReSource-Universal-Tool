// Read-only table tinting for RSX; existing tables: r-ex / RSX contributors.
#pragma once
#include <imgui_internal.h>
#include <array>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
namespace TableColors
{
struct Options
{
    bool enabled = true, headers = true, cells = true;
    bool hoverAlignment = true;
    float headerStrength = .30f, cellStrength = .12f;
    std::array<ImVec4, 8> palette = {ImVec4(.40f, .65f, 1, 1),    ImVec4(.55f, .85f, .55f, 1), ImVec4(1, .65f, .35f, 1),
                                     ImVec4(.80f, .55f, 1, 1),    ImVec4(.35f, .85f, .85f, 1), ImVec4(1, .50f, .65f, 1),
                                     ImVec4(.95f, .85f, .40f, 1), ImVec4(.65f, .70f, .85f, 1)};
};
inline Options &Settings()
{
    static Options settings;
    return settings;
}
inline ImVec4 HoverTint()
{
    auto color = ImGui::GetStyle().Colors[ImGuiCol_CheckMark];
    color.w = .25f;
    return color;
}
inline ImU32 LayerTint(ImU32 base, ImU32 tint)
{
    const auto under = ImGui::ColorConvertU32ToFloat4(base);
    auto over = ImGui::ColorConvertU32ToFloat4(tint);
    const float remaining = under.w * (1.f - over.w);
    const float alpha = over.w + remaining;
    if (alpha == 0.f)
        return 0;
    over.x = (over.x * over.w + under.x * remaining) / alpha;
    over.y = (over.y * over.w + under.y * remaining) / alpha;
    over.z = (over.z * over.w + under.z * remaining) / alpha;
    over.w = alpha;
    return ImGui::ColorConvertFloat4ToU32(over);
}
inline void TintRow(bool header = false)
{
    const auto &settings = Settings();
    auto *table = GImGui->CurrentTable;
    if (!settings.enabled || !(header ? settings.headers : settings.cells) || !table || !table->IsInsideRow)
        return;
    auto &cells = table->RowCellData;
    if (cells.size() <= 0 || table->RowCellDataCurrent >= cells.size())
        return;

    // ImGui reserves one background entry per column and only coalesces
    // consecutive writes. Header interactions can already have queued colors.
    auto *const existingEnd = cells.begin() + (table->RowCellDataCurrent + 1);
    for (int column = 0; column < table->ColumnsCount; ++column)
    {
        auto color = settings.palette[column % settings.palette.size()];
        color.w = header ? settings.headerStrength : settings.cellStrength;
        const auto tint = ImGui::ColorConvertFloat4ToU32(color);
        auto *const existing = std::find_if(cells.begin(), existingEnd,
                                            [column](const ImGuiTableCellData &cell) { return cell.Column == column; });
        if (existing != existingEnd)
        {
            const bool last = existing - cells.begin() == table->RowCellDataCurrent;
            existing->BgColor = last ? tint : LayerTint(existing->BgColor, tint);
        }
        else if (table->RowCellDataCurrent + 1 < cells.size())
        {
            ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg, tint, column);
        }
    }
}
inline void HoverRow()
{
    if (!Settings().hoverAlignment || !ImGui::IsWindowHovered())
        return;
    auto table = GImGui->CurrentTable;
    if (!table || !table->IsInsideRow)
        return;
    auto rect = table->InnerClipRect;
    rect.Min.y = std::max(rect.Min.y, table->RowPosY1);
    rect.Max.y = std::min(
        rect.Max.y, std::max(table->RowPosY2, table->InnerWindow->DC.CursorMaxPos.y + ImGui::GetStyle().CellPadding.y));
    // The current clip rect belongs to the last cell, not the whole row.
    // We have already clipped to the table viewport above.
    if (rect.Max.y > rect.Min.y && ImGui::IsMouseHoveringRect(rect.Min, rect.Max, false))
        ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg1, ImGui::ColorConvertFloat4ToU32(HoverTint()));
}
inline void Headers()
{
    ImGui::TableHeadersRow();
    TintRow(true);
}
inline void Register()
{
    if (ImGui::FindSettingsHandler("RSXTableColors"))
        return;
    ImGuiSettingsHandler handler;
    handler.TypeName = "RSXTableColors";
    handler.TypeHash = ImHashStr(handler.TypeName);
    handler.ClearAllFn = [](ImGuiContext *, ImGuiSettingsHandler *) {
        Settings() = Options{};
    };
    handler.ReadOpenFn = [](ImGuiContext *, ImGuiSettingsHandler *, const char *name) -> void * {
        return !strcmp(name, "Settings") ? &Settings() : nullptr;
    };
    handler.ReadLineFn = [](ImGuiContext *, ImGuiSettingsHandler *, void *entry, const char *line) {
        auto &s = *static_cast<Options *>(entry);
        int value = 0, index = 0;
        float r, g, b;
        if (sscanf_s(line, "Enabled=%d", &value) == 1)
            s.enabled = value != 0;
        else if (sscanf_s(line, "Headers=%d", &value) == 1)
            s.headers = value != 0;
        else if (sscanf_s(line, "Cells=%d", &value) == 1)
            s.cells = value != 0;
        else if (sscanf_s(line, "HoverAlignment=%d", &value) == 1)
            s.hoverAlignment = value != 0;
        else if (sscanf_s(line, "HeaderStrength=%f", &r) == 1 && std::isfinite(r))
            s.headerStrength = std::clamp(r, 0.f, 1.f);
        else if (sscanf_s(line, "CellStrength=%f", &r) == 1 && std::isfinite(r))
            s.cellStrength = std::clamp(r, 0.f, 1.f);
        else if (sscanf_s(line, "Color%d=%f,%f,%f", &index, &r, &g, &b) == 4 && index >= 0 &&
                 index < int(s.palette.size()) && std::isfinite(r) && std::isfinite(g) && std::isfinite(b))
            s.palette[index] = ImVec4(std::clamp(r, 0.f, 1.f), std::clamp(g, 0.f, 1.f), std::clamp(b, 0.f, 1.f), 1);
    };
    handler.WriteAllFn = [](ImGuiContext *, ImGuiSettingsHandler *, ImGuiTextBuffer *out) {
        const auto &s = Settings();
        out->appendf(
            "[RSXTableColors][Settings]\nEnabled=%d\nHeaders=%d\nCells=%d\nHeaderStrength=%.6f\nCellStrength=%.6f\n",
            s.enabled, s.headers, s.cells, s.headerStrength, s.cellStrength);
        out->appendf("HoverAlignment=%d\n", s.hoverAlignment);
        for (int i = 0; i < int(s.palette.size()); ++i)
        {
            const auto c = s.palette[i];
            out->appendf("Color%d=%.6f,%.6f,%.6f\n", i, c.x, c.y, c.z);
        }
        out->append("\n");
    };
    ImGui::AddSettingsHandler(&handler);
}
inline void DrawSettings()
{
    if (!ImGui::CollapsingHeader("Table column colors"))
        return;
    auto &s = Settings();
    bool changed = ImGui::Checkbox("Enable column colors", &s.enabled);
    changed |= ImGui::Checkbox("Highlight hovered row", &s.hoverAlignment);
    ImGui::BeginDisabled(!s.enabled);
    changed |= ImGui::Checkbox("Tint column headers", &s.headers);
    changed |= ImGui::Checkbox("Tint data cells", &s.cells);
    changed |= ImGui::SliderFloat("Header tint strength", &s.headerStrength, 0, 1, "%.2f");
    changed |= ImGui::SliderFloat("Cell tint strength", &s.cellStrength, 0, 1, "%.2f");
    for (int i = 0; i < int(s.palette.size()); ++i)
    {
        char label[32];
        snprintf(label, sizeof(label), "Column %d", i + 1);
        changed |= ImGui::ColorEdit3(label, &s.palette[i].x);
    }
    ImGui::EndDisabled();
    ImGui::TextWrapped("Applies to datatables and settings-layout tables. The palette repeats after eight columns; "
                       "colors follow columns when reordered.");
    if (ImGui::Button("Reset column colors"))
    {
        s = Options{};
        changed = true;
    }
    if (changed)
        ImGui::MarkIniSettingsDirty();
}
}
