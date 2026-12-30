// Application-wide shortcut registry, persistence and presets. See foundation/keybindings.hpp.
#include "foundation/dialogs.hpp"
#include "foundation/keybindings.hpp"
#include "foundation/ui_tutorial.hpp"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commdlg.h>
#include "imgui.h"
#include "imgui_internal.h"
#include "misc/cpp/imgui_stdlib.h"
#include "rapidjson/document.h"
#include "rapidjson/prettywriter.h"
#include "rapidjson/stringbuffer.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <unordered_map>

namespace rsr::keys
{
namespace
{
struct Hash
{
    using is_transparent = void;
    std::size_t operator()(std::string_view s) const noexcept { return std::hash<std::string_view>{}(s); }
};
struct ScopeInfo
{
    bool contextual = false;
    std::vector<std::string> overlaps;
    ImGuiContext *context = nullptr;
    int frame = -1;
};
struct Registry
{
    std::vector<Action> list;
    std::vector<std::vector<Chord>> bound, base;
    std::vector<int> scope_of;
    std::unordered_map<std::string, int, Hash, std::equal_to<>> index;
    std::vector<std::string> scope_names;
    std::vector<ScopeInfo> scopes;
    std::unordered_map<std::string, int, Hash, std::equal_to<>> scope_index;
    std::filesystem::path file;
    bool file_existed = false, builtins = false;
    std::string preset = "RUT default";
    std::map<std::string, std::vector<Chord>, std::less<>>
        rv_saved; // ReAudition bindings as last read from or written to the file
    std::filesystem::file_time_type file_time{};
    ImGuiContext *suspended_context = nullptr;
    int suspended_frame = -10;
    int capture = -1, capture_frame = -1, capture_mods = 0;
    bool capture_append = false;
    int trigger = -1, trigger_frame = -1;
    double trigger_until = 0; /* palette-run action: pressed() is true for the whole first frame it is queried */
    struct Claim
    {
        int key = 0, mods = 0, action = -1;
    };
    std::vector<Claim> claims; /* key chords consumed this frame */
    int claim_frame = -1;
};
Registry &reg()
{
    static Registry r;
    return r;
}
void ensure_builtins();

std::string folded(std::string_view text)
{
    std::string s;
    for (unsigned char c : text)
        if (!std::isspace(c))
            s.push_back(static_cast<char>(std::tolower(c)));
    return s;
}
int modifier_of(ImGuiKey key)
{
    switch (key)
    {
    case ImGuiKey_LeftCtrl:
    case ImGuiKey_RightCtrl:
        return ImGuiMod_Ctrl;
    case ImGuiKey_LeftShift:
    case ImGuiKey_RightShift:
        return ImGuiMod_Shift;
    case ImGuiKey_LeftAlt:
    case ImGuiKey_RightAlt:
        return ImGuiMod_Alt;
    case ImGuiKey_LeftSuper:
    case ImGuiKey_RightSuper:
        return ImGuiMod_Super;
    default:
        return 0;
    }
}
bool bindable_key(int key)
{
    return key >= ImGuiKey_NamedKey_BEGIN && key < ImGuiKey_ReservedForModCtrl &&
           !modifier_of(static_cast<ImGuiKey>(key)) && key != ImGuiKey_MouseWheelX && key != ImGuiKey_MouseWheelY;
}
const std::unordered_map<std::string, int> &key_names()
{
    static const auto names = [] {
        std::unordered_map<std::string, int> m;
        for (int k = ImGuiKey_NamedKey_BEGIN; k < ImGuiKey_NamedKey_END; ++k)
            if (bindable_key(k))
                m.emplace(folded(ImGui::GetKeyName(static_cast<ImGuiKey>(k))), k);
        m["["] = ImGuiKey_LeftBracket;
        m["]"] = ImGuiKey_RightBracket;
        m["esc"] = ImGuiKey_Escape;
        m["del"] = ImGuiKey_Delete;
        m["return"] = ImGuiKey_Enter;
        m["mouse1"] = ImGuiKey_MouseLeft;
        m["mouse2"] = ImGuiKey_MouseRight;
        m["mouse3"] = ImGuiKey_MouseMiddle;
        m["mouse4"] = ImGuiKey_MouseX1;
        m["mouse5"] = ImGuiKey_MouseX2;
        return m;
    }();
    return names;
}
// UTF-8 display text of a path; path::string() throws for characters outside the ANSI code page.
std::string utf8(const std::filesystem::path &p)
{
    const auto u = p.u8string();
    return std::string(u.begin(), u.end());
}
// True when actions i and j share at least one chord.
bool shares_chord(std::size_t i, std::size_t j)
{
    const auto &r = reg();
    for (const auto &c : r.bound[i])
        if (std::find(r.bound[j].begin(), r.bound[j].end(), c) != r.bound[j].end())
            return true;
    return false;
}
// Two actions conflict when they share a chord in overlapping scopes (two fixed reserved actions never conflict).
bool conflicting(std::size_t i, std::size_t j)
{
    const auto &r = reg();
    if ((r.list[i].flags & Reserved) && (r.list[j].flags & Reserved))
        return false;
    return shares_chord(i, j) && scopes_overlap(r.list[i].scope, r.list[j].scope);
}
bool is_bound(const Chord &c)
{
    return c.key || c.mods || c.wheel;
}
bool modifier_only(const Chord &c)
{
    return !c.key && !c.wheel && c.mods;
}

int scope_id(std::string_view name)
{
    auto &r = reg();
    if (auto it = r.scope_index.find(name); it != r.scope_index.end())
        return it->second;
    r.scope_names.emplace_back(name);
    r.scopes.emplace_back();
    int id = static_cast<int>(r.scopes.size() - 1);
    r.scope_index.emplace(std::string(name), id);
    return id;
}
bool prefix_related(std::string_view a, std::string_view b)
{
    if (a.size() > b.size())
        std::swap(a, b);
    return b.substr(0, a.size()) == a && (b.size() == a.size() || b[a.size()] == '.');
}
bool scope_live(int id)
{
    auto &s = reg().scopes[id];
    if (!s.contextual)
        return true;
    return s.context == ImGui::GetCurrentContext() && s.frame == ImGui::GetFrameCount();
}
bool suspended()
{
    auto &r = reg();
    if (r.capture >= 0)
        return true;
    return r.suspended_context == ImGui::GetCurrentContext() && ImGui::GetFrameCount() - r.suspended_frame <= 1 &&
           ImGui::GetFrameCount() >= r.suspended_frame;
}
bool enabled(int n)
{
    auto &r = reg();
    auto &io = ImGui::GetIO();
    if (io.AppFocusLost || suspended())
        return false;
    const unsigned f = r.list[n].flags;
    if ((f & BlockWhileTyping) && io.WantTextInput)
        return false;
    if ((f & BlockWhileActive) && ImGui::GetActiveID() != 0)
        return false;
    return scope_live(r.scope_of[n]);
}
bool mods_match(const Chord &c, int n)
{
    auto &r = reg();
    int mods = ImGui::GetIO().KeyMods & ImGuiMod_Mask_;
    const auto &a = r.list[n];
    if (a.flags & Hold)
    {
        int tolerated = a.tolerate_mods;
        if (!a.tolerate_from.empty())
            if (auto it = r.index.find(a.tolerate_from); it != r.index.end())
                for (auto &b : r.bound[it->second])
                    tolerated |= b.mods;
        mods &= ~(tolerated & ~c.mods);
    }
    if (modifier_only(c))
        return (mods & c.mods) == c.mods;
    return mods == c.mods;
}
int lookup(std::string_view id)
{
    ensure_builtins();
    auto &r = reg();
    auto it = r.index.find(id);
    return it == r.index.end() ? -1 : it->second;
}
void autosave()
{
    auto &r = reg();
    if (!r.file.empty())
    {
        std::string e;
        save_user(e);
    }
}

std::vector<Chord> parse_list(const std::vector<std::string> &texts)
{
    std::vector<Chord> out;
    for (auto &t : texts)
    {
        Chord c;
        if (parse(t, c) && is_bound(c))
            out.push_back(c);
    }
    return out;
}
std::string check(int n, const std::vector<Chord> &chords)
{
    auto &a = reg().list[n];
    if (a.flags & Reserved)
        return chords == reg().base[n] ? std::string{} : a.label + " is reserved";
    for (auto &c : chords)
        if (c.key == ImGuiKey_Escape)
            return "Escape is reserved for cancel";
    return {};
}

// ---------- built-in actions of every module ----------
void add(std::string id, std::string label, std::string module, std::string scope, std::vector<std::string> defaults,
         unsigned flags = 0, int tolerate = 0, std::string from = {})
{
    register_action(Action{std::move(id), std::move(label), std::move(module), std::move(scope), std::move(defaults),
                           flags, tolerate, std::move(from)});
}
void ensure_builtins()
{
    auto &r = reg();
    if (r.builtins)
        return;
    r.builtins = true;
    declare_scope("global", false);
    declare_scope("rebuild", false);
    declare_scope("rebuild.viewport", true);
    declare_scope("rebuild.fly", true);
    declare_scope("rebuild.camera", true, {"rebuild.viewport", "rebuild.fly"});
    declare_scope("rebuild.modal", true);
    declare_scope("rebuild.viewport.world", true);
    declare_scope("rebuild.viewport.terrain", true);
    declare_scope("rebuild.viewport.clip", true);
    declare_scope("rebuild.place", true); /* live only during a modal move/rotate, while the viewport scope is off */
    declare_scope("camera", false, {"preview", "efct", "rebuild.baked"});
    const unsigned map = BlockWhileTyping | BlockWhileActive;
    const unsigned fly = BlockWhileTyping | Hold;
    const std::string B = "ReBuild";
    // Fallback scope: the palette only takes F3 or Ctrl+F when no other action consumed the key this frame.
    declare_scope("app.palette", false);
    add("app.command_palette", "Command palette", "App", "app.palette", {"F3", "Ctrl+F"},
        BlockWhileTyping | BlockWhileActive);
    // ReBuild map editor: menu commands
    add("rebuild.file.new", "New map", B, "rebuild", {"Ctrl+N"}, map);
    add("rebuild.file.open", "Open map", B, "rebuild", {"Ctrl+O"}, map);
    add("rebuild.file.save", "Save map", B, "rebuild", {"Ctrl+S"}, map);
    add("rebuild.file.save_as", "Save map as", B, "rebuild", {"Ctrl+Shift+S"}, map);
    add("rebuild.edit.cancel", "Cancel current operation", B, "rebuild", {"Escape"}, Reserved);
    // Clipboard: "rebuild" scope, so a selection made in the outliner or a 2D view works without hovering the 3D view.
    add("rebuild.edit.copy", "Copy selection", B, "rebuild", {"Ctrl+C"}, map);
    add("rebuild.edit.cut", "Cut selection", B, "rebuild", {"Ctrl+X"}, map);
    add("rebuild.edit.paste", "Paste", B, "rebuild", {"Ctrl+V"}, map);
    add("rebuild.edit.duplicate", "Duplicate selection", B, "rebuild", {"Ctrl+D"}, map);
    add("rebuild.edit.select_all", "Select all objects and developer notes", B, "rebuild", {"Ctrl+A"}, map);
    add("rebuild.edit.undo", "Undo", B, "rebuild.viewport", {"Ctrl+Z"}, map);
    add("rebuild.edit.redo", "Redo", B, "rebuild.viewport", {"Ctrl+Y"}, map);
    add("rebuild.edit.delete", "Delete selection", B, "rebuild.viewport", {"X", "Delete"}, map);
    add("rebuild.edit.group", "Group brushes", B, "rebuild.viewport", {"Ctrl+G"}, map);
    add("rebuild.edit.ungroup", "Ungroup brushes", B, "rebuild.viewport", {"Ctrl+U", "Ctrl+Shift+G"}, map);
    // tools
    add("rebuild.tool.select", "Select and drag tool", B, "rebuild.viewport", {"W"}, map);
    add("rebuild.tool.move", "Move tool (gizmo)", B, "rebuild.viewport", {"Q"}, map);
    add("rebuild.tool.rotate", "Rotate tool (gizmo)", B, "rebuild.viewport", {"Ctrl+R"}, map);
    add("rebuild.tool.scale", "Scale tool", B, "rebuild.viewport", {"S"}, map);
    add("rebuild.tool.faces", "Face select tool", B, "rebuild.viewport.world", {"1", "Shift+F"}, map);
    add("rebuild.tool.paint", "Material paint tool", B, "rebuild.viewport", {"T"}, map);
    add("rebuild.tool.terrain", "Terrain brush tool", B, "rebuild.viewport", {"B"}, map);
    add("rebuild.view.quick_tools", "Quick tool selector", B, "rebuild.viewport", {},
        map); /* Space now opens the command palette, which lists the current tools first */
    // view
    add("rebuild.view.focus", "Frame selection", B, "rebuild.viewport", {"F"}, map);
    add("rebuild.view.frame_all", "Frame whole map", B, "rebuild.viewport", {"Home"}, map);
    add("rebuild.view.hide_panels", "Hide all panels", B, "rebuild", {"Ctrl+Space"}, map);
    add("rebuild.view.toggle_drawer", "Toggle Content pane or drawer", B, "rebuild", {"Ctrl+B"}, map);
    add("rebuild.view.grid", "Toggle grid", B, "rebuild.viewport", {"Shift+G"}, map);
    add("rebuild.view.wireframe", "Toggle wireframe", B, "rebuild.viewport", {"Z"}, map);
    add("rebuild.view.culling", "Toggle visibility culling", B, "rebuild.viewport", {}, map);
    add("rebuild.view.reflections", "Toggle reflections", B, "rebuild.viewport", {}, map);
    add("rebuild.grid.increase", "Larger grid step", B, "rebuild.viewport", {"Shift+WheelUp"}, map);
    add("rebuild.grid.decrease", "Smaller grid step", B, "rebuild.viewport", {"Shift+WheelDown"}, map);
    add("rebuild.terrain.smaller", "Smaller terrain brush", B, "rebuild.viewport", {"LeftBracket"}, map);
    add("rebuild.terrain.larger", "Larger terrain brush", B, "rebuild.viewport", {"RightBracket"}, map);
    // Blender-style editing: sub-element modes, modal move/rotate with axis and plane locks, transform clearing, hiding
    add("rebuild.select_mode.vertex", "Vertex edit tool (brushes)", B, "rebuild.viewport.world", {"3"}, map);
    add("rebuild.select_mode.edge", "Edge edit tool (brushes)", B, "rebuild.viewport.world", {"2"}, map);
    // Tool strip tools (registry in modules/ReBuild/map_editor_tools.inl); world tools and terrain brushes share number keys by
    // workspace.
    add("rebuild.tool.clip", "Clip tool", B, "rebuild.viewport.world", {"Shift+X"}, map);
    add("rebuild.tool.decal", "Decal tool", B, "rebuild.viewport.world", {}, map);
    add("rebuild.tool.measure", "Measure tool", B, "rebuild.viewport", {}, map);
    add("rebuild.tool.angle", "Angle tool", B, "rebuild.viewport", {}, map);
    add("rebuild.tool.sketch", "Sketch tool", B, "rebuild.viewport.world", {}, map);
    add("rebuild.tool.annotate", "Annotate tool", B, "rebuild.viewport.world", {}, map);
    add("rebuild.create.block", "Add block brush", B, "rebuild.viewport.world", {}, map);
    add("rebuild.create.entity", "Place entity", B, "rebuild.viewport.world", {}, map);
    add("rebuild.create.prop", "Place prop", B, "rebuild.viewport.world", {}, map);
    add("rebuild.terrain_tool.sculpt", "Terrain raise / lower brush", B, "rebuild.viewport.terrain", {}, map);
    add("rebuild.terrain_tool.build", "Terrain build up brush", B, "rebuild.viewport.terrain", {}, map);
    add("rebuild.terrain_tool.smooth", "Terrain smooth brush", B, "rebuild.viewport.terrain", {"2"}, map);
    add("rebuild.terrain_tool.flatten", "Terrain flatten brush", B, "rebuild.viewport.terrain", {"3"}, map);
    add("rebuild.terrain_tool.erode", "Terrain erode brush", B, "rebuild.viewport.terrain", {"4"}, map);
    add("rebuild.terrain_tool.noise", "Terrain noise brush", B, "rebuild.viewport.terrain", {"5"}, map);
    add("rebuild.terrain_tool.terrace", "Terrain terrace brush", B, "rebuild.viewport.terrain", {"6"}, map);
    add("rebuild.terrain_tool.paint_layer", "Terrain layer paint", B, "rebuild.viewport.terrain", {"7"}, map);
    add("rebuild.terrain_tool.add_tile", "Add terrain tile", B, "rebuild.viewport.terrain", {"8"}, map);
    add("rebuild.clip.cycle", "Clip: switch the kept side", B, "rebuild.viewport.clip", {"Tab"}, map);
    add("rebuild.clip.apply", "Clip: apply", B, "rebuild.viewport.clip", {"Enter", "KeypadEnter"}, map);
    add("rebuild.modal.move", "Move (modal)", B, "rebuild.viewport", {"G"}, map);
    add("rebuild.modal.rotate", "Rotate (modal)", B, "rebuild.viewport", {"R"}, map);
    add("rebuild.modal.extrude", "Extrude faces (modal)", B, "rebuild.viewport.world", {"E"}, map);
    add("rebuild.modal.inset", "Inset faces (modal)", B, "rebuild.viewport.world", {"I"}, map);
    add("rebuild.modal.bevel", "Bevel edges or corners (modal)", B, "rebuild.viewport.world", {"Ctrl+Shift+B"}, map);
    add("rebuild.place.rotate", "Placing: turn 90 degrees", B, "rebuild.place", {"R"}, map);
    add("rebuild.place.rotate_back", "Placing: turn back 90 degrees", B, "rebuild.place", {"Shift+R"}, map);
    add("rebuild.place.axis_x", "Placing: turn on X", B, "rebuild.place", {"X"}, map);
    add("rebuild.place.axis_y", "Placing: turn on Y", B, "rebuild.place", {"Y"}, map);
    add("rebuild.place.axis_z", "Placing: turn on Z", B, "rebuild.place", {"Z"}, map);
    add("rebuild.place.turn_typed", "Placing: turn by typed degrees", B, "rebuild.place", {"Enter", "KeypadEnter"},
        map);
    add("rebuild.edit.clear_location", "Clear location", B, "rebuild.viewport", {"Alt+G"}, map);
    add("rebuild.edit.clear_rotation", "Clear rotation", B, "rebuild.viewport", {"Alt+R"}, map);
    add("rebuild.edit.clear_scale", "Clear scale", B, "rebuild.viewport", {"Alt+S"}, map);
    add("rebuild.view.hide_selected", "Hide selection", B, "rebuild.viewport", {"H"}, map);
    add("rebuild.view.unhide_all", "Reveal hidden objects", B, "rebuild.viewport", {"Alt+H"}, map);
    add("rebuild.view.overlays", "Toggle overlays", B, "rebuild.viewport", {"Shift+Alt+Z"}, map);
    const unsigned modal = BlockWhileTyping;
    add("rebuild.modal.confirm", "Modal edit: confirm", B, "rebuild.modal", {"MouseLeft", "Enter", "KeypadEnter"},
        modal);
    add("rebuild.modal.cancel", "Modal edit: cancel (Esc also cancels)", B, "rebuild.modal", {"MouseRight"}, modal);
    add("rebuild.modal.axis_x", "Modal edit: lock X axis", B, "rebuild.modal", {"X"}, modal);
    add("rebuild.modal.axis_y", "Modal edit: lock Y axis", B, "rebuild.modal", {"Y"}, modal);
    add("rebuild.modal.axis_z", "Modal edit: lock Z axis", B, "rebuild.modal", {"Z"}, modal);
    add("rebuild.modal.plane_yz", "Modal edit: lock to ZY plane", B, "rebuild.modal", {"Shift+X"}, modal);
    add("rebuild.modal.plane_xz", "Modal edit: lock to XZ plane", B, "rebuild.modal", {"Shift+Y"}, modal);
    add("rebuild.modal.plane_xy", "Modal edit: lock to XY plane", B, "rebuild.modal", {"Shift+Z"}, modal);
    // click and drag modifiers (held while clicking or dragging)
    add("rebuild.select.toggle", "Add to or toggle selection (hold)", B, "rebuild.click", {"Ctrl"});
    add("rebuild.select.range", "Select everything between the last pick and this one (hold)", B, "rebuild.click",
        {"Shift"});
    add("rebuild.paint.sample", "Material paint: pick up a face material (hold while clicking)", B, "rebuild.paint",
        {"Alt"});
    add("rebuild.select.inside_group", "Pick inside brush groups (hold)", B, "rebuild.click", {"Alt"});
    add("rebuild.move.bypass_snap", "Bypass move snapping (hold)", B, "rebuild.drag", {"Alt"});
    add("rebuild.gizmo.snap", "Snap rotate and scale (hold)", B, "rebuild.gizmo", {"Ctrl"});
    add("rebuild.gizmo.uniform", "Uniform scale (hold)", B, "rebuild.gizmo", {"Shift"});
    add("rebuild.brush.invert", "Invert terrain brush or erase paint (hold)", B, "rebuild.brush", {"Shift"});
    // fly camera
    add("rebuild.fly.activate", "Hold to fly", B, "rebuild.camera", {"MouseRight"}, fly, ImGuiMod_Shift,
        "rebuild.fly.boost");
    add("rebuild.fly.forward", "Fly forward", B, "rebuild.fly", {"W"}, fly, ImGuiMod_Shift, "rebuild.fly.boost");
    add("rebuild.fly.backward", "Fly backward", B, "rebuild.fly", {"S"}, fly, ImGuiMod_Shift,
        "rebuild.fly.boost");
    add("rebuild.fly.left", "Fly left", B, "rebuild.fly", {"A"}, fly, ImGuiMod_Shift, "rebuild.fly.boost");
    add("rebuild.fly.right", "Fly right", B, "rebuild.fly", {"D"}, fly, ImGuiMod_Shift, "rebuild.fly.boost");
    add("rebuild.fly.up", "Fly up", B, "rebuild.fly", {"Q"}, fly, ImGuiMod_Shift, "rebuild.fly.boost");
    add("rebuild.fly.down", "Fly down", B, "rebuild.fly", {"E"}, fly, ImGuiMod_Shift, "rebuild.fly.boost");
    add("rebuild.fly.boost", "Fly boost", B, "rebuild.fly", {"Shift"}, fly, ImGuiMod_Shift, "rebuild.fly.boost");
    add("rebuild.fly.faster", "Faster fly speed", B, "rebuild.fly", {"WheelUp"}, fly, ImGuiMod_Shift,
        "rebuild.fly.boost");
    add("rebuild.fly.slower", "Slower fly speed", B, "rebuild.fly", {"WheelDown"}, fly, ImGuiMod_Shift,
        "rebuild.fly.boost");
    add("rebuild.baked.frame", "Baked preview: frame scene", B, "rebuild.baked", {"F"});
    add("rebuild.baked.exit", "Baked preview: leave", B, "rebuild.baked", {"Escape"}, Reserved);
    // Shared preview camera (asset preview, EFCT editor, baked scene preview)
    const std::string C = "Preview camera";
    add("camera.forward", "Move forward", C, "camera", {"W"}, Hold, ImGuiMod_Mask_);
    add("camera.backward", "Move backward", C, "camera", {"S"}, Hold, ImGuiMod_Mask_);
    add("camera.left", "Move left", C, "camera", {"A"}, Hold, ImGuiMod_Mask_);
    add("camera.right", "Move right", C, "camera", {"D"}, Hold, ImGuiMod_Mask_);
    add("camera.up", "Move up", C, "camera", {"Q"}, Hold, ImGuiMod_Mask_);
    add("camera.down", "Move down", C, "camera", {"E"}, Hold, ImGuiMod_Mask_);
    add("camera.boost", "Move faster (hold)", C, "camera", {"Shift"});
    // ReSource ReSearch
    const std::string X = "ReSource ReSearch";
    add("research.open", "Open packages", X, "research", {"Ctrl+O"});
    add("research.save", "Save patched copy", X, "research", {"Ctrl+S"});
    add("research.export", "Export selection", X, "research", {"Ctrl+E"});
    add("research.find", "Find text", X, "research", {"Ctrl+F"});
    add("research.search_scripts", "Search all VScripts", X, "research", {"Ctrl+Shift+F"});
    add("research.select_all", "Select all visible assets", X, "research", {"Ctrl+A"}, BlockWhileTyping);
    add("preview.play_pause", "Play or pause preview", X, "preview", {"Space"});
    add("preview.release", "Release preview camera", X, "preview", {"Escape"}, Reserved);
    // EFCT Editor
    const std::string E = "ReIgnite";
    add("efct.undo", "Undo", E, "efct", {"Ctrl+Z"});
    add("efct.redo", "Redo", E, "efct", {"Ctrl+Y", "Ctrl+Shift+Z"});
    add("efct.save", "Save effect", E, "efct", {"Ctrl+S"});
    add("efct.play_pause", "Play or pause effect", E, "efct", {"Shift+Space", "K"}, BlockWhileTyping);
    add("efct.toggle_outliner", "Show or hide Outliner", E, "efct", {"T"}, BlockWhileTyping);
    add("efct.toggle_properties", "Show or hide Properties", E, "efct", {"N"}, BlockWhileTyping);
    add("efct.toggle_stack", "Show or hide Operator stack", E, "efct", {"Shift+S"}, BlockWhileTyping);
    add("efct.maximize", "Maximize viewport", E, "efct", {"Ctrl+Space"}, BlockWhileTyping);
    add("efct.add_operator", "Add operator", E, "efct", {"Shift+A"}, BlockWhileTyping);
    add("efct.fit", "Fit camera to effect", E, "efct", {"Home"}, BlockWhileTyping);
    add("efct.camera_orbit", "Orbit camera", E, "efct", {"O"}, BlockWhileTyping);
    add("efct.camera_fly", "Fly camera", E, "efct", {"F"}, BlockWhileTyping);
    add("efct.weapon_view", "Weapon view options", E, "efct", {"V"}, BlockWhileTyping);
    add("efct.control_points", "Control points", E, "efct", {"C"}, BlockWhileTyping);
    add("efct.restart", "Restart effect", E, "efct", {"R"}, BlockWhileTyping);
    // ReInterface
    const std::string U = "ReInterface";
    add("rui.undo", "Undo", U, "rui", {"Ctrl+Z"});
    add("rui.redo", "Redo", U, "rui", {"Ctrl+Y", "Ctrl+Shift+Z"});
    add("rui.delete", "Delete selection", U, "rui", {"X", "Delete"});
    add("rui.duplicate", "Duplicate selection", U, "rui", {"Ctrl+D"});
    add("rui.copy", "Copy selection", U, "rui", {"Ctrl+C"});
    add("rui.paste", "Paste", U, "rui", {"Ctrl+V"});
    add("rui.play_pause", "Play or pause animation", U, "rui", {"Space"}, BlockWhileTyping);
    add("rui.deselect", "Clear selection", U, "rui", {"Escape"}, Reserved);
    add("prompts.save", "Save prompts", U, "prompts", {"Ctrl+S"});
    add("prompts.use", "Try the use key", U, "prompts", {"E"}, BlockWhileTyping);
    add("prompts.use_alt", "Try the alternate use key", U, "prompts", {"X"}, BlockWhileTyping);
    add("atlas.play_pause", "Atlas: play or pause", U, "atlas", {"Shift+Space"}, BlockWhileTyping);
    add("atlas.maximize", "Maximize atlas canvas", U, "atlas", {"Ctrl+Space"}, BlockWhileTyping);
    add("reshader.maximize", "Maximize shader preview", "ReShader", "reshader", {"Ctrl+Space"}, BlockWhileTyping);
    // ReDirect
    const std::string Q = "ReDirect";
    add("redirect.undo", "Undo", Q, "sequence", {"Ctrl+Z"}, BlockWhileTyping);
    add("redirect.redo", "Redo", Q, "sequence", {"Ctrl+Y", "Ctrl+Shift+Z"}, BlockWhileTyping);
    add("redirect.save", "Save sequence", Q, "sequence", {"Ctrl+S"});
    add("redirect.open", "Open sequence", Q, "sequence", {"Ctrl+O"});
    add("redirect.delete", "Delete selection", Q, "sequence", {"Delete"}, BlockWhileTyping);
    add("redirect.delete_confirm", "Delete selection after asking", Q, "sequence", {"X"}, BlockWhileTyping);
    add("redirect.copy", "Copy selection", Q, "sequence", {"Ctrl+C"}, BlockWhileTyping);
    add("redirect.paste", "Paste", Q, "sequence", {"Ctrl+V"}, BlockWhileTyping);
    add("redirect.duplicate", "Duplicate clip", Q, "sequence", {"Ctrl+D"}, BlockWhileTyping);
    add("redirect.play_pause", "Play or pause", Q, "sequence", {"Space"}, BlockWhileTyping);
    add("redirect.to_start", "Go to start", Q, "sequence", {"Home"}, BlockWhileTyping);
    add("redirect.to_end", "Go to end", Q, "sequence", {"End"}, BlockWhileTyping);
    add("redirect.prev_frame", "Previous frame", Q, "sequence", {"LeftArrow"}, BlockWhileTyping);
    add("redirect.next_frame", "Next frame", Q, "sequence", {"RightArrow"}, BlockWhileTyping);
    add("redirect.frame_all", "Frame all in viewport", Q, "sequence", {"F"}, BlockWhileTyping);
    add("redirect.snap", "Toggle snapping", Q, "sequence", {"S"}, BlockWhileTyping);
    add("redirect.tool.move", "Move tool (arrows)", Q, "sequence", {"G"}, BlockWhileTyping);
    add("redirect.tool.turn", "Turn tool (rings)", Q, "sequence", {"R"}, BlockWhileTyping);
    // ReAudition
    add("audio.play_pause", "Play or stop selected sound", "ReAudition", "audio", {"Space"});
    add("audio.commands", "ReAudition commands and search", "ReAudition", "audio", {"F3"});
}

// ---------- JSON ----------
std::string read_text(const std::filesystem::path &p, bool &ok)
{
    std::ifstream in(p, std::ios::binary);
    ok = static_cast<bool>(in);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}
bool write_text(const std::filesystem::path &p, const std::string &text, std::string &error)
{
    std::error_code ec;
    if (p.has_parent_path())
        std::filesystem::create_directories(p.parent_path(), ec);
    auto tmp = p;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out)
        {
            error = "Cannot write " + utf8(p);
            return false;
        }
        out << text;
        out.flush();
        if (!out)
        {
            out.close();
            std::filesystem::remove(tmp, ec);
            error = "Cannot write " + utf8(p);
            return false;
        }
    }
    std::filesystem::rename(tmp, p, ec);
    if (ec)
    {
        std::filesystem::remove(p, ec);
        std::filesystem::rename(tmp, p, ec);
    }
    if (ec)
    {
        std::error_code ignored;
        std::filesystem::remove(tmp, ignored);
        error = "Cannot replace " + utf8(p) + ": " + ec.message();
        return false;
    }
    return true;
}
std::string to_json(std::string_view name, bool overrides_only)
{
    ensure_builtins();
    auto &r = reg();
    rapidjson::StringBuffer sb;
    rapidjson::PrettyWriter<rapidjson::StringBuffer> w(sb);
    w.SetIndent(' ', 2);
    w.StartObject();
    w.Key("format");
    w.String("rut-keybindings");
    w.Key("version");
    w.Int(1);
    w.Key(overrides_only ? "preset" : "name");
    w.String(name.data(), static_cast<rapidjson::SizeType>(name.size()));
    w.Key(overrides_only ? "overrides" : "bindings");
    w.StartObject();
    for (std::size_t i = 0; i < r.list.size(); ++i)
    {
        if (r.list[i].flags & Reserved)
            continue;
        if (overrides_only && (r.bound[i] == r.base[i] || r.list[i].module == "ReAudition"))
            continue;
        w.Key(r.list[i].id.c_str());
        w.StartArray();
        for (auto &c : r.bound[i])
        {
            auto t = format(c);
            w.String(t.c_str());
        }
        w.EndArray();
    }
    w.EndObject();
    w.EndObject();
    return sb.GetString();
}
// Applies entries of a parsed document on top of the current bindings.
Report apply_json(std::string_view json, bool reset_first)
{
    ensure_builtins();
    auto &r = reg();
    Report rep;
    rapidjson::Document d;
    std::string text(json);
    d.Parse(text.c_str());
    if (d.HasParseError() || !d.IsObject())
    {
        rep.error = "Not a JSON object";
        return rep;
    }
    if (!d.HasMember("format") || !d["format"].IsString() ||
        std::string_view(d["format"].GetString()) != "rut-keybindings")
    {
        rep.error = "Not a RUT keybindings file (format must be \"rut-keybindings\")";
        return rep;
    }
    if (d.HasMember("version") && (!d["version"].IsInt() || d["version"].GetInt() > 1))
    {
        rep.error = "Unsupported keybindings version";
        return rep;
    }
    const char *key = d.HasMember("bindings") ? "bindings" : d.HasMember("overrides") ? "overrides" : nullptr;
    if (!key || !d[key].IsObject())
    {
        rep.error = "Missing \"bindings\" object";
        return rep;
    }
    auto next = reset_first ? r.base : r.bound;
    if (reset_first)
    { /* a preset without ReAudition entries leaves ReAudition's bindings alone */
        bool rv = false;
        for (auto it = d[key].MemberBegin(); it != d[key].MemberEnd(); ++it)
            if (std::string_view(it->name.GetString()).starts_with("rv."))
                rv = true;
        if (!rv)
            for (std::size_t i = 0; i < r.list.size(); ++i)
                if (r.list[i].module == "ReAudition")
                    next[i] = r.bound[i];
    }
    for (auto it = d[key].MemberBegin(); it != d[key].MemberEnd(); ++it)
    {
        std::string id = current_action_id(it->name.GetString());
        auto found = r.index.find(id);
        if (found == r.index.end())
        {
            rep.unknown.push_back(id);
            continue;
        }
        int n = found->second;
        std::vector<Chord> chords;
        bool bad = false;
        auto take = [&](const rapidjson::Value &v) {
            if (!v.IsString())
            {
                bad = true;
                return;
            }
            Chord c;
            if (!parse(v.GetString(), c))
            {
                bad = true;
                return;
            }
            if (is_bound(c) && std::find(chords.begin(), chords.end(), c) == chords.end())
                chords.push_back(c);
        };
        if (it->value.IsArray())
            for (auto &v : it->value.GetArray())
                take(v);
        else
            take(it->value);
        if (!bad)
        {
            auto e = check(n, chords);
            if (!e.empty())
            {
                if (r.list[n].flags & Reserved)
                    continue;
                bad = true;
            }
        }
        if (bad)
        {
            rep.invalid.push_back(id);
            continue;
        }
        next[n] = std::move(chords);
        ++rep.applied;
    }
    r.bound = std::move(next);
    if (d.HasMember("name") && d["name"].IsString())
        r.preset = d["name"].GetString();
    else if (d.HasMember("preset") && d["preset"].IsString())
        r.preset = d["preset"].GetString();
    for (auto &[a, b] : all_conflicts())
        rep.conflicts.push_back(a + " and " + b);
    return rep;
}

