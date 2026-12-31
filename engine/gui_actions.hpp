#pragma once
#include "imgui.h"
#include <algorithm>
#include <cmath>

namespace rsr
{
// Icon-only browse actions; names remain available through hover help.
inline bool browse_icon(bool folder, const char *id = nullptr, const char *help = nullptr)
{
    ImGui::PushID(id ? id : folder ? "browse-directory" : "browse-file");
    const bool pressed = ImGui::Button("##browse", {32.f, ImGui::GetFrameHeight()});
    const auto lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
    auto *font = ImGui::GetFont();
    auto *baked = ImGui::GetFontBaked();
    if (const auto *glyph = baked->FindGlyphNoFallback(folder ? 0x1F4C1 : 0x1F4C4))
    {
        // As large as the text, or as the button leaves room for.
        const float whole = ImGui::GetFontSize() / baked->Size;
        const float scale = (std::min)({whole, (hi.x - lo.x) / (glyph->X1 - glyph->X0), (hi.y - lo.y) / (glyph->Y1 - glyph->Y0)});
        const float size = scale * baked->Size;
        // Center visible ink, not the emoji font's asymmetric advance/bearings.
        const ImVec2 position{(lo.x + hi.x - (glyph->X0 + glyph->X1) * scale) * .5f,
                              (lo.y + hi.y - (glyph->Y0 + glyph->Y1) * scale) * .5f};
        const ImVec4 clip{lo.x, lo.y, hi.x, hi.y};
        ImGui::GetWindowDrawList()->AddText(font, size, position, ImGui::GetColorU32(ImGuiCol_Text),
                                            folder ? "📁" : "📄", nullptr, 0, &clip);
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", help ? help : folder ? "Choose a folder" : "Choose a file");
    ImGui::PopID();
    return pressed;
}
// Shared native action sizing: retain explicit full-width/compact controls,
// align automatic actions to a common width and wrap before clipping a row.
inline bool aligned_button(const char *label, ImVec2 size = {})
{
    const auto &style = ImGui::GetStyle();
    const float left = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMin().x;
    const float right = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
    const float span = (std::max)(1.f, right - left);
    if (size.x == 0)
    {
        const float unit = 160.f;
        const float text = ImGui::CalcTextSize(label, nullptr, true).x + style.FramePadding.x * 2;
        const float slots = (std::max)(1.f, std::ceil((text + style.ItemSpacing.x) / (unit + style.ItemSpacing.x)));
        size.x = (std::min)(span, slots * unit + (slots - 1) * style.ItemSpacing.x);
    }
    if (size.y == 0)
        size.y = ImGui::GetFrameHeight();
    const float x = ImGui::GetCursorScreenPos().x;
    if (size.x > 0 && x > left + 1 && x + size.x > right + 1)
        ImGui::NewLine();
    return ImGui::Button(label, size);
}
// High-priority actions use the active workspace accent and a larger hit target.
inline bool primary_button(const char *label, ImVec2 size = {})
{
    auto color = ImGui::GetStyleColorVec4(ImGuiCol_CheckMark);
    auto channel = [](float c) {
        return c <= .04045f ? c / 12.92f : std::pow((c + .055f) / 1.055f, 2.4f);
    };
    const float luminance = .2126f * channel(color.x) + .7152f * channel(color.y) + .0722f * channel(color.z);
    ImVec4 text = luminance > .179f ? ImVec4(.035f, .035f, .045f, 1) : ImVec4(1, 1, 1, 1);
    ImGui::PushStyleColor(ImGuiCol_Button, color);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                          luminance > .179f
                              ? ImVec4(color.x * .82f + .18f, color.y * .82f + .18f, color.z * .82f + .18f, 1)
                              : ImVec4(color.x * .9f, color.y * .9f, color.z * .9f, 1));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(color.x * .84f, color.y * .84f, color.z * .84f, 1));
    ImGui::PushStyleColor(ImGuiCol_Text, text);
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(color.x, color.y, color.z, 1));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.5f);
    size.y = (std::max)(46.f, size.y);
    if (size.x >= 0)
    {
        const float span = ImGui::GetWindowContentRegionMax().x - ImGui::GetWindowContentRegionMin().x;
        size.x = (std::min)(span, (std::max)(220.f, size.x));
    }
    const bool pressed = aligned_button(label, size);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(5);
    return pressed;
}

}
