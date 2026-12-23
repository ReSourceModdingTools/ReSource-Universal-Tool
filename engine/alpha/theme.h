// Local RSX theme editor. Existing UI/style: r-ex, RSX contributors and ImGui.
#pragma once
#include <imgui_internal.h>
#include <array>
#include <vector>
#include <string>
#include <string_view>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <cmath>

namespace RSXTheme
{
using Palette = std::array<ImVec4, ImGuiCol_COUNT>;
struct Colorway
{
    std::string name;
    Palette colors;
};
struct Data
{
    std::vector<Colorway> presets, custom;
    std::string selected = "ReSource ReSearch (Mocha)";
    bool pending = false;
};
inline Data &State()
{
    static Data data;
    return data;
}
inline bool ValidName(std::string_view name)
{
    return !name.empty() && name.find_first_of("[]#\r\n=\t") == name.npos && name.front() != ' ' &&
           name.back() != ' ';
}
inline Colorway *Find(const std::string &name)
{
    auto &s = State();
    for (auto &p : s.presets)
        if (p.name == name)
            return &p;
    for (auto &p : s.custom)
        if (p.name == name)
            return &p;
    return nullptr;
}
inline bool IsPreset(const std::string &name)
{
    for (const auto &p : State().presets)
        if (p.name == name)
            return true;
    return false;
}
inline Palette Capture(const ImGuiStyle &style)
{
    Palette result;
    std::copy_n(style.Colors, ImGuiCol_COUNT, result.begin());
    return result;
}
inline void Accent(Palette &p, ImVec4 c)
{
    for (auto slot :
         {ImGuiCol_CheckMark, ImGuiCol_SliderGrab, ImGuiCol_SliderGrabActive, ImGuiCol_SeparatorHovered,
          ImGuiCol_SeparatorActive, ImGuiCol_ResizeGripHovered, ImGuiCol_ResizeGripActive, ImGuiCol_NavCursor})
        p[slot] = c;
    c.w = .65f;
    for (auto slot : {ImGuiCol_ButtonActive, ImGuiCol_HeaderActive, ImGuiCol_TabSelected})
        p[slot] = c;
    c.w = .35f;
    for (auto slot : {ImGuiCol_ButtonHovered, ImGuiCol_HeaderHovered, ImGuiCol_TabHovered, ImGuiCol_TextSelectedBg,
                      ImGuiCol_DockingPreview})
        p[slot] = c;
}
inline void Apply()
{
    auto &s = State();
    if (s.presets.empty())
        return;
    auto p = Find(s.selected);
    if (!p)
    {
        s.selected = s.presets.front().name;
        p = &s.presets.front();
    }
    std::copy(p->colors.begin(), p->colors.end(), ImGui::GetStyle().Colors);
    s.pending = false;
}
inline void Changed()
{
    State().pending = true;
    ImGui::MarkIniSettingsDirty();
}
inline bool SaveColorway(const std::string &name, const Palette &colors)
{
    auto &s = State();
    if (!ValidName(name) || IsPreset(name))
        return false;
    for (auto &p : s.custom)
        if (p.name == name)
        {
            p.colors = colors;
            s.selected = name;
            Changed();
            return true;
        }
    s.custom.push_back({name, colors});
    s.selected = name;
    Changed();
    return true;
}
inline bool Edit(const Palette &colors)
{
    auto &s = State();
    if (auto *selected = IsPreset(s.selected) ? nullptr : Find(s.selected))
    {
        selected->colors = colors;
        Changed();
        return true;
    }
    std::string name = "Custom";
    for (int i = 2; Find(name); ++i)
        name = "Custom " + std::to_string(i);
    return SaveColorway(name, colors);
}
inline void Register()
{
    if (ImGui::FindSettingsHandler("RSXTheme"))
        return;
    auto &s = State();
    s = Data{};
    s.presets.push_back({"ReSource ReSearch (Mocha)", Capture(ImGui::GetStyle())});
    ImGuiStyle dark, light, classic;
    ImGui::StyleColorsDark(&dark);
    ImGui::StyleColorsLight(&light);
    ImGui::StyleColorsClassic(&classic);
    s.presets.push_back({"Dark", Capture(dark)});
    s.presets.push_back({"Light", Capture(light)});
    s.presets.push_back({"Classic", Capture(classic)});
    auto forest = Capture(dark);
    Accent(forest, ImVec4(.30f, .75f, .48f, 1));
    s.presets.push_back({"Forest", forest});
    auto ember = Capture(dark);
    Accent(ember, ImVec4(1, .43f, .20f, 1));
    s.presets.push_back({"Ember", ember});
    ImGuiSettingsHandler handler;
    handler.TypeName = "RSXTheme";
    handler.TypeHash = ImHashStr(handler.TypeName);
    handler.ClearAllFn = [](ImGuiContext *, ImGuiSettingsHandler *) {
        auto &state = State();
        state.custom.clear();
        state.selected = "ReSource ReSearch (Mocha)";
        state.pending = true;
    };
    handler.ReadOpenFn = [](ImGuiContext *, ImGuiSettingsHandler *, const char *name) -> void * {
        auto &state = State();
        if (!strcmp(name, "Selected"))
            return &state;
        std::string_view section = name;
        if (!section.starts_with("Colorway:"))
            return nullptr;
        std::string label(section.substr(9));
        if (!ValidName(label) || IsPreset(label))
            return nullptr;
        if (auto p = Find(label))
            return p;
        state.custom.push_back({label, state.presets.front().colors});
        return &state.custom.back();
    };
    handler.ReadLineFn = [](ImGuiContext *, ImGuiSettingsHandler *, void *entry, const char *line) {
        if (entry == &State())
        {
            if (std::string_view(line).starts_with("Theme=") && ValidName(line + 6))
                State().selected = !strcmp(line + 6, "RSX (Mocha)") || !strcmp(line + 6, "ReSource Retriever (Mocha)") ? "ReSource ReSearch (Mocha)" : line + 6;
            return;
        }
        char name[64]{};
        float r, g, b, a;
        if (sscanf_s(line, "Color.%63[^=]=%f,%f,%f,%f", name, unsigned(sizeof(name)), &r, &g, &b, &a) != 5)
            return;
        if (!std::isfinite(r) || !std::isfinite(g) || !std::isfinite(b) || !std::isfinite(a))
            return;
        for (int i = 0; i < ImGuiCol_COUNT; ++i)
            if (!strcmp(name, ImGui::GetStyleColorName(i)))
            {
                static_cast<Colorway *>(entry)->colors[i] = ImVec4(std::clamp(r, 0.f, 1.f), std::clamp(g, 0.f, 1.f),
                                                                   std::clamp(b, 0.f, 1.f), std::clamp(a, 0.f, 1.f));
                break;
            }
    };
    handler.ApplyAllFn = [](ImGuiContext *, ImGuiSettingsHandler *) {
        Apply();
    };
    handler.WriteAllFn = [](ImGuiContext *, ImGuiSettingsHandler *, ImGuiTextBuffer *out) {
        const auto &state = State();
        out->appendf("[RSXTheme][Selected]\nTheme=%s\n\n", state.selected.c_str());
        for (const auto &p : state.custom)
        {
            out->appendf("[RSXTheme][Colorway:%s]\n", p.name.c_str());
            for (int i = 0; i < ImGuiCol_COUNT; ++i)
            {
                const auto c = p.colors[i];
                out->appendf("Color.%s=%.6f,%.6f,%.6f,%.6f\n", ImGui::GetStyleColorName(i), c.x, c.y, c.z, c.w);
            }
            out->append("\n");
        }
    };
    ImGui::AddSettingsHandler(&handler);
}
inline void BeginFrame()
{
    Register();
    if (State().pending)
        Apply();
}
inline void DrawSettings()
{
    auto &s = State();
    ImGui::SeparatorText("Appearance");
    if (ImGui::BeginCombo("Theme", s.selected.c_str()))
    {
        for (const auto &p : s.presets)
            if (ImGui::Selectable(p.name.c_str(), s.selected == p.name))
            {
                s.selected = p.name;
                Changed();
            }
        if (!s.custom.empty())
            ImGui::Separator();
        for (const auto &p : s.custom)
            if (ImGui::Selectable(p.name.c_str(), s.selected == p.name))
            {
                s.selected = p.name;
                Changed();
            }
        ImGui::EndCombo();
    }
    if (!ImGui::CollapsingHeader("Customize colorway"))
        return;
    static std::string error;
    auto active = Find(s.selected);
    if (!active)
        return;
    auto palette = active->colors;
    bool edited = false;
    ImVec4 accent = palette[ImGuiCol_CheckMark];
    if (ImGui::ColorEdit4("Accent", &accent.x, ImGuiColorEditFlags_NoInputs))
    {
        Accent(palette, accent);
        edited = true;
    }
    edited |= ImGui::ColorEdit4("Window background", &palette[ImGuiCol_WindowBg].x);
    edited |= ImGui::ColorEdit4("Panel background", &palette[ImGuiCol_ChildBg].x);
    edited |= ImGui::ColorEdit4("Text", &palette[ImGuiCol_Text].x);
    if (ImGui::TreeNode("All interface colors"))
    {
        static ImGuiTextFilter filter;
        filter.Draw("Filter colors");
        for (int i = 0; i < ImGuiCol_COUNT; ++i)
            if (filter.PassFilter(ImGui::GetStyleColorName(i)))
                edited |= ImGui::ColorEdit4(ImGui::GetStyleColorName(i), &palette[i].x);
        ImGui::TreePop();
    }
    if (edited && Edit(palette))
        error.clear();
    static char name[64] = "My colorway";
    ImGui::InputText("Colorway name", name, sizeof(name));
    if (ImGui::Button("Save colorway"))
    {
        if (SaveColorway(name, palette))
            error.clear();
        else
            error = "Choose a non-preset name without []#= or leading/trailing spaces.";
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(IsPreset(s.selected));
    if (ImGui::Button("Delete colorway"))
    {
        std::erase_if(s.custom, [&](const auto &p) { return p.name == s.selected; });
        s.selected = "ReSource ReSearch (Mocha)";
        Changed();
    }
    ImGui::EndDisabled();
    if (!error.empty())
        ImGui::TextColored(ImVec4(1, .25f, .25f, 1), "%s", error.c_str());
    if (ImGui::Button("Restore default theme"))
    {
        s.selected = "ReSource ReSearch (Mocha)";
        Changed();
    }
    ImGui::TextWrapped(
        "Changes apply immediately and are remembered. Editing a preset creates a custom colorway. Save "
            "with an existing custom name to replace it.");
}
}