// ---------- ReAudition section ----------
// ReAudition (Tk, modules/ReAudition/audio_authoring/reaudition_actions.py) stores its actions, custom actions and mouse
// modifiers in a "ReVerberate" object of this file (stored key, kept for saved files). Its catalog is registered here, module "ReAudition", so this page
// lists and rebinds them; their scopes are contextual and never activated, so they never fire inside ImGui.
void stamp_file()
{
    auto &r = reg();
    std::error_code ec;
    auto t = std::filesystem::last_write_time(r.file, ec);
    if (!ec)
        r.file_time = t;
}
void load_reaudition(const rapidjson::Value &doc)
{
    auto &r = reg();
    if (!doc.IsObject() || !doc.HasMember("ReVerberate") || !doc["ReVerberate"].IsObject())
        return;
    const auto &s = doc["ReVerberate"];
    if (s.HasMember("catalog") && s["catalog"].IsArray())
        for (auto &a : s["catalog"].GetArray())
        {
            if (!a.IsObject() || !a.HasMember("id") || !a["id"].IsString())
                continue;
            auto text = [&](const char *k) {
                return a.HasMember(k) && a[k].IsString() ? std::string(a[k].GetString()) : std::string{};
            };
            std::string context = text("context"), category = text("category"), label = text("label");
            std::string scope = context.empty() || context == "global" ? "reaudition" : "reaudition." + context;
            declare_scope(scope, true);
            Action action{text("id"),
                          (category.empty() ? "" : category + ": ") + (label.empty() ? text("id") : label),
                          "ReAudition",
                          scope,
                          {}};
            if (a.HasMember("defaults") && a["defaults"].IsArray())
                for (auto &c : a["defaults"].GetArray())
                    if (c.IsString())
                        action.defaults.emplace_back(c.GetString());
            register_action(std::move(action));
        }
    for (std::size_t i = 0; i < r.list.size(); ++i)
        if (r.list[i].module == "ReAudition")
            r.bound[i] = r.base[i];
    if (s.HasMember("overrides") && s["overrides"].IsObject())
        for (auto it = s["overrides"].MemberBegin(); it != s["overrides"].MemberEnd(); ++it)
        {
            auto found = r.index.find(std::string_view(it->name.GetString()));
            if (found == r.index.end() || r.list[found->second].module != "ReAudition")
                continue;
            std::vector<Chord> chords;
            auto take = [&](const rapidjson::Value &v) {
                Chord c;
                if (v.IsString() && parse(v.GetString(), c) && is_bound(c) &&
                    std::find(chords.begin(), chords.end(), c) == chords.end())
                    chords.push_back(c);
            };
            if (it->value.IsArray())
                for (auto &v : it->value.GetArray())
                    take(v);
            else
                take(it->value);
            r.bound[found->second] = std::move(chords);
        }
    for (std::size_t i = 0; i < r.list.size(); ++i)
        if (r.list[i].module == "ReAudition")
            r.rv_saved[r.list[i].id] = r.bound[i];
}
// Picks up changes ReAudition wrote while RUT runs.
void refresh_reaudition()
{
    auto &r = reg();
    if (r.file.empty())
        return;
    std::error_code ec;
    auto t = std::filesystem::last_write_time(r.file, ec);
    if (ec || t == r.file_time)
        return;
    r.file_time = t;
    bool ok = false;
    auto text = read_text(r.file, ok);
    if (!ok)
        return;
    rapidjson::Document d;
    d.Parse(text.c_str());
    if (!d.HasParseError())
        load_reaudition(d);
}
// Carries the file's ReAudition section into a new main document; only ReAudition bindings changed on this page
// since the section was read are written, everything else stays as ReAudition wrote it.
std::string with_reaudition(const std::string &main_json)
{
    auto &r = reg();
    bool ok = false;
    auto text = read_text(r.file, ok);
    if (!ok)
        return main_json;
    rapidjson::Document file;
    file.Parse(text.c_str());
    if (file.HasParseError() || !file.IsObject() || !file.HasMember("ReVerberate") || !file["ReVerberate"].IsObject())
        return main_json;
    rapidjson::Document out;
    out.Parse(main_json.c_str());
    if (out.HasParseError() || !out.IsObject())
        return main_json;
    auto &alloc = out.GetAllocator();
    rapidjson::Value s(file["ReVerberate"], alloc);
    if (!s.HasMember("overrides") || !s["overrides"].IsObject())
    {
        s.RemoveMember("overrides");
        s.AddMember("overrides", rapidjson::Value(rapidjson::kObjectType), alloc);
    }
    std::vector<std::string> listed;
    if (s.HasMember("catalog") && s["catalog"].IsArray())
        for (auto &a : s["catalog"].GetArray())
            if (a.IsObject() && a.HasMember("id") && a["id"].IsString())
                listed.emplace_back(a["id"].GetString());
    auto &o = s["overrides"];
    for (std::size_t i = 0; i < r.list.size(); ++i)
    {
        if (r.list[i].module != "ReAudition" || std::find(listed.begin(), listed.end(), r.list[i].id) == listed.end())
            continue;
        auto saved = r.rv_saved.find(r.list[i].id);
        if (saved != r.rv_saved.end() && saved->second == r.bound[i])
            continue;
        o.RemoveMember(r.list[i].id.c_str());
        if (r.bound[i] != r.base[i])
        {
            rapidjson::Value chords(rapidjson::kArrayType);
            for (auto &c : r.bound[i])
            {
                auto t = format(c);
                chords.PushBack(rapidjson::Value(t.c_str(), alloc), alloc);
            }
            o.AddMember(rapidjson::Value(r.list[i].id.c_str(), alloc), chords, alloc);
        }
        r.rv_saved[r.list[i].id] = r.bound[i];
    }
    out.AddMember("ReVerberate", s, alloc);
    rapidjson::StringBuffer sb;
    rapidjson::PrettyWriter<rapidjson::StringBuffer> w(sb);
    w.SetIndent(' ', 2);
    out.Accept(w);
    return sb.GetString();
}

