// Shared hint helpers: every module explains itself with at most 1 muted line or a hover tooltip.
// Text size is the current font (sizes come only from ui_kit.cpp); colour is the theme's dim token.
#pragma once
#include "foundation/ui_drive.hpp"
#include <imgui.h>
#include <imgui_internal.h>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include "engine/ui_kit.hpp"

namespace rsr::ui
{

// 1 muted line. Text wider than the row is cut with an ellipsis and the full text shows on hover.
inline void hint(const char *text)
{
    if (!text || !*text)
        return;
    const char *end = text + std::strlen(text);
    const ImVec2 size = ImGui::CalcTextSize(text, end);
    const float avail = ImGui::GetContentRegionAvail().x;
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(tok().dim));
    if (size.x <= avail || avail <= 0)
    {
        ImGui::TextUnformatted(text, end);
        ImGui::PopStyleColor();
        return;
    }
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const float h = ImGui::GetTextLineHeight();
    ImGui::Dummy({avail, h});
    ImGui::PopStyleColor();
    ImDrawList *dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(pos, {pos.x + avail, pos.y + h}, true);
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(tok().dim));
    ImGui::RenderTextEllipsis(dl, pos, {pos.x + avail, pos.y + h}, pos.x + avail, text, end, &size);
    ImGui::PopStyleColor();
    dl->PopClipRect();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
    {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30.f);
        ImGui::TextUnformatted(text, end);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

inline void hintf(const char *fmt, ...)
{
    char buf[1024];
    va_list ap, retry;
    va_start(ap, fmt);
    va_copy(retry, ap);
    const int needed = std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (needed >= static_cast<int>(sizeof buf))
    {
        // Long text keeps its full content for the hover tooltip instead of being cut at the stack buffer.
        std::string text(static_cast<std::size_t>(needed) + 1, '\0');
        std::vsnprintf(text.data(), text.size(), fmt, retry);
        va_end(retry);
        hint(text.c_str());
        return;
    }
    va_end(retry);
    hint(needed < 0 ? "" : buf);
}

// Tooltip for the previous item (wrapped at 30 em).
inline void item_tooltip(const char *text)
{
    if (ui_drive::active())
        ui_drive::hint(text); // a window script can name the item by its tooltip
    if (!text || !*text || !ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled))
        return;
    ImGui::BeginTooltip();
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30.f);
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}

// "(?)" marker after the previous item; hovering it shows the explanation.
inline void help_tooltip(const char *text)
{
    if (!text || !*text)
        return;
    ImGui::SameLine();
    ImGui::TextDisabled("(?)");
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
    {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30.f);
        ImGui::TextUnformatted(text);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

} // namespace rsr::ui
