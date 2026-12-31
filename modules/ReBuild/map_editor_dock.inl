// Docking host (ui1 WP0; owned by WP0 or the integrator). Included at the end of map_editor.cpp's anonymous namespace.
// The dock space ###ReBuildDock replaces the former three-column table whenever ImGui docking is enabled (the app).
// With docking off (headless tests, map-editor-render) draw_map_editor keeps the legacy table, so captures are
// unchanged. DockBuilder runs only on a preset change, Reset or a missing node; never per frame.
/* WP4 (upal): ReBuild's part of the app-wide command palette (engine/ui_command_palette.cpp). Marks the "rebuild"
   context every frame and registers once: tools (current mode first, absorbing the old Space quick tool selector), view
   settings with live values, panels, property tabs, workspaces and layout presets. Every other ReBuild shortcut
   action is listed from the keybinding registry automatically. */
void command_palette_frame(State &s)
{
    namespace pal = ::rsr::ui::palette;
    using ::rsr::ui::Icon;
    static State *cur = nullptr;
    cur = &s;
    pal::set_context("rebuild");
    const auto &entities = s.editor.document().entities;
    pal::set_entities({entities.data(), entities.size(), &s,
                       [](void *user, std::size_t i) {
                           const auto &e = static_cast<State *>(user)->editor.document().entities[i];
                           std::string label =
                               e.property(is_editor_brush_group(e) ? "_editor_group_name" : "classname");
                           if (label.empty())
                               label = "Entity";
                           const auto target = e.property("targetname");
                           if (!target.empty())
                               label += " " + std::string(target);
                           return label + " #" + std::to_string(e.id);
                       },
                       nullptr,
                       [](void *user, std::size_t i) {
                           auto &st = *static_cast<State *>(user);
                           scene_select(st, st.editor.document().entities[i].id);
                       }},
                      s.editor.revision(), [](void *user, std::size_t i) {
                          auto &st = *static_cast<State *>(user);
                          const auto id = st.editor.document().entities[i].id;
                          st.editor.select(id, false);
                          selection_changed(st);
                          focus_prop_tab(st, PropTab::Object);
                      });
    static bool registered = false;
    if (registered)
        return;
    registered = true;
    auto entry = [](std::string id, std::string label, std::string group, pal::Kind kind, Icon icon,
                    std::function<void()> run, std::string action = {}, PropTab tab = PropTab::Tool) {
        pal::Entry e;
        e.id = std::move(id);
        e.label = std::move(label);
        e.group = std::move(group);
        e.action = std::move(action);
        e.context = "rebuild";
        e.kind = kind;
        e.icon = icon;
        e.run = std::move(run);
        if (kind == pal::Kind::Tool)
        {
            const bool terrain = tab == PropTab::Terrain;
            e.current_mode = [terrain] {
                return terrain == (map_layout::active_workspace() == map_layout::Workspace::Terrain ||
                                   cur->sculpt_mode || cur->authoring == AuthoringMode::TerrainPaint);
            };
            e.open_panel = [tab, activate = e.run] {
                activate();
                focus_prop_tab(*cur, tab);
            };
        }
        else if (tab != PropTab::Tool)
            e.open_panel = [tab] {
                focus_prop_tab(*cur, tab);
            };
        return e;
    };
    // Tools come from the tool registry (map_editor_tools.inl), as the strip and the keymap.
    for (const auto &t : tool_registry())
    {
        const bool terrain_tool = t.strip == ToolDef::Terrain || t.panel == PropTab::Terrain;
        pal::add(entry(
            "rebuild." + t.action, t.active ? t.name + " tool" : t.name, terrain_tool ? "Terrain" : "Tool",
            t.active ? pal::Kind::Tool : pal::Kind::Command, t.palette_icon, [&t] { invoke_tool(*cur, t); },
            "rebuild." + t.action, t.panel));
    }
    pal::add(entry(
        "rebuild.stitch", "Stitch terrain tiles", "Terrain", pal::Kind::Command, Icon::Grid,
        [] {
            cur->authoring_page = 0;
            focus_prop_tab(*cur, PropTab::Authoring);
        },
        {}, PropTab::Authoring));
    auto setting = [&](const char *id, const char *label, Icon icon, void (*toggle)(State &),
                       bool (*get)(const State &)) {
        auto e = entry(id, label, "View", pal::Kind::Setting, icon, [toggle] { toggle(*cur); }, id, PropTab::View);
        e.keep_open = true;
        e.value = [get](char *t, int n) {
            std::snprintf(t, std::size_t(n), "%s", get(*cur) ? "On" : "Off");
        };
        pal::add(std::move(e));
    };
    setting(
        "rebuild.view.grid", "Grid", Icon::Grid,
        [](State &st) {
            st.show_grid = !st.show_grid;
            refresh_background_grid(st);
        },
        [](const State &st) { return st.show_grid; });
    setting(
        "rebuild.view.wireframe", "Wireframe", Icon::Cube,
        [](State &st) {
            st.wire = !st.wire;
            changed(st);
        },
        [](const State &st) { return st.wire; });
    setting(
        "rebuild.view.culling", "Visibility culling", Icon::Eye,
        [](State &st) { st.effects.culling = !st.effects.culling; },
        [](const State &st) { return bool(st.effects.culling); });
    setting(
        "rebuild.view.reflections", "Live reflections", Icon::Sphere,
        [](State &st) { st.effects.live_reflections = !st.effects.live_reflections; },
        [](const State &st) { return bool(st.effects.live_reflections); });
    setting(
        "rebuild.view.props", "Show static props", Icon::Eye,
        [](State &st) { st.effects.hide_props = !st.effects.hide_props; },
        [](const State &st) { return !st.effects.hide_props; });
    {
        auto e = entry(
            "rebuild.view.shadow_quality", "Shadow quality", "Lit view", pal::Kind::Setting, Icon::Grid,
            [] {
                auto &resolution = cur->effects.shadow_resolution;
                resolution = resolution >= 4096 ? 256 : resolution * 2;
            },
            {}, PropTab::View);
        e.keep_open = true;
        e.value = [](char *value, int n) {
            const auto size = cur->effects.shadow_resolution;
            std::snprintf(value, std::size_t(n), "%s",
                          size <= 256    ? "Low"
                          : size <= 512  ? "Medium"
                          : size <= 1024 ? "High"
                          : size <= 2048 ? "Very high"
                                         : "Ultra");
        };
        pal::add(std::move(e));
    }
    {
        auto e = entry(
            "rebuild.view.snapping", "Toggle snapping", "Command", pal::Kind::Command, Icon::Magnet,
            [] { cur->move_grid = !cur->move_grid; }, "rebuild.view.snapping");
        e.enabled = [] {
            return cur->drag_axis < 0;
        };
        pal::add(std::move(e));
    }
    {
        auto e = entry("rebuild.authoring.sky", "Skybox", "Authoring", pal::Kind::Panel, Icon::Sun, [] {
            activate_authoring(*cur, AuthoringMode::None);
            cur->authoring_page = 2;
            focus_prop_tab(*cur, PropTab::Authoring);
        });
        pal::add(std::move(e));
    }
    for (int i = 1; i < map_layout::panel_count; ++i)
    {
        if (MapPanel(i) == MapPanel::ActivityBar)
            continue;
        const auto &info = map_layout::panel_info(MapPanel(i));
        pal::add(entry(std::string("rebuild.panel.") + info.key, info.title, "Panel", pal::Kind::Panel, Icon::Layers,
                       [i] { focus_panel(*cur, MapPanel(i)); }));
    }
    for (int i = 0; i < int(map_layout::PropTab::Count); ++i)
    {
        const char *name = map_layout::prop_tab_name(map_layout::PropTab(i));
        pal::add(entry(std::string("rebuild.props.") + name, "Open " + std::string(name) + " properties",
                       "Properties", pal::Kind::Panel, i == int(PropTab::Surface) ? Icon::Folder : Icon::Sliders,
                       [i] { focus_prop_tab(*cur, map_layout::PropTab(i)); }));
    }
    for (int i = 0; i < map_layout::workspace_count; ++i)
    {
        const char *name = map_layout::workspace_name(map_layout::Workspace(i));
        pal::add(entry(std::string("rebuild.workspace.") + name, std::string(name) + " workspace", "Workspace",
                       pal::Kind::Command, Icon::Home, [i] { switch_workspace(*cur, map_layout::Workspace(i)); }));
    }
    for (const auto &preset : map_layout::builtin_presets())
    {
        const std::string name = preset.name;
        pal::add(entry("rebuild.layout." + name, name + " layout", "Layout", pal::Kind::Command, Icon::Grid,
                       [name] { map_layout::select_preset(name); }));
    }
    {
        auto e = entry("rebuild.layout.floating", "Floating panels", "Layout", pal::Kind::Setting, Icon::Layers,
                       [] { map_layout::set_floating(!map_layout::floating()); });
        e.keep_open = true;
        e.value = [](char *t, int n) {
            std::snprintf(t, std::size_t(n), "%s", map_layout::floating() ? "On" : "Off");
        };
        pal::add(std::move(e));
    }
    {
        auto e = entry("rebuild.layout.preset", "Layout preset", "Layout", pal::Kind::Setting, Icon::Grid, [] {
            auto list = map_layout::presets();
            if (list.empty())
                return;
            std::size_t at = 0;
            for (std::size_t k = 0; k < list.size(); ++k)
                if (list[k]->name == map_layout::active_preset().name)
                    at = k;
            map_layout::select_preset(list[(at + 1) % list.size()]->name);
        });
        e.keep_open = true;
        e.keywords = "studio workspace canvas workbench next";
        e.value = [](char *t, int n) {
            std::snprintf(t, std::size_t(n), "%s", map_layout::active_preset().name.c_str());
        };
        pal::add(std::move(e));
    }
}