constexpr std::string_view preset_default =
    R"({"format":"rut-keybindings","version":1,"name":"RUT default","bindings":{}})";
constexpr std::string_view preset_blender =
    R"({"format":"rut-keybindings","version":1,"name":"Blender-like","bindings":{
 "rebuild.edit.redo":["Ctrl+Shift+Z","Ctrl+Y"],"rebuild.edit.delete":["X","Delete"],
 "rebuild.view.focus":["KeypadDecimal","F"],
 "rebuild.fly.up":["E"],"rebuild.fly.down":["Q"],"camera.up":["E"],"camera.down":["Q"],
 "efct.redo":["Ctrl+Shift+Z","Ctrl+Y"],"rui.redo":["Ctrl+Shift+Z","Ctrl+Y"]}})";
constexpr std::string_view preset_hammer = R"({"format":"rut-keybindings","version":1,"name":"Hammer-like","bindings":{
 "rebuild.tool.select":["Shift+S"],"rebuild.tool.faces":["Shift+A"],"rebuild.tool.terrain":["Shift+B"],
 "rebuild.edit.ungroup":["Ctrl+U"],"rebuild.view.focus":["Ctrl+Shift+E","F"],"rebuild.view.grid":["Shift+R"],
 "rebuild.terrain.smaller":["Shift+LeftBracket"],"rebuild.terrain.larger":["Shift+RightBracket"]}})";
}

