#pragma once
#include "imgui.h"
#include <cmath>
namespace rsr
{
inline ImVec4 mix_tool_color(ImVec4 a, ImVec4 b, float t)
{
    return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w};
}
inline ImVec4 readable_tool_accent(ImVec4 accent)
{
    auto bg = ImGui::GetStyleColorVec4(ImGuiCol_WindowBg);
    if (bg.x * .2126f + bg.y * .7152f + bg.z * .0722f > .5f)
    {
        accent.x *= .58f;
        accent.y *= .58f;
        accent.z *= .58f;
    }
    return accent;
}
// Frame-local style scope: all native child windows and popups inherit the tool color.
// Pop restores the global palette exactly, so changing tools cannot leak a theme.
class ToolColorScope
{
    int count_ = 0;

  public:
    explicit ToolColorScope(ImVec4 color, bool enabled = true)
    {
        if (!enabled)
            return;
        // Copy only the 3 source colors (none is pushed below) instead of the whole style.
        const ImVec4 neutral = ImGui::GetStyleColorVec4(ImGuiCol_FrameBg);
        const ImVec4 text = ImGui::GetStyleColorVec4(ImGuiCol_Text);
        const ImVec4 childBg = ImGui::GetStyleColorVec4(ImGuiCol_ChildBg);
        color = readable_tool_accent(color);
        auto set = [&](ImGuiCol slot, ImVec4 value) {
            ImGui::PushStyleColor(slot, value);
            ++count_;
        };
        // Keep every large surface neutral. Tool identity belongs to accents, not washes.
        auto highlight = [&](float amount) { return mix_tool_color(neutral, text, amount); };
        set(ImGuiCol_FrameBgHovered, highlight(.10f));
        set(ImGuiCol_FrameBgActive, highlight(.17f));
        set(ImGuiCol_ButtonHovered, highlight(.13f));
        set(ImGuiCol_ButtonActive, highlight(.22f));
        set(ImGuiCol_Header, neutral);
        set(ImGuiCol_HeaderHovered, highlight(.12f));
        set(ImGuiCol_HeaderActive, highlight(.20f));
        set(ImGuiCol_Tab, childBg);
        set(ImGuiCol_TabSelected, highlight(.08f));
        set(ImGuiCol_TabHovered, highlight(.16f));
        set(ImGuiCol_TabDimmedSelected, neutral);
        set(ImGuiCol_TabSelectedOverline, color);
        set(ImGuiCol_TabDimmedSelectedOverline, color);
        set(ImGuiCol_CheckMark, color);
        set(ImGuiCol_SliderGrab, color);
        set(ImGuiCol_SliderGrabActive, color);
        set(ImGuiCol_SeparatorHovered, color);
        set(ImGuiCol_SeparatorActive, color);
        set(ImGuiCol_TableHeaderBg, neutral);
        set(ImGuiCol_ScrollbarGrabHovered, highlight(.22f));
        set(ImGuiCol_ScrollbarGrabActive, color);
        set(ImGuiCol_ResizeGripHovered, color);
        set(ImGuiCol_ResizeGripActive, color);
        set(ImGuiCol_NavCursor, color);
        auto selection = color;
        selection.w = .25f;
        set(ImGuiCol_TextSelectedBg, selection);
    }
    ~ToolColorScope()
    {
        if (count_)
            ImGui::PopStyleColor(count_);
    }
    ToolColorScope(const ToolColorScope &) = delete;
    ToolColorScope &operator=(const ToolColorScope &) = delete;
};
}
