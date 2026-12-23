// ReBuild shortcut helpers over the application-wide registry (engine/keybindings.cpp).
#include "modules/ReBuild/map_keybindings.hpp"
#include "foundation/keybindings.hpp"
#include "imgui.h"
#include "imgui_internal.h"
#include <algorithm>
#include <vector>
namespace rsr::map
{
namespace
{
// Small fixed-size key builder: avoids a heap allocation per query.
struct Id
{
    char text[96];
    std::string_view view;
    explicit Id(std::string_view action)
    {
        constexpr std::string_view p = "rebuild.";
        std::size_t n = std::min(action.size(), sizeof(text) - p.size());
        std::copy(p.begin(), p.end(), text);
        std::copy_n(action.begin(), n, text + p.size());
        view = {text, p.size() + n};
    }
};
void register_legacy_ini()
{
    if (ImGui::FindSettingsHandler("ReSourceMapKeybindings"))
        return;
    ImGuiSettingsHandler h;
    h.TypeName = "ReSourceMapKeybindings";
    h.TypeHash = ImHashStr(h.TypeName);
    h.ReadOpenFn = [](ImGuiContext *, ImGuiSettingsHandler *, const char *name) -> void * {
        return std::string_view(name) == "Bindings" && !keys::user_file_existed() ? reinterpret_cast<void *>(1)
                                                                                  : nullptr;
    };
    h.ReadLineFn = [](ImGuiContext *, ImGuiSettingsHandler *, void *, const char *line) {
        std::string_view s(line);
        auto eq = s.find('=');
        if (eq == s.npos)
            return;
        Id id(s.substr(0, eq));
        keys::Chord c;
        if (keys::find(id.view) < 0 || !keys::parse(s.substr(eq + 1), c))
            return;
        std::vector<keys::Chord> chords;
        if (c.key || c.mods || c.wheel)
            chords.push_back(c);
        if (chords != keys::bindings(id.view))
        {
            std::string error;
            keys::set_bindings(id.view, chords, error);
        }
    };
    h.WriteAllFn = [](ImGuiContext *, ImGuiSettingsHandler *, ImGuiTextBuffer *) {
    };
    ImGui::AddSettingsHandler(&h);
}
}
void initialize_map_keybindings()
{
    keys::actions();
    if (ImGui::GetCurrentContext())
        register_legacy_ini();
}
void map_shortcuts_set_context(bool viewport_active, bool flying)
{
    keys::set_scope("rebuild.viewport", viewport_active && !flying);
    keys::set_scope("rebuild.fly", viewport_active && flying);
    keys::set_scope("rebuild.camera", viewport_active);
}
void map_shortcuts_set_modal(bool active)
{
    keys::set_scope("rebuild.modal", active);
}
void map_shortcuts_set_scope(std::string_view scope, bool active)
{
    keys::set_scope("rebuild." + std::string(scope), active);
}
bool shortcut_pressed(std::string_view action, bool repeat)
{
    return keys::pressed(Id(action).view, repeat);
}
bool shortcut_down(std::string_view action)
{
    return keys::down(Id(action).view);
}
bool shortcut_held(std::string_view action)
{
    return keys::held(Id(action).view);
}
std::string shortcut_label(std::string_view action)
{
    return keys::label(Id(action).view);
}
std::string shortcut_hint(std::string_view text, std::string_view action)
{
    return keys::hint(text, Id(action).view);
}
float shortcut_wheel(std::string_view action)
{
    return keys::wheel(Id(action).view);
}
void draw_map_keybindings_settings()
{
    keys::draw_settings("ReBuild");
}
}