// Action ids renamed with their module; saved bindings and presets keep loading.
std::string current_action_id(std::string id)
{
    static constexpr std::pair<std::string_view, std::string_view> renamed[] = {
        {/*kRenamed*/ "explorer.", "research."},
        {/*kRenamed*/ "retriever.", "research."},
        {/*kRenamed*/ "rebuilder.", "rebuild."},
        {/*kRenamed*/ "sequence.", "redirect."}};
    for (auto [legacy, current] : renamed)
        if (id.starts_with(legacy))
            return std::string(current) + id.substr(legacy.size());
    return id;
}

// ---------- registry ----------
void register_action(Action action)
{
    auto &r = reg();
    int scope = scope_id(action.scope);
    std::vector<Chord> chords = parse_list(action.defaults);
    if (auto it = r.index.find(action.id); it != r.index.end())
    {
        int n = it->second;
        bool custom = r.bound[n] != r.base[n];
        r.base[n] = chords;
        if (!custom)
            r.bound[n] = chords;
        r.scope_of[n] = scope;
        r.list[n] = std::move(action);
        return;
    }
    r.index.emplace(action.id, static_cast<int>(r.list.size()));
    r.list.push_back(std::move(action));
    r.base.push_back(chords);
    r.bound.push_back(chords);
    r.scope_of.push_back(scope);
}
const std::vector<Action> &actions()
{
    ensure_builtins();
    return reg().list;
}
int find(std::string_view id)
{
    ensure_builtins();
    auto &r = reg();
    auto it = r.index.find(id);
    return it == r.index.end() ? -1 : it->second;
}
void declare_scope(std::string_view scope, bool contextual, std::vector<std::string> overlaps)
{
    auto &s = reg().scopes[scope_id(scope)];
    s.contextual = contextual;
    s.overlaps = std::move(overlaps);
}
void set_scope(std::string_view scope, bool active)
{
    auto &r = reg();
    auto it = r.scope_index.find(scope);
    if (it == r.scope_index.end())
    {
        ensure_builtins();
        it = r.scope_index.find(scope);
        if (it == r.scope_index.end())
            return;
    }
    auto &s = r.scopes[it->second];
    if (active)
    {
        s.context = ImGui::GetCurrentContext();
        s.frame = ImGui::GetFrameCount();
    }
    else
        s.frame = -1;
}
bool scopes_overlap(std::string_view a, std::string_view b)
{
    if (prefix_related("reaudition", a) != prefix_related("reaudition", b))
        return false; /* ReAudition keys only reach its Tk window */
    if (a == "global" || b == "global" || prefix_related(a, b))
        return true;
    auto &r = reg();
    for (auto [x, y] : {std::pair{a, b}, std::pair{b, a}})
        if (auto it = r.scope_index.find(x); it != r.scope_index.end())
            for (auto &o : r.scopes[it->second].overlaps)
                if (prefix_related(o, y))
                    return true;
    return false;
}

