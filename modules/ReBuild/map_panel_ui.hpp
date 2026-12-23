// Original shared inspector visual hierarchy. No extra scrolling containers.
#pragma once
#include "imgui.h"
#include <algorithm>
namespace rsr::map::panel_ui
{
inline constexpr ImVec4 surface{.27f, .78f, .87f, 1}, terrain{.38f, .79f, .49f, 1}, build{.96f, .66f, .25f, 1},
    nav{.72f, .55f, .96f, 1}, view{.40f, .65f, .97f, 1};
inline ImVec4 shade(ImVec4 c, float alpha)
{
    return {c.x, c.y, c.z, alpha};
}
struct Accent
{
    explicit Accent(ImVec4 c)
    {
        ImGui::PushStyleColor(ImGuiCol_CheckMark, c);
        ImGui::PushStyleColor(ImGuiCol_SliderGrab, c);
        ImGui::PushStyleColor(ImGuiCol_SliderGrabActive,
                              {std::min(c.x + .15f, 1.f), std::min(c.y + .15f, 1.f), std::min(c.z + .15f, 1.f), 1});
        ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, shade(c, .22f));
        ImGui::PushStyleColor(ImGuiCol_FrameBgActive, shade(c, .35f));
    }
    ~Accent() { ImGui::PopStyleColor(5); }
};
inline void heading(const char *title, const char *summary, ImVec4 accent)
{
    const auto p = ImGui::GetCursorScreenPos();
    const float w = std::max(1.f, ImGui::GetContentRegionAvail().x), h = ImGui::GetTextLineHeight() * 2 + 22;
    auto *draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(p, {p.x + w, p.y + h}, ImGui::ColorConvertFloat4ToU32(shade(accent, .12f)), 4);
    draw->AddRectFilled(p, {p.x + 4, p.y + h}, ImGui::ColorConvertFloat4ToU32(accent), 2);
    const auto clip = ImVec4{p.x + 10, p.y, p.x + w - 6, p.y + h};
    draw->AddText(nullptr, ImGui::GetFontSize(), {p.x + 12, p.y + 7}, ImGui::ColorConvertFloat4ToU32(accent), title,
                  nullptr, 0, &clip);
    draw->AddText(nullptr, ImGui::GetFontSize() * .85f, {p.x + 12, p.y + ImGui::GetTextLineHeight() + 11},
                  IM_COL32(178, 194, 207, 255), summary, nullptr, std::max(1.f, w - 24), &clip);
    ImGui::Dummy({w, h});
    ImGui::Spacing();
}
inline bool section(const char *label, ImVec4 accent, bool = true)
{
    ImGui::Spacing();
    ImGui::PushStyleColor(ImGuiCol_Text, accent);
    ImGui::SeparatorText(label);
    ImGui::PopStyleColor();
    return true;
}
inline bool group(const char *label, int = -1, bool = true)
{
    ImGui::Spacing();
    ImGui::SeparatorText(label);
    return true;
}
inline bool action(const char *label, ImVec4 accent, bool selected = false, float width = -1)
{
    ImGui::PushStyleColor(ImGuiCol_Button, shade(accent, selected ? .42f : .20f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, shade(accent, .38f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, shade(accent, .55f));
    ImGui::PushStyleColor(ImGuiCol_Border, shade(accent, selected ? 1.f : .50f));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.f);
    bool clicked = ImGui::Button(label, {width, ImGui::GetFrameHeight() + 8});
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(4);
    return clicked;
}
inline void label(const char *text, const char *tip = nullptr)
{
    ImGui::TextUnformatted(text);
    if (tip && ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", tip);
    ImGui::SetNextItemWidth(-1);
}
}