bool content_column(const map_layout::Preset &p)
{
    return p.at(MapPanel::Content).slot == Slot::Rail;
}
Slot content_toggle_slot()
{
    const auto &p = map_layout::active_preset();
    return shared_tools(p) ? Slot::Left : content_column(p) ? Slot::Rail : Slot::Bottom;
}
Arrangement effective_arrangement(const State &s, const map_layout::Preset &preset, int i)
{
    auto &rt = layout_rt;
    if (i == int(MapPanel::Viewport))
        return Arrangement::Docked;
    if (rt.hide_all)
        return Arrangement::Hidden;
    const auto a = rt.arrangement[std::size_t(i)];
    if (map_layout::panel_info(MapPanel(i)).on_demand)
        return !blend_paint::picker_open(s) ? Arrangement::Hidden
               : a == Arrangement::Floating ? a
                                            : Arrangement::Docked;
    const auto slot = preset.panels[std::size_t(i)].slot;
    if (map_layout::floating() && preset.name == "Studio" && MapPanel(i) == MapPanel::Outliner && !rt.pinned[i])
    {
        if (rt.slot_hidden[int(Slot::Left)])
            return Arrangement::Hidden;
        return a == Arrangement::Hidden ? a : Arrangement::Floating;
    }
    if (rt.slot_hidden[std::size_t(slot)])
        return Arrangement::Hidden;
    if (slot == Slot::Rail && content_column(preset))
        return a;
    if (shared_tools(preset) && slot == Slot::Left && MapPanel(i) != MapPanel::Place)
        return a;
    if (slot == Slot::Bottom && i != int(rt.drawer) &&
        (map_layout::floating() ||
         (preset.bottom_full_width && preset.at(MapPanel::Content).slot == Slot::Bottom &&
          (MapPanel(i) == MapPanel::Content || MapPanel(i) == MapPanel::Log || MapPanel(i) == MapPanel::Problems))))
        return Arrangement::Hidden;
    if (a == Arrangement::Docked && map_layout::floating() && !rt.pinned[std::size_t(i)] &&
        map_layout::panel_info(MapPanel(i)).can_float)
        return Arrangement::Floating;
    return a;
}
void apply_preset(const map_layout::Preset &p)
{
    auto &rt = layout_rt;
    for (int i = 0; i < map_layout::panel_count; ++i)
    {
        // Floating in a preset of docked panels is this panel's own choice; a floating preset floats the rest itself.
        const auto a = p.panels[std::size_t(i)].arrangement;
        rt.arrangement[std::size_t(i)] = a == Arrangement::Floating && p.floating ? Arrangement::Docked : a;
        rt.cards[std::size_t(i)] = p.panels[std::size_t(i)].card;
    }
    rt.pinned = {};
    rt.arranged.reset();
    rt.slot_hidden = {};
    rt.expanded = false;
    rt.drawer = MapPanel::Content;
    rt.hide_all = false;
    rt.cards_dirty = true;
    rt.applied = true;
    rt.applied_preset = p.name;
}
/* The preset as currently arranged (user toggles applied), for building the dock tree. */
map_layout::Preset runtime_preset(const map_layout::Preset &p)
{
    auto out = p;
    for (int i = 1; i < map_layout::panel_count; ++i)
    {
        auto &a = out.panels[std::size_t(i)].arrangement;
        a = layout_rt.arrangement[std::size_t(i)] == Arrangement::Docked ? Arrangement::Docked : Arrangement::Hidden;
    }
    return out;
}
void select_panel_tab(const char *window)
{
    if (auto *w = ImGui::FindWindowByName(window); w && w->DockNode && w->DockNode->TabBar)
    {
        ImGui::SetWindowFocus(window);
        w->DockNode->TabBar->NextSelectedTabId = w->TabId;
    }
}
#include "map_editor_tool_rail.inl"
void draw_activity_bar(State &s)
{
    if (tool_rail_shown())
    {
        draw_tool_rail(s);
        return;
    }
    auto &rt = layout_rt;
    const auto &preset = map_layout::active_preset();
    const float w = std::max(24.f, ImGui::GetContentRegionAvail().x);
    for (int i = 1; i < map_layout::panel_count; ++i)
    {
        const auto slot = preset.panels[std::size_t(i)].slot;
        if ((slot != Slot::Left && slot != Slot::LeftBottom) || rt.arrangement[std::size_t(i)] != Arrangement::Docked)
            continue;
        const auto &info = map_layout::panel_info(MapPanel(i));
        auto *win = ImGui::FindWindowByName(info.window);
        const bool active = !rt.slot_hidden[std::size_t(slot)] && win && win->DockIsActive && win->DockNode &&
                            (!win->DockNode->TabBar || win->DockNode->TabBar->SelectedTabId == win->TabId);
        SI glyph = MapPanel(i) == MapPanel::Outliner  ? SI::Entity
                   : MapPanel(i) == MapPanel::Content ? SI::Layer
                   : MapPanel(i) == MapPanel::Log     ? SI::Annotate
                   : MapPanel(i) == MapPanel::Build   ? SI::Compile
                                                      : SI::Geometry;
        if (studio_button(info.key, "", glyph, SS::Rail, active, w, info.title, w))
        {
            if (active)
                rt.slot_hidden[std::size_t(slot)] = true;
            else
                focus_panel(s, MapPanel(i));
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", info.title);
    }
}
#include "map_editor_studio.inl"
void draw_panel_body(State &s, ID3D11Device *device, MapPanel panel)
{
    switch (panel)
    {
    case MapPanel::Viewport: {
        viewport(s, device);
        draw_studio_tools(s, device);
        StallTimer t{"ui:loading-screen"};
        draw_loading_screen(s, device);
        break;
    }
    case MapPanel::Outliner:
        scene_tree(s);
        break;
    case MapPanel::Properties: {
        StallTimer t{"ui:right-column"};
        properties_panel(s, device);
        break;
    }
    case MapPanel::Tools:
        tools_panel(s, device);
        break;
    case MapPanel::Content:
        draw_content_panel(s, device);
        break;
    case MapPanel::AssetShelf:
        draw_asset_shelf(s, device);
        break;
    case MapPanel::Orthographic:
        orthographic_panel(s);
        break;
    case MapPanel::Log:
        draw_log_panel(s);
        break;
    case MapPanel::Problems:
        draw_asset_problems(s);
        draw_map_build_messages();
        break;
    case MapPanel::Stats:
        draw_stats_panel(s);
        break;
    case MapPanel::Place:
        draw_place_panel(s, device);
        break;
    case MapPanel::ActivityBar:
        draw_activity_bar(s);
        break;
    case MapPanel::Build:
        build_tools::build_panel(s);
        break;
    case MapPanel::Picker:
        blend_paint::card_panel(s);
        break;
    default:
        break;
    }
}
/* Save current: measures the live dock tree into the active preset (a built-in name is stored as an override). */
void save_current_layout(State &s)
{
    auto &rt = layout_rt;
    const auto &preset = map_layout::active_preset();
    auto p = map_layout::capture(rt.dock_id, preset, rt.open_last, rt.cards);
    for (int i = 1; i < map_layout::panel_count; ++i)
        if (!rt.open_last[i] && rt.arrangement[i] != Arrangement::Hidden)
        {
            p.panels[i] = preset.panels[i];
            p.panels[i].arrangement = rt.arrangement[i];
            p.panels[i].card = rt.cards[i];
            // A closed on-demand panel goes where the user last had it.
            if (map_layout::panel_info(MapPanel(i)).on_demand && rt.arranged)
            {
                p.panels[i] = rt.arranged->panels[i];
                const auto slot = p.panels[i].slot;
                const bool shared = std::any_of(p.panels.begin(), p.panels.end(), [&](const auto &pl) {
                    return &pl != &p.panels[i] && pl.arrangement == Arrangement::Docked && pl.slot == slot;
                });
                if (slot == Slot::Under)
                    p.under = rt.arranged->under;
                else if (!shared && slot == Slot::Bottom)
                {
                    p.bottom = rt.arranged->bottom;
                    p.bottom_full_width = rt.arranged->bottom_full_width;
                }
                else if (!shared && (slot == Slot::Left || slot == Slot::LeftBottom))
                {
                    p.left = rt.arranged->left;
                    p.left_split = rt.arranged->left_split;
                }
                else if (!shared && (slot == Slot::Right || slot == Slot::RightBottom))
                {
                    p.right = rt.arranged->right;
                    p.right_split = rt.arranged->right_split;
                }
            }
        }
    p.name = preset.name;
    p.floating = map_layout::floating();
    std::string error;
    s.status = map_layout::save_preset(std::move(p), error) ? "Layout saved" : error;
}
void layout_preset_items(State &s)
{
    auto &rt = layout_rt;
    const auto &active = map_layout::active_preset();
    const std::string name = active.name;
    for (const auto *p : map_layout::presets())
        if (ImGui::MenuItem(p->name.c_str(), nullptr, p->name == name))
            map_layout::select_preset(p->name);
    ImGui::Separator();
    std::string error;
    if (ImGui::MenuItem("Save current layout"))
        save_current_layout(s);
    if (ImGui::MenuItem("Duplicate"))
    {
        if (!map_layout::duplicate_preset(name, error))
            s.status = error;
    }
    if (ImGui::MenuItem("Rename", nullptr, false, !map_layout::is_builtin_name(name)))
    {
        std::snprintf(rt.name, sizeof(rt.name), "%s", name.c_str());
        rt.open_rename = true;
    }
    if (ImGui::MenuItem("Delete", nullptr, false, !map_layout::is_builtin_name(name)))
    {
        if (!map_layout::delete_preset(name, error))
            s.status = error;
    }
    if (ImGui::MenuItem("Reset", nullptr, false, !map_layout::is_builtin_name(name) || map_layout::has_override(name)))
        map_layout::reset_preset(name);
    if (ImGui::MenuItem("Import layouts..."))
    {
        if (auto path = map_layout::pick_file(false, ""); !path.empty())
            s.status = map_layout::import_file(path, error) ? "Layout imported" : error;
    }
    if (ImGui::MenuItem("Export layouts..."))
    {
        if (auto path = map_layout::pick_file(true, name); !path.empty())
            s.status = map_layout::export_file(path, name, error) ? "Layout exported" : error;
    }
}
/* View menu entries: workspace, preset, Docked or Floating, panels (one submenu level each). */
void draw_layout_menu(State &s)
{
    auto &rt = layout_rt;
    const bool docking = (ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_DockingEnable) != 0;
    ImGui::BeginDisabled(!docking);
    if (ImGui::BeginMenu("Workspace"))
    {
        for (int i = 0; i < map_layout::workspace_count; ++i)
            if (ImGui::MenuItem(map_layout::workspace_name(map_layout::Workspace(i)), nullptr,
                                int(map_layout::active_workspace()) == i))
                switch_workspace(s, map_layout::Workspace(i));
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Layout preset"))
    {
        layout_preset_items(s);
        ImGui::EndMenu();
    }
    if (ImGui::MenuItem("Floating panels", nullptr, map_layout::floating()))
        map_layout::set_floating(!map_layout::floating());
    if (ImGui::BeginMenu("Panels"))
    {
        const auto &preset = map_layout::active_preset();
        for (int i = 1; i < map_layout::panel_count; ++i)
        {
            if (MapPanel(i) == MapPanel::ActivityBar &&
                preset.at(MapPanel::ActivityBar).arrangement == Arrangement::Hidden)
                continue;
            const auto &info = map_layout::panel_info(MapPanel(i));
            if (info.on_demand) // opened by what uses it
                continue;
            const bool shown = effective_arrangement(s, preset, i) != Arrangement::Hidden;
            if (ImGui::MenuItem(info.title, nullptr, shown))
            {
                if (shown)
                    rt.arrangement[std::size_t(i)] = Arrangement::Hidden;
                else
                    focus_panel(s, MapPanel(i));
            }
        }
        ImGui::EndMenu();
    }
    if (ImGui::MenuItem("Hide all panels", shortcut_label("view.hide_panels").c_str(), rt.hide_all))
        rt.hide_all = !rt.hide_all;
    if (ImGui::MenuItem(shared_tools(map_layout::active_preset())     ? "Place, Content and Tools"
                        : content_column(map_layout::active_preset()) ? "Content pane"
                                                                      : "Bottom drawer",
                        shortcut_label("view.toggle_drawer").c_str(),
                        !rt.slot_hidden[std::size_t(content_toggle_slot())]))
        rt.slot_hidden[std::size_t(content_toggle_slot())] = !rt.slot_hidden[std::size_t(content_toggle_slot())];
    ImGui::EndDisabled();
}
// Which dock slots a preset fills, read from its placements.
std::array<bool, std::size_t(Slot::Count)> preset_slots(const map_layout::Preset &p)
{
    std::array<bool, std::size_t(Slot::Count)> used{};
    for (int i = 0; i < map_layout::panel_count; ++i)
        if (const auto &pl = p.panels[std::size_t(i)];
            pl.arrangement != Arrangement::Hidden && !map_layout::panel_info(MapPanel(i)).on_demand)
            used[std::size_t(pl.slot)] = true;
    return used;
}
// Plain description of a preset's arrangement, built from its data so user presets read the same way.
std::string preset_description(const map_layout::Preset &p)
{
    const auto used = preset_slots(p);
    auto has = [&](Slot sl) { return used[std::size_t(sl)]; };
    std::vector<std::string> parts;
    if (has(Slot::Rail))
        parts.push_back("a narrow rail");
    const bool left = has(Slot::Left) || has(Slot::LeftBottom), right = has(Slot::Right) || has(Slot::RightBottom);
    if (left)
        parts.push_back(has(Slot::Left) && has(Slot::LeftBottom) ? "a split left column" : "a left column");
    if (right)
        parts.push_back(has(Slot::Right) && has(Slot::RightBottom) ? "a split right column" : "a right column");
    if (has(Slot::Bottom))
        parts.push_back(p.bottom_full_width && (left || right) ? "a full-width bottom drawer" : "a bottom drawer");
    std::string text = "Viewport";
    for (std::size_t i = 0; i < parts.size(); ++i)
        text += (i == 0 ? " with " : i + 1 == parts.size() ? " and " : ", ") + parts[i];
    if (parts.empty())
        text += " only";
    text += p.floating ? ". Opens with panels as floating cards." : ". Opens with panels docked.";
    return text;
}
// Small schematic of a preset: the viewport frame with its docked slots filled at their real ratios, or the
// floating card rects when the preset opens floating.
void draw_preset_diagram(ImDrawList *d, ImVec2 a, ImVec2 b, const map_layout::Preset &p, ImU32 line, ImU32 fill)
{
    const float r = std::max(1.f, studio_px(2));
    d->AddRect(a, b, line, r);
    const ImVec2 size{b.x - a.x, b.y - a.y};
    auto box = [&](float x0, float y0, float x1, float y1) {
        d->AddRectFilled({a.x + x0, a.y + y0}, {a.x + x1, a.y + y1}, fill);
        d->AddRect({a.x + x0, a.y + y0}, {a.x + x1, a.y + y1}, line);
    };
    if (p.floating)
    {
        for (int i = 0; i < map_layout::panel_count; ++i)
            if (const auto &pl = p.panels[std::size_t(i)];
                pl.arrangement != Arrangement::Hidden && !map_layout::panel_info(MapPanel(i)).on_demand)
                box(pl.card.x * size.x, pl.card.y * size.y, (pl.card.x + pl.card.w) * size.x,
                    (pl.card.y + pl.card.h) * size.y);
        return;
    }
    const auto used = preset_slots(p);
    auto has = [&](Slot sl) { return used[std::size_t(sl)]; };
    const bool left = has(Slot::Left) || has(Slot::LeftBottom), right = has(Slot::Right) || has(Slot::RightBottom);
    const float bottom = has(Slot::Bottom) ? p.bottom * size.y : 0;
    const float rail = has(Slot::Rail) ? std::max(p.rail * size.x, studio_px(3)) : 0;
    const float lw = left ? p.left * size.x : 0, rw = right ? p.right * size.x : 0;
    const float column_h = p.bottom_full_width ? size.y - bottom : size.y;
    if (rail > 0)
        box(0, 0, rail, size.y);
    auto column = [&](float x0, float x1, Slot top, Slot low, float split) {
        if (has(top) && has(low))
        {
            box(x0, 0, x1, column_h * split);
            box(x0, column_h * split, x1, column_h);
        }
        else
            box(x0, 0, x1, column_h);
    };
    if (left)
        column(rail, rail + lw, Slot::Left, Slot::LeftBottom, p.left_split);
    if (right)
        column(size.x - rw, size.x, Slot::Right, Slot::RightBottom, p.right_split);
    if (bottom > 0)
        p.bottom_full_width ? box(rail, size.y - bottom, size.x, size.y)
                            : box(rail + lw, size.y - bottom, size.x - rw, size.y);
}
void draw_layout_bar(State &s)
{
    auto &rt = layout_rt;
    const auto &m = ui::met();
    const auto &t = ui::tok();
    const auto &preset = map_layout::active_preset();
    ImGui::PushID("commands");
    const float bar_top = ImGui::GetCursorScreenPos().y;
    // Icon commands always carry a tooltip, plus the live key binding when the command has one.
    auto icon = [&](SI glyph, const char *hint, bool on = false, float gap = 2, const char *action = nullptr) {
        if (glyph != SI::New)
            studio_next(m.icon_button, gap);
        const bool pressed = studio_button(hint, "", glyph, SS::Flat, on);
        studio_item_tip(hint, action);
        return pressed;
    };
    if (icon(SI::New, "New map", false, 2, "file.new"))
        request(s, 1);
    if (icon(SI::Open, "Open map. Right click for recent maps.", false, 2, "file.open"))
    {
        s.pending_open_path.clear();
        request(s, 2);
    }
    if (ImGui::BeginPopupContextItem("recent"))
    {
        if (auto recent = draw_map_recent_projects())
        {
            s.pending_open_path = *recent;
            request(s, 2);
        }
        ImGui::EndPopup();
    }
    if (icon(SI::Save, "Save map", false, 2, "file.save"))
        save(s, false);
    RSR_TUT_TARGET("rebuild.editor.bar.save");
    ImGui::BeginDisabled(!s.editor.can_undo());
    if (icon(SI::Undo, "Undo", false, 10, "edit.undo"))
    {
        finish_material_stroke(s);
        s.editor.undo();
        changed(s);
    }
    RSR_TUT_TARGET("rebuild.editor.bar.undo");
    ImGui::EndDisabled();
    ImGui::BeginDisabled(!s.editor.can_redo());
    if (icon(SI::Redo, "Redo", false, 2, "edit.redo"))
    {
        finish_material_stroke(s);
        s.editor.redo();
        changed(s);
    }
    RSR_TUT_TARGET("rebuild.editor.bar.redo");
    ImGui::EndDisabled();
    start_map_dropdown(s);
    // Workspace tabs live in the viewport header above the tool strip (draw_viewport_header).
    const std::string layout_label = "Layout: " + preset.name;
    const float pill = studio_width(layout_label.c_str(), SI::Layout) + studio_px(18);
    const float end = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
    const float tail = pill + studio_width("Docked") + studio_width("Floating") +
                       studio_action_width("Build map", SI::Compile) + studio_action_width("Build map & play", SI::Play) +
                       studio_px(174);
    const float room = end - ImGui::GetItemRectMax().x - tail;
    const char *query = "Search commands, tools, settings";
    const float search = studio_width(query, SI::Search) + studio_px(66);
    const float w = room >= search ? search : room >= studio_px(160) ? room : studio_px(34);
    studio_next(w, std::max(6.f, (room - w) / m.scale * .5f));
    if (studio_button("##palette",
                      w == search          ? query
                      : w > studio_px(100) ? "Search"
                                           : "",
                      SI::Search, SS::Field, false, w, query))
        ui::palette::open();
    RSR_TUT_CONTROL("rebuild.editor.bar.search");
    if (w >= studio_px(160))
    {
        auto p = ImGui::GetItemRectMax();
        float key = ImGui::CalcTextSize("F3").x + studio_px(12);
        ImGui::GetWindowDrawList()->AddRectFilled({p.x - key - m.space_xs, p.y - m.control_h + m.space_xs},
                                                  {p.x - m.space_xs, p.y - m.space_xs}, t.raised, m.radius_s);
        studio_text({p.x - key + m.scale, p.y - m.control_h}, key, m.control_h, "F3", t.dim);
    }
    studio_next(pill, std::max(6.f, (room - w) / m.scale * .5f));
    if (studio_button("##preset", layout_label.c_str(), SI::Layout, SS::Field, false, pill - studio_px(18)))
        ImGui::OpenPopup("presets");
    studio_item_tip("Change panel layout");
    RSR_TUT_CONTROL("rebuild.editor.bar.layout");
    ImVec2 anchor = ImGui::GetItemRectMin();
    ImGui::SameLine(0, 0);
    if (studio_button("##drop", "", SI::Down, SS::Field, false, studio_px(18)))
        ImGui::OpenPopup("presets");
    studio_item_tip("Change panel layout");
    ImGui::SetNextWindowPos({anchor.x, anchor.y + m.control_h + m.space_xs});
    if (ImGui::BeginPopup("presets"))
    {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(t.dim));
        ImGui::TextUnformatted("Panel layout");
        ImGui::PopStyleColor();
        // Row: name on the left, a schematic of the arrangement on the right, the plain description on hover.
        const float diagram_h = m.control_h - 2 * m.space_xs, diagram_w = diagram_h * 3 / 2;
        float row_w = studio_px(160);
        for (const auto *p : map_layout::presets())
            row_w = std::max(row_w, studio_width(p->name.c_str()) + diagram_w + 2 * m.space_m);
        for (const auto *p : map_layout::presets())
        {
            const bool current = p->name == preset.name;
            if (studio_button(p->name.c_str(), p->name.c_str(), SI::None, SS::Flat, current, row_w))
            {
                map_layout::select_preset(p->name);
                ImGui::CloseCurrentPopup();
            }
            studio_item_tip(preset_description(*p));
            const ImVec2 max = ImGui::GetItemRectMax();
            const ImVec2 b{max.x - m.space_s, max.y - m.space_xs}, a{b.x - diagram_w, b.y - diagram_h};
            draw_preset_diagram(ImGui::GetWindowDrawList(), a, b, *p, current ? t.accent : t.dim,
                                ui::with_alpha(current ? t.accent : t.dim, .35f));
        }
        ImGui::Separator();
        if (studio_button("save-layout", "Save current layout"))
        {
            save_current_layout(s);
            ImGui::CloseCurrentPopup();
        }
        if (ImGui::BeginMenu("Import or export layouts"))
        {
            layout_preset_items(s);
            ImGui::EndMenu();
        }
        ImGui::EndPopup();
    }
    const bool fl = map_layout::floating();
    studio_next(studio_width("Docked") + studio_width("Floating") + m.scale, 8);
    if (studio_button("Docked", "Docked", SI::None, SS::Segment, !fl))
        map_layout::set_floating(false);
    studio_item_tip(fl ? "Dock the panels around the viewport in this layout's columns and drawer"
                       : "Panels are docked around the viewport. Floating turns them into cards over it.");
    RSR_TUT_TARGET("rebuild.editor.bar.docked");
    ImGui::SameLine(0, m.scale);
    if (studio_button("Floating", "Floating", SI::None, SS::Segment, fl))
        map_layout::set_floating(true);
    studio_item_tip(fl ? "Panels float as movable cards over the viewport. Docked puts them back in place."
                       : "Float the panels as movable cards over the viewport");
    RSR_TUT_TARGET("rebuild.editor.bar.floating");
    auto toggle = [&](SI glyph, const char *label, std::initializer_list<Slot> slots) {
        bool shown = false;
        for (auto sl : slots)
            shown |= !rt.slot_hidden[int(sl)];
        if (icon(glyph, label, shown && !rt.hide_all, glyph == SI::Left ? 8 : 2))
        {
            for (auto sl : slots)
                rt.slot_hidden[int(sl)] = shown && !rt.hide_all;
            rt.hide_all = false;
        }
    };
    if (shared_tools(preset))
    {
        toggle(SI::Left, "Place, Content and Tools", {Slot::Left, Slot::LeftBottom});
    }
    else if (content_column(preset))
    {
        toggle(SI::Layer, "Content pane", {Slot::Rail});
        toggle(SI::Left, "Place tools", {Slot::Left, Slot::LeftBottom});
    }
    else
    {
        toggle(SI::Left, "Left panels", {Slot::Rail, Slot::Left, Slot::LeftBottom});
        toggle(SI::Bottom, "Bottom shelf", {Slot::Bottom});
    }
    toggle(SI::Right, "Right panels", {Slot::Right, Slot::RightBottom});
    RSR_TUT_CONTROL("rebuild.editor.bar.right");
    if (icon(SI::Full, rt.hide_all ? "Show all panels" : "Full viewport, hides all panels", rt.hide_all, 2,
             "view.hide_panels"))
        rt.hide_all = !rt.hide_all;
    RSR_TUT_TARGET("rebuild.editor.bar.full");
    studio_next(studio_action_width("Build map", SI::Compile), 8);
    const float action_row = ImGui::GetCursorPosY();
    if (studio_action_button("compile", "Build map", SI::Compile, SS::Action,
                             "Open the build settings to compile this map into a BSP", action_row))
    {
        build_tools::pane_tab = 0;
        focus_prop_tab(s, PropTab::Build);
    }
    studio_next(studio_action_width("Build map & play", SI::Play), 8);
    const float play_row = ImGui::GetCursorPosY() < action_row ? action_row : ImGui::GetCursorPosY();
    ImGui::BeginDisabled(map_build_status().busy || map_live_test_status().busy);
    if (studio_action_button("play", "Build map & play", SI::Play, SS::Primary,
                             "Build the mod, install it, then start the game on this map", play_row))
    {
        start_map_live_test(s.path);
        build_tools::pane_tab = 1;
        focus_prop_tab(s, PropTab::Build);
    }
    ImGui::EndDisabled();
    RSR_TUT_TARGET_RECT("rebuild.editor.bar", ImVec2(ImGui::GetWindowPos().x, bar_top),
                        ImVec2(ImGui::GetWindowPos().x + ImGui::GetWindowWidth(), ImGui::GetItemRectMax().y));
    ImGui::PopID();
}
void layout_popups(State &s)
{
    auto &rt = layout_rt;
    if (rt.open_rename)
    {
        ImGui::OpenPopup("Rename layout");
        rt.open_rename = false;
    }
    if (ImGui::BeginPopupModal("Rename layout", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        ImGui::SetNextItemWidth(260);
        const bool enter =
            ImGui::InputText("##rb-layout-name", rt.name, sizeof(rt.name), ImGuiInputTextFlags_EnterReturnsTrue);
        if (ImGui::Button("Rename") || enter)
        {
            std::string error;
            if (map_layout::rename_preset(map_layout::active_preset().name, rt.name, error))
                ImGui::CloseCurrentPopup();
            else
                s.status = error;
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel"))
            ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}
bool studio_drawer(MapPanel p)
{
    return p == MapPanel::Content || p == MapPanel::Log || p == MapPanel::Problems;
}
struct ShelfBounds
{
    float min_h, max_h;
    float initial() const { return layout_rt.expanded ? max_h : min_h; }
};
ShelfBounds shelf_bounds(float available)
{
    const auto &m = ui::met();
    const float slim = m.control_h + studio_px(64) + m.chip_h + studio_px(8) + ImGui::GetStyle().ItemSpacing.y +
                       ImGui::GetStyle().ScrollbarSize;
    // Leave the scene at least 55% of the workspace, and 320 scaled pixels where practical.
    const float limit =
        std::max(1.f, std::floor(std::clamp(available - studio_px(320), available * .30f, available * .45f)));
    return {std::min(limit, std::ceil(slim)), limit};
}
// The dock keeps only an on-demand panel, open or closed.
bool on_demand_node(ImGuiID id)
{
    bool found = false;
    for (int i = 1; i < map_layout::panel_count; ++i)
    {
        const auto &info = map_layout::panel_info(MapPanel(i));
        if (const auto *w = ImGui::FindWindowByName(info.window); w && w->DockId == id)
        {
            if (!info.on_demand)
                return false;
            found = true;
        }
    }
    return found;
}
void bound_bottom_split(ImGuiID id, float height)
{
    // The bottom split is the only vertical split on the path to the central viewport.
    auto *root = ImGui::DockBuilderGetNode(id);
    for (auto *n = root ? root->CentralNode : nullptr; n && n->ParentNode; n = n->ParentNode)
    {
        auto *parent = n->ParentNode;
        if (parent->SplitAxis != ImGuiAxis_Y || parent->ChildNodes[0] != n)
            continue;
        auto *bottom = parent->ChildNodes[1];
        const float available = std::max(1.f, height - ImGui::GetStyle().DockingSeparatorSize);
        if (on_demand_node(bottom->ID)) // a list to browse, not a shelf: as tall as the user makes it
        {
            n->SplitterMinSize.y = std::min(studio_px(160), available / 3);
            bottom->SplitterMinSize.y = std::min(studio_px(160), available / 3);
            bottom->SizeRef.y = std::clamp(bottom->SizeRef.y, bottom->SplitterMinSize.y,
                                           std::max(bottom->SplitterMinSize.y, available - n->SplitterMinSize.y));
            continue;
        }
        const auto bounds = shelf_bounds(available);
        n->SplitterMinSize.y = available - bounds.max_h;
        bottom->SplitterMinSize.y = bounds.min_h;
        bottom->SizeRef.y = std::clamp(bottom->SizeRef.y, bounds.min_h, bounds.max_h);
    }
}
const std::vector<std::pair<std::string, ObjectId>> &document_references(State &s, int type)
{
    // Cache distinct document references. A retail map can contain hundreds of thousands of instances.
    static std::vector<std::pair<std::string, ObjectId>> assets;
    static int kind = -1;
    static std::uint64_t revision = 0;
    static const Entity *source = nullptr;
    const auto &entities = s.editor.document().entities;
    if (kind != type || revision != s.editor.revision() || source != entities.data())
    {
        kind = type;
        revision = s.editor.revision();
        source = entities.data();
        assets.clear();
        std::unordered_set<std::string> seen;
        for (const auto &e : entities)
        {
            auto path = e.property(kind == 1 ? "model" : kind == 2 ? "effect_name" : "_editor_group_name");
            if (!path.empty() && seen.insert(path).second)
                assets.emplace_back(std::move(path), e.id);
        }
    }
    return assets;
}
void draw_document_references(State &s)
{
    auto &rt = layout_rt;
    static int category = 0;
    ImGui::SetNextItemWidth(-1);
    ImGui::Combo("##references", &category, "Models\0Effects\0Prefabs\0");
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##filter", "Search this map", rt.content_filter, sizeof(rt.content_filter));
    std::vector<std::pair<std::string, ObjectId>> listed;
    std::vector<ObjectId> shown;
    for (const auto &reference : document_references(s, category + 1))
        if (!*rt.content_filter || contains_text(reference.first, rt.content_filter))
        {
            listed.push_back(reference);
            shown.push_back(reference.second);
        }
    for (const auto &[path, id] : listed)
    {
        const auto leaf = path.substr(path.find_last_of("/\\") + 1);
        ImGui::PushID(path.c_str());
        if (ImGui::Selectable(leaf.c_str(), selected(s, id)))
            scene_select(s, id, shown);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", path.c_str());
        ImGui::PopID();
    }
    if (listed.empty())
        ImGui::TextDisabled("%s", *rt.content_filter ? "No matches" : "None in this map");
}
void studio_shelf(State &s, ID3D11Device *device, MapPanel panel)
{
    auto &rt = layout_rt;
    const auto &m = ui::met();
    for (auto item : {MapPanel::Content, MapPanel::Log, MapPanel::Problems})
    {
        auto title = map_layout::panel_info(item).title;
        if (item != MapPanel::Content)
            studio_next(studio_width(title));
        if (studio_button(title, title, SI::None, SS::Tab, item == panel))
        {
            if (item == panel)
            {
                rt.expanded = !rt.expanded;
                rt.rebuild_dock = true;
                rt.cards_dirty = true;
            }
            else
                focus_panel(s, item);
        }
    }
    const char *types[] = {"Materials", "Models", "Effects", "Prefabs"};
    float controls = studio_px(304);
    for (auto label : types)
        controls += studio_width(label) + m.space_xs;
    if (ImGui::GetContentRegionAvail().x > controls + studio_px(345))
        ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - controls);
    else
        studio_next(studio_width(types[0]), 8);
    for (int i = 0; i < 4; ++i)
    {
        if (i)
            studio_next(studio_width(types[i]), 4);
        if (studio_button(types[i], types[i], SI::None, SS::Chip, i == rt.shelf_type, 0, nullptr, m.chip_h))
        {
            rt.shelf_type = i;
            rt.content_tab = i < 2 ? i + 1 : 0;
            rt.content_request = rt.content_tab;
            focus_panel(s, MapPanel::Content);
        }
    }
    studio_next(studio_px(294), 8);
    ui::search_field("##shelf", rt.content_filter, sizeof(rt.content_filter), "Search all content", nullptr,
                     studio_px(220));
    studio_next(m.icon_button * 2, 4);
    if (studio_button("expand", "", rt.expanded ? SI::Down : SI::Up, SS::Flat, false, 0,
                      rt.expanded ? "Collapse drawer" : "Expand drawer"))
    {
        rt.expanded = !rt.expanded;
        rt.rebuild_dock = true;
        rt.cards_dirty = true;
    }
    ImGui::SameLine(0, 0);
    studio_pin(panel, rt.card);
    if (panel == MapPanel::Log)
    {
        draw_log_panel(s);
        return;
    }
    if (panel == MapPanel::Problems)
    {
        draw_asset_problems(s);
        draw_map_build_messages();
        return;
    }
    if (rt.expanded && !*rt.content_filter)
    {
        draw_content_panel(s, device);
        return;
    }
    update_material_names(s);
    const auto &t = ui::tok();
    const float side = studio_px(64), height = side + m.chip_h;
    const float width = studio_px(180), gap = m.space_l, stride = width + gap;
    if (ImGui::BeginChild("assets", {0, 0}, 0, ImGuiWindowFlags_HorizontalScrollbar))
    {
        int count = 0;
        auto card = [&](const std::string &path, ObjectId id) {
            if (path.empty() || (id && *rt.content_filter && !contains_text(path, rt.content_filter)))
                return;
            if (count++)
                ImGui::SameLine(0, gap);
            ImGui::PushID(count);
            auto p = ImGui::GetCursorScreenPos();
            if (ImGui::InvisibleButton("card", {width, height}))
            {
                if (id)
                    scene_select(s, id);
                else
                {
                    s.material = path;
                    rt.prop_tab = PropTab::Material;
                    focus_panel(s, MapPanel::Properties);
                }
            }
            if (ImGui::IsItemVisible())
            {
                auto *d = ImGui::GetWindowDrawList();
                ImVec2 end{p.x + width, p.y + height};
                d->AddRectFilled(p, end, t.raised, m.radius_m);
                if (!id)
                    studio_material_preview(device, path, {p.x + (width - side) * .5f, p.y}, side);
                if (id)
                    studio_icon(rt.shelf_type == 1   ? SI::Prop
                                : rt.shelf_type == 2 ? SI::Layer
                                                     : SI::Geometry,
                                {p.x + width / 2, p.y + side / 2}, m.control_h, t.text);
                if (id ? selected(s, id) : path == s.material)
                    d->AddRect(p, end, t.accent, m.radius_m, 0, 2 * m.scale);
                auto leaf = path.substr(path.find_last_of("/\\") + 1);
                const float inset = std::max(m.space_s, (width - ImGui::CalcTextSize(leaf.c_str()).x) * .5f);
                studio_text({p.x + inset, p.y + side}, width - inset - m.space_s, m.chip_h, leaf.c_str(), t.text);
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("%s", path.c_str());
            }
            ImGui::PopID();
        };
        if (!rt.shelf_type)
        {
            const auto materials = map_material_shelf(s.material_names, rt.content_filter);
            // The catalog can contain tens of thousands of materials. Reserve the full
            // row for scrolling but submit only cards intersecting the visible range.
            const auto first = std::min(materials.size(), std::size_t(ImGui::GetScrollX() / stride));
            const auto last = std::min(materials.size(), first + std::size_t(ImGui::GetWindowWidth() / stride) + 2);
            if (first)
                ImGui::Dummy({float(first) * stride - gap, height});
            count = int(first);
            for (auto i = first; i < last; ++i)
                card(materials[i], 0);
            if (last < materials.size())
            {
                ImGui::SameLine(0, gap);
                ImGui::Dummy({(materials.size() - last) * stride - gap, height});
            }
        }
        else
        {
            for (const auto &entry : document_references(s, rt.shelf_type))
                card(entry.first, entry.second);
        }
        if (!count)
            ImGui::TextDisabled("%s", *rt.content_filter ? "No matches" : "No content");
    }
    ImGui::EndChild();
}
void studio_body(State &s, ID3D11Device *device, MapPanel panel)
{
    if (panel == MapPanel::Outliner)
        RSR_TUT_TARGET_WINDOW("rebuild.editor.panel.outliner");
    else if (panel == MapPanel::Properties)
        RSR_TUT_TARGET_WINDOW("rebuild.editor.panel.properties");
    else if (panel == MapPanel::Place)
        RSR_TUT_TARGET_WINDOW("rebuild.editor.panel.place");
    else if (panel == MapPanel::Content)
        RSR_TUT_TARGET_WINDOW("rebuild.editor.panel.content");
    else if (panel == MapPanel::Orthographic)
        RSR_TUT_TARGET_WINDOW("rebuild.editor.panel.orthographic");
    if (studio_drawer(panel) && map_layout::active_preset().bottom_full_width &&
        map_layout::active_preset().at(MapPanel::Content).slot == Slot::Bottom)
        studio_shelf(s, device, panel);
    else
    {
        if (!layout_rt.card && tool_rail_shown() &&
            (panel == MapPanel::Place || (panel == MapPanel::Content && s.paint_mode)))
            draw_tool_pane_header(s);
        draw_panel_body(s, device, panel);
    }
}
void draw_dock_workspace(State &s, ID3D11Device *device, float height)
{
    auto &rt = layout_rt;
    const auto &preset = map_layout::active_preset();
    const bool first = !rt.applied,
               reapply = map_layout::consume_rebuild() || first || rt.applied_preset != preset.name;
    if (reapply)
        apply_preset(preset);
    tutorial_dock_arrangement();
    if (rt.workspace_focus >= 0)
    {
        focus_prop_tab(s, workspace_subject(map_layout::Workspace(rt.workspace_focus)));
        rt.workspace_focus = -1;
    }
    if (rt.focus_request == int(MapPanel::Outliner) && map_layout::floating())
        rt.slot_hidden[int(Slot::Left)] = false;
    if (!s.status.empty() && (rt.log.empty() || rt.log.back() != s.status))
    {
        if (rt.log.size() >= 128)
            rt.log.erase(rt.log.begin());
        rt.log.push_back(s.status);
    }
    if (s.right_tab >= 0)
    {
        show_prop_tab(s, prop_tab_from_legacy(s.right_tab));
        s.right_tab = -1;
    }
    if (shortcut_pressed("view.hide_panels"))
        rt.hide_all = !rt.hide_all;
    if (shortcut_pressed("view.toggle_drawer"))
        rt.slot_hidden[std::size_t(content_toggle_slot())] = !rt.slot_hidden[std::size_t(content_toggle_slot())];
    const bool shelf = !preset.bottom_full_width && !rt.hide_all && preset.at(MapPanel::Content).slot == Slot::Bottom;

    if (shelf)
        height = std::max(1.f, height - ImGui::GetFrameHeightWithSpacing());
    const auto origin = ImGui::GetCursorPos();
    if (shelf)
        ImGui::SetCursorPosY(origin.y + height + ImGui::GetStyle().ItemSpacing.y);
    if (shelf)
    {
        bool &collapsed = rt.slot_hidden[int(Slot::Bottom)];
        ImGui::PushID("drawer");
        for (MapPanel panel : {MapPanel::Content, MapPanel::Log, MapPanel::Problems})
        {
            if (preset.at(panel).slot != Slot::Bottom)
                continue;
            if (panel != MapPanel::Content)
                ImGui::SameLine();
            auto label = map_layout::panel_info(panel).title;
            const bool active = !collapsed && rt.drawer == panel && rt.arrangement[int(panel)] != Arrangement::Hidden;
            if (ImGui::Selectable(label, active, 0, {ImGui::CalcTextSize(label).x + 20, ImGui::GetFrameHeight()}))
            {
                if (active)
                    collapsed = true;
                else
                    focus_panel(s, panel);
            }
        }
        ImGui::PopID();
    }
    if (shelf)
        ImGui::SetCursorPos(origin);
    // A floating drawer gets its own row below the dock space. Resolve its splitter
    // before submitting any windows so the scene and all cards use the same bounds.
    std::array<Arrangement, map_layout::panel_count> eff{};
    const auto shown = rt.open_last;
    for (int i = 0; i < map_layout::panel_count; ++i)
    {
        eff[i] = effective_arrangement(s, preset, i);
        rt.open_last[i] = eff[i] != Arrangement::Hidden;
        if (shown[i] && !rt.open_last[i] && !reapply && rt.dock_id && map_layout::panel_info(MapPanel(i)).on_demand)
            rt.arranged = map_layout::capture(rt.dock_id, preset, shown, rt.cards);
    }
    const int drawer_index = int(rt.drawer);
    const bool floating_row = preset.at(rt.drawer).slot == Slot::Bottom && eff[drawer_index] == Arrangement::Floating;
    ImVec2 row_pos{}, row_size{};
    if (floating_row)
    {
        const float grip = studio_px(6), available = std::max(1.f, height - grip);
        const auto bounds = shelf_bounds(available);
        if (reapply || rt.row_height <= 0 || rt.row_expanded != rt.expanded)
        {
            rt.row_height = bounds.initial();
            rt.row_expanded = rt.expanded;
        }
        const auto start = ImGui::GetCursorScreenPos();
        const float width = std::max(1.f, ImGui::GetContentRegionAvail().x);
        rt.row_height = std::clamp(rt.row_height, bounds.min_h, bounds.max_h);
        ImGui::SetCursorScreenPos({start.x, start.y + available - rt.row_height});
        ImGui::InvisibleButton("##drawer-split", {width, grip});
        if (ImGui::IsItemHovered() || ImGui::IsItemActive())
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
        if (ImGui::IsItemActivated())
            rt.row_drag_height = rt.row_height;
        if (ImGui::IsItemActive())
            rt.row_height =
                std::clamp(rt.row_drag_height - ImGui::GetMouseDragDelta(0, 0).y, bounds.min_h, bounds.max_h);
        height = std::max(1.f, available - rt.row_height);
        row_pos = {start.x, start.y + height + grip};
        row_size = {width, rt.row_height};
        ImGui::SetCursorScreenPos(start);
    }
    const ImGuiID id = ImGui::GetID("ReBuilderDock");
    rt.dock_id = id;
    const ImVec2 size{std::max(1.f, ImGui::GetContentRegionAvail().x), std::max(1.f, height)};
    const bool rebuild = reapply || rt.rebuild_dock || !ImGui::DockBuilderGetNode(id);
    rt.rebuild_dock = false;
    if (rebuild)
    {
        auto plan = runtime_preset(preset);
        if (!reapply && rt.dock_id && ImGui::DockBuilderGetNode(id))
        {
            // Showing another panel rebuilds the docks: panels the user dragged stay where they are.
            const auto live = map_layout::capture(id, preset, shown, rt.cards);
            for (int i = 1; i < map_layout::panel_count; ++i)
            {
                const bool on_demand = map_layout::panel_info(MapPanel(i)).on_demand;
                const auto &from = shown[i] || !on_demand || !rt.arranged ? live : *rt.arranged;
                auto &pl = plan.panels[i];
                if (pl.arrangement != Arrangement::Docked || (!shown[i] && !on_demand))
                    continue;
                const auto *w = ImGui::FindWindowByName(map_layout::panel_info(MapPanel(i)).window);
                if (from.panels[i].arrangement == Arrangement::Docked && from.panels[i].slot != Slot::Center)
                    pl.slot = from.panels[i].slot;
                else if (from.panels[i].arrangement == Arrangement::Floating && w && w->WasActive && !w->DockIsActive)
                    pl.arrangement = Arrangement::Floating; // dragged out: not put back
                if (on_demand && pl.slot == Slot::Under)
                    plan.under = from.under;
            }
        }
        if (plan.under <= 0)
            plan.under = std::min(studio_px(470) / size.y, .6f);
        if (plan.bottom_full_width && plan.at(MapPanel::Content).slot == Slot::Bottom)
            plan.bottom = shelf_bounds(size.y).initial() / size.y;
        if (preset.name == "Studio" && !map_layout::has_override(preset.name))
        {
            // Keep the scene usable on laptops. Compact Place labels still use the 16 px role.
            const float wide = std::clamp((size.x - studio_px(1584)) / studio_px(320), 0.f, 1.f);
            plan.left = plan.right = std::min(.245f, studio_px(284 + 48 * wide) / size.x);
            plan.right_split = .395f;
            plan.rail = 0;
        }
        if (plan.rail <= 0)
        {
            // The rail shows its labels while the scene keeps half the window, else icons only.
            const float labelled = tool_rail_width(true) / size.x;
            plan.rail = 1 - plan.left - plan.right - labelled >= .5f ? labelled : tool_rail_width(false) / size.x;
        }
        tutorial_dock_plan(plan);
        map_layout::build_dock(id, size, plan);
    }
    if (reapply || rebuild)
    {
        const auto built = runtime_preset(preset);
        rt.built_slot = {};
        for (const auto &pl : built.panels)
            if (pl.arrangement == Arrangement::Docked)
                rt.built_slot[std::size_t(pl.slot)] = true;
    }
    bound_bottom_split(id, size.y);
    ImGui::DockSpace(id, size);
    // The dividers beside the 3D view and above Properties, so that a script can drag a pane to another size.
    if (const auto &view = rt.viewport_rect; view.GetWidth() > 0)
    {
        const float divider = ImGui::GetStyle().DockingSeparatorSize;
        RSR_TUT_TARGET_RECT("rebuild.editor.divider.left", ImVec2(view.Min.x - divider, view.Min.y),
                            ImVec2(view.Min.x, view.Max.y));
        RSR_TUT_TARGET_RECT("rebuild.editor.divider.right", ImVec2(view.Max.x, view.Min.y),
                            ImVec2(view.Max.x + divider, view.Max.y));
    }
    if (const auto *w = ImGui::FindWindowByName(map_layout::panel_info(MapPanel::Properties).window);
        w && w->DockIsActive && w->DockNode)
    {
        const float divider = ImGui::GetStyle().DockingSeparatorSize;
        const auto pane = w->DockNode->Rect();
        RSR_TUT_TARGET_RECT("rebuild.editor.divider.properties", ImVec2(pane.Min.x, pane.Min.y - divider),
                            ImVec2(pane.Max.x, pane.Min.y));
    }
    if (floating_row)
    {
        ImGui::SetCursorScreenPos(row_pos);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, studio_px(10));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {studio_px(6), studio_px(4)});
        ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(27, 29, 34, 232));
        if (ImGui::BeginChild("##floating-drawer", row_size, ImGuiChildFlags_AlwaysUseWindowPadding))
        {
            if (rt.focus_request == drawer_index)
                rt.focus_request = -1;
            rt.card = true;
            ImGui::PushID(drawer_index);
            studio_body(s, device, MapPanel(drawer_index));
            ImGui::PopID();
            rt.card = false;
        }
        ImGui::EndChild();
        ImGui::PopStyleColor();
        ImGui::PopStyleVar(2);
    }
    // The dock space above is an item, so after it the cursor sits at the drawer row, inside the row the tabs already
    // occupy. Do not jump past that row: a cursor moved beyond submitted content with no item after it is invalid ImGui
    // layout.
    s.active_right_tab = rt.triggers_drawn ? 8 : 0;
    rt.triggers_drawn = false;
    // Submit the authoring tabs together, ahead of diagnostics.
    for (int index = 0; index < map_layout::panel_count; ++index)
    {
        int i = index;
        if (shared_tools(preset))
        {
            if (index == int(MapPanel::Content))
                i = int(MapPanel::Place);
            else if (index > int(MapPanel::Content) && index <= int(MapPanel::Place))
                i = index - 1;
        }
        if (eff[std::size_t(i)] != Arrangement::Docked)
            continue;
        const auto &info = map_layout::panel_info(MapPanel(i));
        const bool view = i == int(MapPanel::Viewport);
        if (info.on_demand)
        {
            blend_paint::dock_panel(s, info.window);
            continue;
        }
        if (rt.focus_request == i)
        {
            select_panel_tab(info.window);
            rt.focus_request = -1;
        }
        ImGuiWindowFlags flags = ImGuiWindowFlags_NoCollapse;
        if (view || MapPanel(i) == MapPanel::ActivityBar)
            flags |= ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, view ? ImVec2{0, 0} : ImVec2{studio_px(6), studio_px(4)});
        bool keep = true;
        const bool grouped = shared_tools(preset) && preset.at(MapPanel(i)).slot == Slot::Left;
        if (grouped || MapPanel(i) == MapPanel::Build) // Build shares a dock and must not take it over at start
            flags |= ImGuiWindowFlags_NoFocusOnAppearing;
        // Panels dock around the viewport and the tool rail, which stay where the preset puts them. Set on the window:
        // a dock loses these flags when it is split or merged.
        if (view || (MapPanel(i) == MapPanel::ActivityBar && preset.at(MapPanel(i)).slot == Slot::Rail))
        {
            ImGuiWindowClass fixed;
            fixed.DockNodeFlagsOverrideSet =
                int(ImGuiDockNodeFlags_HiddenTabBar) | ImGuiDockNodeFlags_NoUndocking | ImGuiDockNodeFlags_NoDockingOverMe;
            ImGui::SetNextWindowClass(&fixed);
        }
        const bool open = ImGui::Begin(info.window, (view || grouped) ? nullptr : &keep, flags);
        ImGui::PopStyleVar();
        if (view)
            rt.viewport_rect = ImRect{ImGui::GetWindowPos(),
                                      {ImGui::GetWindowPos().x + ImGui::GetWindowSize().x,
                                       ImGui::GetWindowPos().y + ImGui::GetWindowSize().y}};
        if (view && open)
            RSR_TUT_TARGET_RECT("rebuild.editor.viewport", rt.viewport_rect.Min, rt.viewport_rect.Max);
        if (open)
        {
            if (preset.at(MapPanel(i)).slot == Slot::Bottom)
                rt.drawer = MapPanel(i);
            studio_body(s, device, MapPanel(i));
        }
        ImGui::End();
        if (!keep)
            rt.arrangement[std::size_t(i)] = Arrangement::Hidden;
    }
    const ImRect vr = rt.viewport_rect;
    const ImVec2 vs{std::max(1.f, vr.GetWidth()), std::max(1.f, vr.GetHeight())};
    const bool moved = vr.Min.x != rt.cards_view.Min.x || vr.Min.y != rt.cards_view.Min.y ||
                       vr.Max.x != rt.cards_view.Max.x || vr.Max.y != rt.cards_view.Max.y;
    for (int i = 0; i < map_layout::panel_count; ++i)
    {
        if (eff[std::size_t(i)] != Arrangement::Floating || (floating_row && i == drawer_index))
            continue;
        const auto &info = map_layout::panel_info(MapPanel(i));
        auto &c = rt.cards[std::size_t(i)];
        const bool together =
            eff[int(MapPanel::Outliner)] == Arrangement::Floating && eff[int(MapPanel::Place)] == Arrangement::Floating;
        if (together && MapPanel(i) == MapPanel::Place)
            continue;
        const auto panel = MapPanel(i);
        const bool drawer =
            studio_drawer(panel) && preset.bottom_full_width && preset.at(MapPanel::Content).slot == Slot::Bottom;
        ImVec2 position{vr.Min.x + c.x * vs.x, vr.Min.y + c.y * vs.y},
            extent{std::max(120.f, c.w * vs.x), std::max(80.f, c.h * vs.y)};
        if ((rt.cards_dirty || moved || drawer) && preset.name == "Studio" && !map_layout::has_override(preset.name))
        {
            const float margin = studio_px(10), indent = std::max(studio_px(56), rt.overlay_left + margin);
            const float bottom = vr.Max.y - margin;
            const float top =
                vr.Min.y + std::min(studio_px(150), std::max(studio_px(86), bottom - vr.Min.y - studio_px(420)));
            if (panel == MapPanel::Properties || panel == MapPanel::Outliner || panel == MapPanel::Place)
            {
                const bool right = panel == MapPanel::Properties;
                extent = {studio_px(right ? 350 : 294),
                          std::min(studio_px(right ? 440 : 398), std::max(studio_px(80), bottom - top))};
                position = {right ? vr.Max.x - margin - extent.x : vr.Min.x + indent, top};
            }
        }
        extent = {std::clamp(extent.x, 1.f, vs.x), std::clamp(extent.y, 1.f, vs.y)};
        position.x = std::clamp(position.x, vr.Min.x, std::max(vr.Min.x, vr.Max.x - extent.x));
        position.y = std::clamp(position.y, vr.Min.y, std::max(vr.Min.y, vr.Max.y - extent.y));
        ImGui::SetNextWindowSizeConstraints({1, 1}, vs);
        const ImGuiCond cond = rt.cards_dirty || moved ? ImGuiCond_Always : ImGuiCond_Appearing;
        ImGui::SetNextWindowPos(position, cond);
        ImGui::SetNextWindowSize(extent, cond);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, IM_COL32(27, 29, 34, 232));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, studio_px(10));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {studio_px(8), studio_px(6)});
        const bool open = ImGui::Begin(info.card, nullptr,
                                       ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoTitleBar |
                                           ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoCollapse);
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor();
        if (open)
        {
            rt.card = true;
            rt.together = together && panel == MapPanel::Outliner;
            if (rt.together)
            {
                if (rt.focus_request == int(MapPanel::Place) || rt.focus_request == int(MapPanel::Outliner))
                {
                    rt.place_active = rt.focus_request == int(MapPanel::Place);
                    rt.focus_request = -1;
                }
                ui::push_font_small();
                if (studio_button("scene", "Outliner", SI::None, SS::Tab, !rt.place_active))
                    rt.place_active = false;
                studio_next(studio_width("Place"));
                if (studio_button("place", "Place", SI::None, SS::Tab, rt.place_active))
                    rt.place_active = true;
                ui::pop_font();
                if (rt.place_active)
                {
                    studio_next(ui::met().icon_button);
                    studio_pin(MapPanel::Place, true);
                }
                studio_body(s, device, rt.place_active ? MapPanel::Place : MapPanel::Outliner);
            }
            else
            {
                if (!drawer && panel != MapPanel::Place && panel != MapPanel::Outliner && panel != MapPanel::Properties)
                {
                    ImGui::TextDisabled("%s", info.on_demand ? blend_paint::picker_title() : info.title);
                    studio_next(ui::met().icon_button);
                    studio_pin(panel, true);
                }
                studio_body(s, device, panel);
            }
            rt.card = rt.together = false;
            ImVec2 pos = ImGui::GetWindowPos();
            const ImVec2 sz = ImGui::GetWindowSize();
            const ImVec2 clamped{std::clamp(pos.x, vr.Min.x, std::max(vr.Min.x, vr.Max.x - std::min(sz.x, vs.x))),
                                 std::clamp(pos.y, vr.Min.y, std::max(vr.Min.y, vr.Max.y - std::min(sz.y, vs.y)))};
            if (clamped.x != pos.x || clamped.y != pos.y)
            {
                ImGui::SetWindowPos(clamped);
                pos = clamped;
            }
            c = {(pos.x - vr.Min.x) / vs.x, (pos.y - vr.Min.y) / vs.y, sz.x / vs.x, sz.y / vs.y};
        }
        ImGui::End();
    }
    rt.cards_dirty = rt.rebuild_dock;
    rt.cards_view = vr;
    layout_popups(s);
}