// ---------- queries ----------
bool take_trigger(int n)
{
    auto &r = reg();
    if (r.trigger != n)
        return false;
    const int f = ImGui::GetFrameCount();
    if (r.trigger_frame < 0)
    {
        if (ImGui::GetTime() > r.trigger_until)
        {
            r.trigger = -1;
            return false;
        }
        r.trigger_frame = f;
        return true;
    }
    if (r.trigger_frame == f)
        return true;
    r.trigger = -1;
    r.trigger_frame = -1;
    return false;
}
void claim(int n, const Chord &c)
{
    auto &r = reg();
    const int f = ImGui::GetFrameCount();
    if (r.claim_frame != f)
    {
        r.claim_frame = f;
        r.claims.clear();
    }
    r.claims.push_back({c.key, c.mods, n});
}
bool pressed(std::string_view id, bool repeat)
{
    int n = lookup(id);
    if (n < 0)
        return false;
    if (take_trigger(n))
        return true;
    if (!enabled(n))
        return false;
    for (auto &c : reg().bound[n])
    {
        if (!mods_match(c, n))
            continue;
        if (c.wheel)
        {
            if (ImGui::GetIO().MouseWheel * c.wheel > 0)
                return true;
            continue;
        }
        if (c.key)
        {
            if (ImGui::IsKeyPressed(static_cast<ImGuiKey>(c.key), repeat))
            {
                claim(n, c);
                return true;
            }
            continue;
        }
        for (int k = ImGuiKey_LeftCtrl; k <= ImGuiKey_RightSuper; ++k)
            if ((modifier_of(static_cast<ImGuiKey>(k)) & c.mods) &&
                ImGui::IsKeyPressed(static_cast<ImGuiKey>(k), repeat))
                return true;
    }
    return false;
}
bool down(std::string_view id)
{
    int n = lookup(id);
    if (n < 0 || !enabled(n))
        return false;
    for (auto &c : reg().bound[n])
    {
        if (!mods_match(c, n))
            continue;
        if (c.wheel)
        {
            if (ImGui::GetIO().MouseWheel * c.wheel > 0)
                return true;
            continue;
        }
        if (!c.key || ImGui::IsKeyDown(static_cast<ImGuiKey>(c.key)))
            return true;
    }
    return false;
}
bool held(std::string_view id)
{
    int n = lookup(id);
    if (n < 0)
        return false;
    const int mods = ImGui::GetIO().KeyMods & ImGuiMod_Mask_;
    for (auto &c : reg().bound[n])
    {
        if (c.wheel || !is_bound(c))
            continue;
        if ((mods & c.mods) == c.mods && (!c.key || ImGui::IsKeyDown(static_cast<ImGuiKey>(c.key))))
            return true;
    }
    return false;
}
float wheel(std::string_view id)
{
    int n = lookup(id);
    if (n < 0 || !enabled(n))
        return 0.f;
    for (auto &c : reg().bound[n])
        if (c.wheel && mods_match(c, n))
        {
            float v = ImGui::GetIO().MouseWheel * c.wheel;
            if (v > 0)
                return v;
        }
    return 0.f;
}
void trigger(std::string_view id, double seconds)
{
    int n = lookup(id);
    auto &r = reg();
    if (n < 0)
        return;
    r.trigger = n;
    r.trigger_frame = -1;
    r.trigger_until = ImGui::GetTime() + seconds;
}
bool trigger_pending()
{
    return reg().trigger >= 0;
}
void claim_chord(ImGuiKeyChord chord)
{
    claim(-1, {ImGuiKey(chord & ~ImGuiMod_Mask_), ImGuiKeyChord(chord & ImGuiMod_Mask_)});
}
bool chord_claimed(std::string_view id)
{
    int n = lookup(id);
    auto &r = reg();
    if (n < 0 || r.claim_frame != ImGui::GetFrameCount())
        return false;
    for (const auto &k : r.claims)
    {
        if (k.action == n)
            continue;
        for (auto &c : r.bound[n])
            if (c.key == k.key && c.mods == k.mods)
                return true;
    }
    return false;
}
// A chord as people name it: punctuation keys by their character, the mouse in words. format() stays the saved form.
static std::string printed(Chord c)
{
    static constexpr std::pair<ImGuiKey, const char *> glyphs[] = {
        {ImGuiKey_Apostrophe, "'"},   {ImGuiKey_Comma, ","},        {ImGuiKey_Minus, "-"},
        {ImGuiKey_Period, "."},       {ImGuiKey_Slash, "/"},        {ImGuiKey_Semicolon, ";"},
        {ImGuiKey_Equal, "="},        {ImGuiKey_LeftBracket, "["},  {ImGuiKey_Backslash, "\\"},
        {ImGuiKey_RightBracket, "]"}, {ImGuiKey_GraveAccent, "`"},  {ImGuiKey_MouseLeft, "Left mouse"},
        {ImGuiKey_MouseRight, "Right mouse"},   {ImGuiKey_MouseMiddle, "Middle mouse"},
        {ImGuiKey_KeypadEnter, "Keypad Enter"}, {ImGuiKey_PageUp, "Page Up"},
        {ImGuiKey_PageDown, "Page Down"},       {ImGuiKey_LeftArrow, "Left arrow"},
        {ImGuiKey_RightArrow, "Right arrow"},   {ImGuiKey_UpArrow, "Up arrow"},
        {ImGuiKey_DownArrow, "Down arrow"}};
    auto text = format(c);
    if (c.wheel)
        if (const auto at = text.rfind("Wheel"); at != text.npos)
            return text.substr(0, at) + (c.wheel > 0 ? "Wheel up" : "Wheel down");
    for (const auto &[key, glyph] : glyphs)
        if (c.key == key && !c.wheel)
            return text.substr(0, text.size() - std::strlen(ImGui::GetKeyName(key))) + glyph;
    return text;
}
std::string label(std::string_view id)
{
    int n = lookup(id);
    if (n < 0 || reg().bound[n].empty())
        return {};
    return printed(reg().bound[n].front());
}
std::string hint(std::string_view text, std::string_view id)
{
    auto l = label(id);
    return l.empty() ? std::string(text) : std::string(text) + " (" + l + ")";
}
std::string labels(std::string_view id)
{
    int n = lookup(id);
    if (n < 0 || reg().bound[n].empty())
        return "Unbound";
    std::string s;
    for (auto &c : reg().bound[n])
    {
        if (!s.empty())
            s += ", ";
        s += printed(c);
    }
    return s;
}

