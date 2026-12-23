#include "engine/imgui_appearance.hpp"
#include "engine/alpha/theme.h"
#include "engine/alpha/table_colors.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <map>
#include <string>
#include "engine/gui_actions.hpp"
#include "engine/ui_kit.hpp"
#include "engine/ui_panes.hpp"
namespace rsr
{
namespace
{
// Semantic colors are declarative Alpha values, not a copied asset implementation.
struct TypeColor
{
    const char *type;
    ImU32 color;
};
constexpr TypeColor defaults[] = {{"mdl_", IM_COL32(240, 60, 50, 255)},   {"arig", IM_COL32(220, 75, 10, 255)},
                                  {"aseq", IM_COL32(220, 75, 109, 255)},  {"asqd", IM_COL32(200, 90, 150, 255)},
                                  {"anir", IM_COL32(200, 100, 130, 255)}, {"mdl", IM_COL32(240, 60, 50, 255)},
                                  {"seq", IM_COL32(220, 75, 109, 255)},   {"matl", IM_COL32(26, 122, 138, 255)},
                                  {"msnp", IM_COL32(70, 120, 180, 255)},  {"txtr", IM_COL32(0, 106, 255, 255)},
                                  {"txan", IM_COL32(100, 175, 200, 255)}, {"txls", IM_COL32(75, 140, 240, 255)},
                                  {"uimg", IM_COL32(114, 142, 230, 255)}, {"uiia", IM_COL32(114, 142, 230, 255)},
                                  {"font", IM_COL32(100, 130, 200, 255)}, {"shds", IM_COL32(130, 111, 151, 255)},
                                  {"shdr", IM_COL32(168, 142, 171, 255)}, {"ui", IM_COL32(25, 180, 25, 255)},
                                  {"rtk", IM_COL32(114, 197, 130, 255)},  {"dtbl", IM_COL32(220, 196, 0, 255)},
                                  {"stgs", IM_COL32(255, 196, 0, 255)},   {"stlt", IM_COL32(255, 127, 0, 255)},
                                  {"rson", IM_COL32(200, 150, 25, 255)},  {"subt", IM_COL32(240, 130, 15, 255)},
                                  {"locl", IM_COL32(225, 145, 10, 255)},  {"wrap", IM_COL32(250, 120, 120, 255)},
                                  {"wepn", IM_COL32(255, 122, 204, 255)}, {"impa", IM_COL32(255, 50, 220, 255)},
                                  {"asrc", IM_COL32(91, 52, 252, 255)},   {"aevt", IM_COL32(255, 52, 252, 255)},
                                  {"efct", IM_COL32(170, 235, 40, 255)}};
// Verbatim authored Alpha extension-color helper.
static ImU32 VPKFileTypeColour(const std::string &type)
{
    ImU32 colour = 0;
    if (type == "VMT")
        colour = IM_COL32(34, 139, 34, 255); // forest green
    else if (type == "SET")
        colour = IM_COL32(255, 255, 0, 255); // yellow
    else if (type == "NUT" || type == "GNUT" || type == "CNUT" || type == "VScript")
        colour = IM_COL32(255, 165, 0, 255); // VScript orange
    else if (type == "TXT" || type == "CFG" || type == "INI" || type == "JSON" || type == "RSON" || type == "KV" ||
             type == "KV3" || type == "VDF")
        colour = IM_COL32(180, 100, 220, 255); // text config purple
    else if (type == "MDL" || type == "RMDL")
        colour = IM_COL32(255, 0, 0, 255); // red
    else if (type == "ENT")
        colour = IM_COL32(0, 102, 204, 255); // deep blue
    else if (type == "VTF")
        colour = IM_COL32(255, 105, 180, 255); // pink
    else if (type == "BSP" || type == "BSP_LUMP")
        colour = IM_COL32(64, 224, 208, 255); // turquoise
    return colour;
}
std::map<std::string, ImVec4> &overrides()
{
    static std::map<std::string, ImVec4> colors;
    return colors;
}
std::string key(std::string_view input, bool vpk)
{
    std::string type(input);
    for (char &c : type)
        c = char(std::tolower(static_cast<unsigned char>(c)));
    return std::string(vpk ? "vpk." : "rpak.") + type;
}
void register_types()
{
    if (ImGui::FindSettingsHandler("ReSourceAssetColors"))
        return;
    ImGuiSettingsHandler h;
    h.TypeName = "ReSourceAssetColors";
    h.TypeHash = ImHashStr(h.TypeName);
    h.ClearAllFn = [](ImGuiContext *, ImGuiSettingsHandler *) {
        overrides().clear();
    };
    h.ReadOpenFn = [](ImGuiContext *, ImGuiSettingsHandler *, const char *name) -> void * {
        return !strcmp(name, "Overrides") ? &overrides() : nullptr;
    };
    h.ReadLineFn = [](ImGuiContext *, ImGuiSettingsHandler *, void *, const char *line) {
        char name[64]{};
        float r, g, b, a;
        if (sscanf_s(line, "%63[^=]=%f,%f,%f,%f", name, unsigned(sizeof(name)), &r, &g, &b, &a) != 5)
            return;
        std::string n(name);
        if ((!n.starts_with("vpk.") && !n.starts_with("rpak.")) || !std::isfinite(r) || !std::isfinite(g) ||
            !std::isfinite(b) || !std::isfinite(a))
            return;
        overrides()[n] = {std::clamp(r, 0.f, 1.f), std::clamp(g, 0.f, 1.f), std::clamp(b, 0.f, 1.f),
                          std::clamp(a, 0.f, 1.f)};
    };
    h.WriteAllFn = [](ImGuiContext *, ImGuiSettingsHandler *, ImGuiTextBuffer *out) {
        out->append("[ReSourceAssetColors][Overrides]\n");
        for (auto &[name, c] : overrides())
            out->appendf("%s=%.6f,%.6f,%.6f,%.6f\n", name.c_str(), c.x, c.y, c.z, c.w);
        out->append("\n");
    };
    ImGui::AddSettingsHandler(&h);
}
}
// ui3 S0: the shared "ReSource Studio" theme (rsr/ui_kit.hpp tokens) is a colorway preset and the default.
// Installs still on the old default colorway move to it once; an explicit later choice is kept.
static bool &studio_migrated()
{
    static bool migrated = false;
    return migrated;
}
static void register_studio()
{
    if (ImGui::FindSettingsHandler("ReSourceUiKit"))
        return;
    auto &s = RSXTheme::State();
    if (!RSXTheme::Find(ui::kStudioThemeName))
    {
        RSXTheme::Palette palette;
        ui::studio_palette(palette.data());
        s.presets.insert(s.presets.begin() + 1, {ui::kStudioThemeName, palette});
    }
    s.selected = ui::kStudioThemeName;
    s.pending = true;
    ImGuiSettingsHandler h;
    h.TypeName = "ReSourceUiKit";
    h.TypeHash = ImHashStr(h.TypeName);
    h.ReadOpenFn = [](ImGuiContext *, ImGuiSettingsHandler *, const char *name) -> void * {
        return !strcmp(name, "State") ? &studio_migrated() : nullptr;
    };
    h.ReadLineFn = [](ImGuiContext *, ImGuiSettingsHandler *, void *, const char *line) {
        int v = 0;
        if (sscanf_s(line, "StudioDefault=%d", &v) == 1)
            studio_migrated() = v != 0;
    };
    h.ApplyAllFn = [](ImGuiContext *, ImGuiSettingsHandler *) {
        if (studio_migrated())
            return;
        studio_migrated() = true;
        auto &st = RSXTheme::State();
        if (st.selected == "ReSource ReSearch (Mocha)")
        {
            st.selected = ui::kStudioThemeName;
            RSXTheme::Apply();
        }
        ImGui::MarkIniSettingsDirty();
    };
    h.WriteAllFn = [](ImGuiContext *, ImGuiSettingsHandler *, ImGuiTextBuffer *out) {
        out->appendf("[ReSourceUiKit][State]\nStudioDefault=%d\n\n", studio_migrated() ? 1 : 0);
    };
    ImGui::AddSettingsHandler(&h);
    ui::apply_style_metrics(ImGui::GetStyle());
}
void appearance_register()
{
    RSXTheme::Register();
    TableColors::Register();
    register_types();
    register_studio();
    ui::pane_settings_register();
}
void appearance_begin_frame()
{
    appearance_register();
    RSXTheme::BeginFrame();
    if (!ui::style_metrics_applied(ImGui::GetStyle()))
        ui::apply_style_metrics(ImGui::GetStyle());
    ui::kit_begin_frame();
}
ImVec4 appearance_asset_color(std::string_view raw, bool vpk)
{
    auto k = key(raw, vpk);
    if (auto it = overrides().find(k); it != overrides().end())
        return it->second;
    if (vpk)
    {
        std::string upper(raw);
        for (char &c : upper)
            c = char(std::toupper(static_cast<unsigned char>(c)));
        if (auto c = VPKFileTypeColour(upper))
            return ImGui::ColorConvertU32ToFloat4(c);
    }
    else
    {
        const auto lower = k.substr(5);
        for (auto &entry : defaults)
            if (entry.type == lower)
                return ImGui::ColorConvertU32ToFloat4(entry.color);
    }
    return ImGui::GetStyle().Colors[ImGuiCol_Text];
}
void draw_appearance_settings()
{
    appearance_register();
    RSXTheme::DrawSettings();
    TableColors::DrawSettings();
    if (ImGui::CollapsingHeader("Asset type colors"))
    {
        auto edit = [](const char *type, bool vpk) {
            auto c = appearance_asset_color(type, vpk);
            auto k = key(type, vpk);
            if (ImGui::ColorEdit4(k.c_str(), &c.x))
            {
                overrides()[k] = c;
                ImGui::MarkIniSettingsDirty();
            }
        };
        for (auto &entry : defaults)
            edit(entry.type, false);
        for (auto type : {"VMT", "SET", "NUT", "GNUT", "CNUT", "TXT", "CFG", "INI", "JSON", "RSON", "KV", "KV3", "VDF",
                          "MDL", "RMDL", "ENT", "VTF", "BSP", "BSP_LUMP"})
            edit(type, true);
        if (rsr::aligned_button("Reset asset type colors"))
        {
            overrides().clear();
            ImGui::MarkIniSettingsDirty();
        }
    }
}
void appearance_table_headers()
{
    TableColors::Headers();
}
void appearance_table_row()
{
    TableColors::TintRow();
}
void appearance_table_hover()
{
    TableColors::HoverRow();
}
}