// ---------- bindings ----------
bool parse(std::string_view text, Chord &out)
{
    out = {};
    auto all = folded(text);
    if (all.empty() || all == "none" || all == "unbound")
        return true;
    std::size_t at = 0;
    while (true)
    {
        auto end = all.find('+', at);
        auto token = all.substr(at, end == all.npos ? all.npos : end - at);
        if (token.empty())
            return false;
        int mod = token == "ctrl" || token == "control"                  ? ImGuiMod_Ctrl
                  : token == "shift"                                     ? ImGuiMod_Shift
                  : token == "alt"                                       ? ImGuiMod_Alt
                  : token == "super" || token == "win" || token == "cmd" ? ImGuiMod_Super
                                                                         : 0;
        if (mod)
        {
            if (out.mods & mod)
                return false;
            out.mods |= mod;
        }
        else
        {
            if (out.key || out.wheel)
                return false;
            if (token == "wheelup")
                out.wheel = 1;
            else if (token == "wheeldown")
                out.wheel = -1;
            else
            {
                auto &names = key_names();
                auto it = names.find(token);
                if (it == names.end())
                    return false;
                out.key = it->second;
            }
        }
        if (end == all.npos)
            break;
        at = end + 1;
        if (at == all.size())
            return false;
    }
    return true;
}
std::string format(Chord c)
{
    std::string s;
    for (auto [mod, name] : {std::pair{ImGuiMod_Ctrl, "Ctrl"}, std::pair{ImGuiMod_Shift, "Shift"},
                             std::pair{ImGuiMod_Alt, "Alt"}, std::pair{ImGuiMod_Super, "Super"}})
        if (c.mods & mod)
        {
            if (!s.empty())
                s += '+';
            s += name;
        }
    const char *key = c.wheel > 0   ? "WheelUp"
                      : c.wheel < 0 ? "WheelDown"
                      : c.key       ? ImGui::GetKeyName(static_cast<ImGuiKey>(c.key))
                                    : "";
    if (*key)
    {
        if (!s.empty())
            s += '+';
        s += key;
    }
    return s.empty() ? "Unbound" : s;
}
const std::vector<Chord> &bindings(std::string_view id)
{
    static const std::vector<Chord> none;
    int n = lookup(id);
    return n < 0 ? none : reg().bound[n];
}
std::vector<Chord> defaults(std::string_view id)
{
    int n = lookup(id);
    return n < 0 ? std::vector<Chord>{} : reg().base[n];
}
bool set_bindings(std::string_view id, std::vector<Chord> chords, std::string &error)
{
    int n = lookup(id);
    if (n < 0)
    {
        error = "Unknown action " + std::string(id);
        return false;
    }
    std::vector<Chord> unique;
    for (auto &c : chords)
        if (is_bound(c) && std::find(unique.begin(), unique.end(), c) == unique.end())
            unique.push_back(c);
    auto e = check(n, unique);
    if (!e.empty())
    {
        error = e;
        return false;
    }
    reg().bound[n] = std::move(unique);
    error.clear();
    autosave();
    return true;
}
bool set_binding_text(std::string_view id, std::string_view text, std::string &error)
{
    std::vector<Chord> chords;
    std::size_t at = 0;
    while (at <= text.size())
    {
        auto end = text.find(',', at);
        auto part = text.substr(at, end == text.npos ? text.npos : end - at);
        Chord c;
        if (!parse(part, c))
        {
            error = "Cannot read shortcut \"" + std::string(part) + "\"";
            return false;
        }
        if (is_bound(c))
            chords.push_back(c);
        if (end == text.npos)
            break;
        at = end + 1;
    }
    return set_bindings(id, std::move(chords), error);
}
void reset(std::string_view id)
{
    int n = lookup(id);
    if (n < 0)
        return;
    reg().bound[n] = reg().base[n];
    autosave();
}
void reset_all()
{
    ensure_builtins();
    auto &r = reg();
    r.bound = r.base;
    r.preset = "RUT default";
    autosave();
}
std::vector<std::string> conflicts(std::string_view id)
{
    std::vector<std::string> out;
    int n = lookup(id);
    if (n < 0)
        return out;
    auto &r = reg();
    for (std::size_t j = 0; j < r.list.size(); ++j)
        if (static_cast<int>(j) != n && conflicting(std::size_t(n), j))
            out.push_back(r.list[j].id);
    return out;
}
std::vector<std::pair<std::string, std::string>> all_conflicts()
{
    ensure_builtins();
    auto &r = reg();
    std::vector<std::pair<std::string, std::string>> out;
    for (std::size_t i = 0; i < r.list.size(); ++i)
        for (std::size_t j = i + 1; j < r.list.size(); ++j)
            if (conflicting(i, j))
                out.emplace_back(r.list[i].id, r.list[j].id);
    return out;
}

// ---------- persistence ----------
void set_user_file(std::filesystem::path path)
{
    ensure_builtins();
    auto &r = reg();
    r.file = std::move(path);
    std::error_code ec;
    r.file_existed = std::filesystem::exists(r.file, ec);
    SetEnvironmentVariableW(L"RUT_KEYBINDINGS_FILE",
                            r.file.wstring().c_str()); /* ReAudition (child process) shares this file */
    std::string e;
    if (r.file_existed && !load_user(e))
        std::cerr << "Keyboard shortcuts: " << e << "\n";
}
const std::filesystem::path &user_file()
{
    return reg().file;
}
bool user_file_existed()
{
    return reg().file_existed;
}
bool save_user(std::string &error)
{
    auto &r = reg();
    if (r.file.empty())
    {
        error = "No settings file";
        return false;
    }
    if (!write_text(r.file, with_reaudition(to_json(r.preset, true)), error))
        return false;
    r.file_existed = true;
    stamp_file();
    return true;
}
bool load_user(std::string &error)
{
    auto &r = reg();
    bool ok = false;
    auto text = read_text(r.file, ok);
    if (!ok)
    {
        error = "Cannot read " + utf8(r.file);
        return false;
    }
    auto saved = r.bound;
    auto rep = apply_json(text, true);
    if (!rep.ok())
    {
        r.bound = saved;
        error = rep.error + " in " + utf8(r.file);
        return false;
    }
    {
        rapidjson::Document d;
        d.Parse(text.c_str());
        if (!d.HasParseError())
            load_reaudition(d);
    }
    stamp_file();
    error.clear();
    return true;
}
std::string export_json(std::string_view name)
{
    return to_json(name, false);
}
Report import_json(std::string_view json)
{
    auto rep = apply_json(json, true);
    if (rep.ok())
        autosave();
    return rep;
}
bool export_file(const std::filesystem::path &path, std::string_view name, std::string &error)
{
    return write_text(path, export_json(name), error);
}
Report import_file(const std::filesystem::path &path)
{
    bool ok = false;
    auto text = read_text(path, ok);
    if (!ok)
    {
        Report r;
        r.error = "Cannot read " + utf8(path);
        return r;
    }
    return import_json(text);
}
std::vector<Preset> builtin_presets()
{
    return {{"RUT default", preset_default}, {"Blender-like", preset_blender}, {"Hammer-like", preset_hammer}};
}
const std::string &active_preset()
{
    return reg().preset;
}
void suspend_frame()
{
    auto &r = reg();
    r.suspended_context = ImGui::GetCurrentContext();
    r.suspended_frame = ImGui::GetFrameCount();
}
bool capturing()
{
    return reg().capture >= 0;
}

// ---------- settings page ----------
namespace
{
struct Page
{
    std::string search, status;
    bool status_error = false;
    std::string module;
    bool first = true;
};
Page &page()
{
    static Page p;
    return p;
}
std::filesystem::path pick_json(bool save)
{
    // Extended-length buffer: the common dialog returns paths beyond MAX_PATH when long paths are enabled.
    std::wstring storage(32768, L'\0');
    if (save)
        storage.replace(0, 16, L"keybindings.json");
    wchar_t *buffer = storage.data();
    OPENFILENAMEW o{};
    o.lStructSize = sizeof(o);
    o.hwndOwner = GetActiveWindow();
    o.lpstrFilter = L"Keybinding presets (*.json)\0*.json\0All files\0*.*\0";
    o.lpstrFile = buffer;
    o.nMaxFile = DWORD(storage.size());
    o.lpstrDefExt = L"json";
    o.Flags = OFN_NOCHANGEDIR | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    return (save ? rsr::dialogs::save_file(&o) : rsr::dialogs::open_file(&o)) ? std::filesystem::path(buffer)
                                                                : std::filesystem::path{};
}
void report_status(const Report &rep, std::string_view what)
{
    auto &p = page();
    if (!rep.ok())
    {
        p.status = rep.error;
        p.status_error = true;
        return;
    }
    p.status = std::string(what) + ": " + std::to_string(rep.applied) + " bindings applied";
    p.status_error = false;
    auto list = [&](const char *title, const std::vector<std::string> &v) {
        if (v.empty())
            return;
        p.status += "\n" + std::string(title) + " (" + std::to_string(v.size()) + "): ";
        for (std::size_t i = 0; i < v.size() && i < 6; ++i)
        {
            if (i)
                p.status += ", ";
            p.status += v[i];
        }
        if (v.size() > 6)
            p.status += ", ...";
        p.status_error = true;
    };
    list("Unknown actions skipped", rep.unknown);
    list("Invalid entries skipped", rep.invalid);
    list("Conflicts", rep.conflicts);
}
bool can_capture_modifier(int n)
{
    auto &r = reg();
    if (r.list[n].flags & Hold)
        return true;
    for (auto &c : r.base[n])
        if (modifier_only(c))
            return true;
    return false;
}
void run_capture()
{
    auto &r = reg();
    if (r.capture < 0)
        return;
    int n = r.capture;
    auto finish = [&] {
        r.capture = -1;
        suspend_frame();
    };
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false))
    {
        finish();
        return;
    }
    if (ImGui::GetFrameCount() <= r.capture_frame)
        return;
    auto &io = ImGui::GetIO();
    const int mods = io.KeyMods & ImGuiMod_Mask_;
    if (ImGui::IsKeyPressed(ImGuiKey_Backspace, false) && !mods)
    {
        std::string e;
        set_bindings(r.list[n].id, {}, e);
        finish();
        return;
    }
    Chord c;
    c.mods = mods;
    if (io.MouseWheel != 0)
        c.wheel = io.MouseWheel > 0 ? 1 : -1;
    else
        for (int k = ImGuiKey_NamedKey_BEGIN; k < ImGuiKey_ReservedForModCtrl; ++k)
        {
            if (!bindable_key(k) || k == ImGuiKey_Escape)
                continue;
            if (ImGui::IsKeyPressed(static_cast<ImGuiKey>(k), false))
            {
                c.key = k;
                break;
            }
        }
    if (c.key == ImGuiKey_MouseLeft && !mods)
    {
        finish();
        return;
    } // a plain click elsewhere cancels
    if (!c.key && !c.wheel)
    {
        if (mods && can_capture_modifier(n))
        {
            r.capture_mods |= mods;
            return;
        }
        if (!mods && r.capture_mods)
        {
            c.mods = r.capture_mods;
        }
        else
            return;
    }
    std::vector<Chord> next = r.capture_append ? r.bound[n] : std::vector<Chord>{};
    next.push_back(c);
    std::string e;
    if (!set_bindings(r.list[n].id, next, e))
    {
        page().status = e;
        page().status_error = true;
    }
    finish();
}
}

void draw_settings(std::string_view module_filter)
{
    ensure_builtins();
    auto &r = reg();
    auto &p = page();
    if (p.first)
    {
        p.first = false;
        p.module = std::string(module_filter);
    }
    refresh_reaudition();
    run_capture();
    const float em = ImGui::GetFontSize();
    ImGui::SetNextItemWidth(std::max(10 * em, ImGui::GetContentRegionAvail().x - 30 * em));
    ImGui::InputTextWithHint("##key-search", "Search actions or keys", &p.search);
    RSR_TUT_STRING("settings.keys.search", &p.search);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(10 * em);
    if (ImGui::BeginCombo("##key-preset", r.preset.c_str()))
    {
        for (auto &preset : builtin_presets())
            if (ImGui::Selectable(std::string(preset.name).c_str(), r.preset == preset.name))
                report_status(import_json(preset.json), std::string(preset.name));
        ImGui::EndCombo();
    }
    RSR_TUT_TARGET("settings.keys.preset");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Apply a built-in preset");
    ImGui::SameLine();
    const bool exportKeys = ImGui::Button("Export...");
    RSR_TUT_TARGET("settings.keys.export");
    if (exportKeys)
    {
        auto path = pick_json(true);
        std::string e;
        if (!path.empty())
        {
            if (export_file(path, r.preset, e))
            {
                p.status = "Exported to " + utf8(path);
                p.status_error = false;
            }
            else
            {
                p.status = e;
                p.status_error = true;
            }
        }
    }
    ImGui::SameLine();
    const bool importKeys = ImGui::Button("Import...");
    RSR_TUT_TARGET("settings.keys.import");
    if (importKeys)
    {
        auto path = pick_json(false);
        if (!path.empty())
            report_status(import_file(path), "Imported " + utf8(path.filename()));
    }
    ImGui::SameLine();
    const bool resetKeys = ImGui::Button("Reset all");
    RSR_TUT_TARGET("settings.keys.reset");
    if (resetKeys)
    {
        reset_all();
        p.status = "All shortcuts reset to defaults";
        p.status_error = false;
    }
    if (r.capture >= 0)
        ImGui::TextColored({1.f, .8f, .3f, 1.f}, "Press a shortcut for %s. Esc cancels, Backspace clears.",
                           r.list[r.capture].label.c_str());
    else
        ImGui::TextDisabled("Click to change, right-click to add");
    if (!p.status.empty())
    {
        if (p.status_error)
            ImGui::TextColored({1.f, .6f, .3f, 1.f}, "%s", p.status.c_str());
        else
            ImGui::TextDisabled("%s", p.status.c_str());
    }
    // Group by module in registration order.
    std::vector<std::string> modules;
    for (auto &a : r.list)
        if (std::find(modules.begin(), modules.end(), a.module) == modules.end())
            modules.push_back(a.module);
    const auto needle = folded(p.search);
    for (auto &module : modules)
    {
        std::vector<int> rows;
        for (std::size_t i = 0; i < r.list.size(); ++i)
        {
            if (r.list[i].module != module)
                continue;
            if (!needle.empty())
            {
                auto hay =
                    folded(r.list[i].label + " " + r.list[i].id + " " + r.list[i].module + " " + labels(r.list[i].id));
                if (hay.find(needle) == hay.npos)
                    continue;
            }
            rows.push_back(static_cast<int>(i));
        }
        if (rows.empty())
            continue;
        if (!needle.empty())
            ImGui::SetNextItemOpen(true, ImGuiCond_Always);
        else if (!p.module.empty())
            ImGui::SetNextItemOpen(module == p.module, ImGuiCond_Appearing);
        else
            ImGui::SetNextItemOpen(true, ImGuiCond_Appearing);
        if (!ImGui::CollapsingHeader(module.c_str()))
            continue;
        if (ImGui::BeginTable(module.c_str(), 3,
                              ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_PadOuterX))
        {
            ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthStretch, 1.6f);
            ImGui::TableSetupColumn("Shortcut", ImGuiTableColumnFlags_WidthStretch, 1.f);
            ImGui::TableSetupColumn("##reset", ImGuiTableColumnFlags_WidthFixed, 4.5f * em);
            for (int n : rows)
            {
                auto &a = r.list[n];
                ImGui::PushID(n);
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(a.label.c_str());
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("%s", a.id.c_str());
                auto clash = conflicts(a.id);
                if (!clash.empty())
                {
                    std::string names;
                    for (auto &c : clash)
                    {
                        int m = find(c);
                        if (!names.empty())
                            names += ", ";
                        names += m >= 0 ? r.list[m].label + " (" + r.list[m].module + ")" : c;
                    }
                    ImGui::TextColored({1.f, .6f, .3f, 1.f}, "Also used by %s", names.c_str());
                }
                ImGui::TableNextColumn();
                if (a.flags & Reserved)
                {
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextDisabled("%s (fixed)", labels(a.id).c_str());
                }
                else
                {
                    const bool active = r.capture == n;
                    if (active)
                        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
                    if (ImGui::Button(active ? "Press a shortcut..." : labels(a.id).c_str(), {-1, 0}))
                    {
                        r.capture = n;
                        r.capture_frame = ImGui::GetFrameCount();
                        r.capture_mods = 0;
                        r.capture_append = false;
                    }
                    if (ImGui::IsItemClicked(ImGuiMouseButton_Right))
                    {
                        r.capture = n;
                        r.capture_frame = ImGui::GetFrameCount();
                        r.capture_mods = 0;
                        r.capture_append = true;
                    }
                    if (active)
                        ImGui::PopStyleColor();
                }
                ImGui::TableNextColumn();
                if (!(a.flags & Reserved) && r.bound[n] != r.base[n])
                {
                    if (ImGui::SmallButton("Reset"))
                        reset(a.id);
                    if (ImGui::IsItemHovered())
                        ImGui::SetTooltip("Default: %s",
                                          r.base[n].empty() ? "Unbound" : format(r.base[n].front()).c_str());
                }
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
    }
}

// ---------- headless self-test ----------
int self_test()
{
    ImGuiContext *previous = ImGui::GetCurrentContext();
    ImGuiContext *context = ImGui::CreateContext();
    auto &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.DisplaySize = {640, 480};
    io.DeltaTime = 1.f / 60;
    unsigned char *pixels{};
    int w{}, h{};
    io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
    std::vector<std::string> failures;
    auto expect = [&](bool ok, const char *what) {
        if (!ok)
            failures.emplace_back(what);
    };
    auto dir =
        std::filesystem::temp_directory_path() / ("rut-keybindings-test-" + std::to_string(GetCurrentProcessId()));
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    auto saved_file = reg().file;
    // defaults
    reg().file.clear();
    reset_all();
    expect(label("rebuild.edit.undo") == "Ctrl+Z", "default undo");
    expect(labels("efct.redo") == "Ctrl+Y, Ctrl+Shift+Z", "multiple default bindings");
    expect(label("rebuild.fly.activate") == "Right mouse", "mouse button default");
    expect(label("rebuild.grid.increase") == "Shift+Wheel up", "wheel default");
    expect(labels("app.command_palette") == "F3, Ctrl+F" && label("rebuild.view.quick_tools").empty(),
           "command palette on F3 and Ctrl+F, quick tools absorbed");
    expect(all_conflicts().empty(), "defaults have no conflicts");
    Chord c;
    expect(parse("ctrl + shift + s", c) && format(c) == "Ctrl+Shift+S", "parse and format");
    expect(!parse("Ctrl+Ctrl+S", c) && !parse("Ctrl+Nope", c) && !parse("A+B", c), "reject invalid chords");
    // rebind, save, reload
    set_user_file(dir / "keybindings.json");
    std::string e;
    expect(set_binding_text("rebuild.edit.undo", "Ctrl+Alt+Z, F9", e), "rebind");
    expect(!set_binding_text("rebuild.tool.move", "Escape", e), "escape reserved");
    expect(!set_binding_text("rebuild.edit.cancel", "F1", e), "reserved action");
    expect(std::filesystem::exists(dir / "keybindings.json"), "autosave");
    {
        bool ok = false;
        auto text = read_text(dir / "keybindings.json", ok);
        expect(ok && text.find("rebuild.edit.undo") != text.npos && text.find("rebuild.edit.redo") == text.npos,
               "only overrides stored");
    }
    reg().bound = reg().base;
    expect(load_user(e) && labels("rebuild.edit.undo") == "Ctrl+Alt+Z, F9", "reload");
    // matching through the ImGui input queue
    {
        ImGui::NewFrame();
        ImGui::EndFrame();
        io.AddKeyEvent(ImGuiMod_Ctrl, true);
        io.AddKeyEvent(ImGuiKey_LeftCtrl, true);
        io.AddKeyEvent(ImGuiMod_Alt, true);
        io.AddKeyEvent(ImGuiKey_LeftAlt, true);
        io.AddKeyEvent(ImGuiKey_Z, true);
        ImGui::NewFrame();
        set_scope("rebuild.viewport", true);
        expect(pressed("rebuild.edit.undo"), "rebound chord matches");
        expect(!pressed("rebuild.view.wireframe"), "exact modifiers");
        set_scope("rebuild.viewport", false);
        expect(!pressed("rebuild.edit.undo"), "contextual scope inactive");
        expect(held("rebuild.select.toggle") && held("rebuild.move.bypass_snap") &&
                   !held("rebuild.gizmo.uniform"),
               "held modifiers");
        ImGui::EndFrame();
        io.AddKeyEvent(ImGuiKey_Z, false);
        io.AddKeyEvent(ImGuiKey_LeftAlt, false);
        io.AddKeyEvent(ImGuiMod_Alt, false);
        io.AddKeyEvent(ImGuiKey_LeftCtrl, false);
        io.AddKeyEvent(ImGuiMod_Ctrl, false);
        io.AddKeyEvent(ImGuiMod_Shift, true);
        io.AddKeyEvent(ImGuiKey_LeftShift, true);
        io.AddKeyEvent(ImGuiKey_W, true);
        ImGui::NewFrame();
        set_scope("rebuild.viewport", true);
        set_scope("rebuild.fly", true);
        expect(down("rebuild.fly.forward"), "fly key tolerates boost");
        expect(down("rebuild.fly.boost"), "modifier-only hold");
        expect(!pressed("rebuild.tool.select"), "Shift+W is not W");
        ImGui::EndFrame();
        io.AddKeyEvent(ImGuiKey_W, false);
        io.AddKeyEvent(ImGuiKey_LeftShift, false);
        io.AddKeyEvent(ImGuiMod_Shift, false);
        ImGui::NewFrame();
        ImGui::EndFrame();
    }
    // conflicts
    expect(set_binding_text("rebuild.tool.select", "Q", e), "rebind into conflict");
    {
        auto cl = conflicts("rebuild.tool.select");
        expect(std::find(cl.begin(), cl.end(), "rebuild.tool.move") != cl.end(), "conflict detected");
        expect(std::find(cl.begin(), cl.end(), "rebuild.fly.up") == cl.end(), "no conflict across exclusive scopes");
    }
    expect(set_binding_text("rebuild.tool.select", "W", e), "restore");
    {
        auto cl = conflicts("rebuild.modal.axis_z");
        expect(cl.empty(), "modal axis keys do not conflict with viewport keys");
    }
    // export, import, presets
    expect(export_file(dir / "preset.json", "Test preset", e), "export");
    reset_all();
    expect(label("rebuild.edit.undo") == "Ctrl+Z", "reset all");
    {
        auto rep = import_file(dir / "preset.json");
        expect(rep.ok() && rep.unknown.empty() && rep.invalid.empty() &&
                   labels("rebuild.edit.undo") == "Ctrl+Alt+Z, F9" && active_preset() == "Test preset",
               "import exported preset");
    }
    {
        auto rep = import_json(
            R"({"format":"rut-keybindings","version":1,"name":"bad","bindings":{"nope.action":["A"],)"
            R"("rebuild.tool.move":["Ctrl+Ctrl"],"rebuild.tool.rotate":["Q"]}})");
        expect(rep.ok() && rep.unknown.size() == 1 && rep.invalid.size() == 1 && !rep.conflicts.empty(),
               "import reports unknown, invalid and conflicting entries");
    }
    {
        auto rep = import_json("{\"bindings\":{}}");
        expect(!rep.ok(), "reject foreign json");
    }
    for (auto &preset : builtin_presets())
    {
        auto rep = import_json(preset.json);
        if (!rep.ok() || !rep.unknown.empty() || !rep.invalid.empty() || !rep.conflicts.empty())
        {
            failures.push_back("preset " + std::string(preset.name) + " " + rep.error +
                               (rep.conflicts.empty() ? "" : " conflict " + rep.conflicts.front()) +
                               (rep.invalid.empty() ? "" : " invalid " + rep.invalid.front()) +
                               (rep.unknown.empty() ? "" : " unknown " + rep.unknown.front()));
        }
    }
    expect(import_json(preset_blender).ok() && labels("rebuild.edit.delete") == "X, Delete",
           "blender preset applied");
    // ReAudition section shared with the Tk editor
    {
        auto file = dir / "shared.json";
        write_text(
            file,
            R"({"format":"rut-keybindings","version":1,"preset":"Blender-like",
   "overrides":{"rebuild.tool.move":["G"]},
   "ReVerberate":{"format":"rut-keybindings","version":1,"preset":"REAPER-like",
   "overrides":{"rv.edit.split":["Ctrl+K"]},
   "custom_actions":[{"id":"rv.custom.x","label":"X","context":"global","steps":["rv.edit.split"]}],
   "mouse_modifiers":{"waveform.fade|Alt":"none"},
   "catalog":[{"id":"rv.edit.split","label":"Split","category":"Editing","context":"lanes","defaults":["S"]},
    {"id":"rv.edit.undo","label":"Undo","category":"Editing","context":"global","defaults":["Ctrl+Z"]},
    {"id":"rv.edit.mute","label":"Mute","category":"Mixer","context":"mixer","defaults":["M"]},
    {"id":"rv.marker.add","label":"Add marker","category":"Markers","context":"lanes","defaults":["M"]},
    {"id":"rv.custom.x","label":"X","category":"Custom","context":"global","defaults":[]}]}})",
            e);
        set_user_file(file);
        expect(find("rv.edit.split") >= 0 && labels("rv.edit.split") == "Ctrl+K" && label("rv.edit.undo") == "Ctrl+Z" &&
                   actions()[find("rv.edit.split")].module == "ReAudition",
               "reaudition catalog loaded");
        expect(conflicts("rv.edit.undo").empty() && conflicts("rv.edit.mute").empty(),
               "reaudition scopes isolated from RUT and per context");
        expect(set_binding_text("rv.edit.mute", "Ctrl+K", e) && conflicts("rv.edit.mute").empty(),
               "mixer vs lanes no conflict");
        expect(set_binding_text("rv.edit.undo", "Ctrl+K", e) && !conflicts("rv.edit.undo").empty(),
               "reaudition global overlaps its contexts");
        bool ok = false;
        auto saved = read_text(file, ok);
        rapidjson::Document d;
        d.Parse(saved.c_str());
        expect(ok && !d.HasParseError() && d.HasMember("ReVerberate") && !d["overrides"].HasMember("rv.edit.mute"),
               "main overrides exclude reaudition");
        expect(d["ReVerberate"]["overrides"].HasMember("rv.edit.mute") &&
                   d["ReVerberate"]["overrides"].HasMember("rv.edit.split") &&
                   d["ReVerberate"]["custom_actions"].Size() == 1 &&
                   d["ReVerberate"]["mouse_modifiers"].HasMember("waveform.fade|Alt") &&
                   std::string_view(d["ReVerberate"]["preset"].GetString()) == "REAPER-like",
               "section kept and updated");
        expect(import_json(preset_hammer).ok() && labels("rv.edit.mute") == "Ctrl+K",
               "RUT presets leave reaudition bindings");
        reg().bound[find("rv.edit.split")] = {};
        load_user(e);
        expect(labels("rv.edit.split") == "Ctrl+K", "reload section");
    }
    reset_all();
    reg().file = saved_file;
    std::filesystem::remove_all(dir, ec);
    ImGui::DestroyContext(context);
    ImGui::SetCurrentContext(previous);
    std::cout << "{\"passed\":" << (failures.empty() ? "true" : "false")
              << ",\"suite\":\"keybindings\",\"actions\":" << actions().size() << ",\"failures\":[";
    for (std::size_t i = 0; i < failures.size(); ++i)
        std::cout << (i ? "," : "") << "\"" << failures[i] << "\"";
    std::cout << "]}\n";
    return failures.empty() ? 0 : 1;
}
}
