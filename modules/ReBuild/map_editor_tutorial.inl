// Tutorial hooks of ReBuild (contract: research/tutorials/API.md; content: src/tutorials/tut_rebuild*.cpp). Reports
// editor state, notices what just happened, serves the requests of the rebuild.editor tutorials, and puts the user's
// layout, view and map back when a tutorial ends. Included by map_editor.cpp; idle unless a tutorial runs.
namespace map_layout
{
void hold_session_saves(bool hold); // map_editor_layout.cpp
}
namespace map_editor_detail
{
void gizmo_tool(State &s, MapGizmoMode mode); // map_editor_tools.inl
bool plain_tool_state(const State &s);        // map_editor_tools.inl
void hide_selection(State &s);                // map_editor_edit_ops.inl
void unhide_all(State &s);                    // map_editor_edit_ops.inl

namespace tutorial_hooks
{
namespace tut = ui::tutorial;

// Everything a tutorial may change that is not part of the map.
struct Snapshot
{
    // layout choices (kept in the user's layout file by map_layout)
    map_layout::Workspace workspace{};
    std::array<map_layout::WorkspaceChoice, map_layout::workspace_count> choices{};
    // live arrangement, and the dock tree as the user sized it
    LayoutRuntime runtime;
    std::optional<map_layout::Preset> dock;
    std::uint64_t dock_builds{};
    // view and tools
    ViewEffects effects;
    Camera camera;
    MapGizmoMode gizmo{};
    std::string scene_filter;
    std::unordered_set<std::string> open_classes;
    float grid{}, speed{};
    int move_plane{};
    bool wire{}, show_grid{}, labels{}, hide_markers{}, hide_decals{}, move_tool{}, move_grid{}, move_objects{},
        move_solid{}, auto_focus{}, overlays_hidden{}, shortcuts{};
    decltype(EditOps::saved_grid) saved_grid{};
    decltype(EditOps::saved_labels) saved_labels{};
    // the map that was open
    std::filesystem::path path;
    std::uint64_t generation{};
};
struct Seen
{
    std::uint64_t revision{}, highest{}, generation{};
    Vec3 eye{};
    float grid{};
    bool hidden{}, valid{};
};
struct Hooks
{
    std::optional<Snapshot> kept;    // taken when a tutorial starts
    std::optional<Snapshot> pending; // arrangement still to be applied by the dock host
    std::filesystem::path reopen;
    Camera reopen_camera;
    std::uint64_t dock_builds{};
    bool exit_registered{}, frame_whole_map{};
    Seen seen;
};
inline Hooks hooks;

bool docking()
{
    return (ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_DockingEnable) != 0;
}
bool practice_map(const State &s)
{
    return !s.path.empty() && tut::in_workspace(s.path);
}
bool unsaved(const State &s)
{
    return (s.editor.dirty() || s.unsaved_import) && !practice_map(s);
}
// Layout changes a tutorial makes stay out of the user's layout file; the user's own clicks save as always.
struct LayoutHold
{
    LayoutHold() { map_layout::hold_session_saves(true); }
    ~LayoutHold() { map_layout::hold_session_saves(false); }
};

Snapshot take(const State &s)
{
    Snapshot k;
    k.workspace = map_layout::active_workspace();
    for (int i = 0; i < map_layout::workspace_count; ++i)
        k.choices[std::size_t(i)] = map_layout::choice(map_layout::Workspace(i));
    k.runtime = layout_rt;
    if (layout_rt.dock_id && ImGui::DockBuilderGetNode(layout_rt.dock_id))
        k.dock = map_layout::capture(layout_rt.dock_id, map_layout::active_preset(), layout_rt.open_last,
                                     layout_rt.cards);
    k.dock_builds = hooks.dock_builds;
    k.effects = s.effects;
    k.camera = s.camera;
    k.gizmo = s.gizmo_mode;
    k.scene_filter = s.scene_filter;
    k.open_classes = s.outline_groups_open;
    k.grid = s.grid;
    k.speed = s.speed;
    k.move_plane = s.move_plane;
    k.wire = s.wire;
    k.show_grid = s.show_grid;
    k.labels = s.show_marker_labels;
    k.hide_markers = s.hide_point_markers;
    k.hide_decals = s.hide_decals;
    k.move_tool = s.move_tool;
    k.move_grid = s.move_grid;
    k.move_objects = s.move_objects;
    k.move_solid = s.move_solid;
    k.auto_focus = s.auto_focus;
    k.overlays_hidden = s.edit_ops.overlays_hidden;
    k.saved_grid = s.edit_ops.saved_grid;
    k.saved_labels = s.edit_ops.saved_labels;
    k.shortcuts = s.show_shortcuts;
    k.path = s.path;
    k.generation = s.editor.load_generation();
    return k;
}
void restore_choices(const Snapshot &k)
{
    bool same = map_layout::active_workspace() == k.workspace;
    for (int i = 0; i < map_layout::workspace_count; ++i)
    {
        const auto &now = map_layout::choice(map_layout::Workspace(i));
        const auto &was = k.choices[std::size_t(i)];
        same &= now.preset == was.preset && now.floating == was.floating;
    }
    if (same)
        return;
    for (int i = 0; i < map_layout::workspace_count; ++i)
    {
        const auto &was = k.choices[std::size_t(i)];
        const auto now = map_layout::choice(map_layout::Workspace(i));
        if (now.preset == was.preset && now.floating == was.floating)
            continue;
        map_layout::set_workspace(map_layout::Workspace(i));
        if (now.preset != was.preset)
            map_layout::select_preset(was.preset);
        map_layout::set_floating(was.floating);
    }
    map_layout::set_workspace(k.workspace);
}
void restore()
{
    hooks.exit_registered = false;
    if (!hooks.kept)
        return;
    auto k = std::move(*hooks.kept);
    hooks.kept.reset();
    hooks.frame_whole_map = false;
    restore_choices(k);
    if (!state)
        return;
    auto &s = *state;
    s.effects = k.effects;
    if (plain_tool_state(s))
    {
        s.gizmo_mode = k.gizmo;
        s.move_tool = k.move_tool;
    }
    s.scene_filter = k.scene_filter;
    s.outline_groups_open = k.open_classes;
    ++s.outline_generation;
    s.grid = k.grid;
    s.speed = k.speed;
    s.move_plane = k.move_plane;
    s.wire = k.wire;
    s.show_grid = k.show_grid;
    s.show_marker_labels = k.labels;
    s.hide_point_markers = k.hide_markers;
    s.hide_decals = k.hide_decals;
    s.move_grid = k.move_grid;
    s.move_objects = k.move_objects;
    s.move_solid = k.move_solid;
    s.auto_focus = k.auto_focus;
    s.edit_ops.overlays_hidden = k.overlays_hidden;
    s.edit_ops.saved_grid = k.saved_grid;
    s.edit_ops.saved_labels = k.saved_labels;
    s.show_shortcuts = k.shortcuts;
    refresh_background_grid(s);
    changed(s);
    if (s.editor.load_generation() == k.generation)
        s.camera = k.camera;
    else if (practice_map(s) && !k.path.empty() && !tut::in_workspace(k.path))
    {
        // The next editor frame reopens it, so closing the app never starts a load.
        hooks.reopen = k.path;
        hooks.reopen_camera = k.camera;
    }
    hooks.pending = std::move(k);
}
// Called by every request handler: the way back also has to run when the app closes during a tutorial.
void keep_way_back()
{
    if (std::exchange(hooks.exit_registered, true))
        return;
    tut::on_exit([] { restore(); });
}

std::vector<std::string_view> split(std::string_view text, char separator)
{
    std::vector<std::string_view> parts;
    while (!text.empty())
    {
        const auto at = text.find(separator);
        parts.push_back(text.substr(0, at));
        text = at == std::string_view::npos ? std::string_view{} : text.substr(at + 1);
    }
    return parts;
}
bool numbers(const char *text, Vec3 &out)
{
    std::istringstream in(text);
    in.imbue(std::locale::classic());
    return bool(in >> out.x >> out.y >> out.z);
}
const Entity *named(const State &s, std::string_view name)
{
    for (const auto &e : s.editor.document().entities)
        if (e.property("targetname") == name || e.property("_editor_group_name") == name)
            return &e;
    return nullptr;
}
// Selects the named objects through the editor's own selection; true when that changed anything.
bool select_named(State &s, std::string_view names)
{
    std::vector<ObjectId> ids;
    for (const auto name : split(names, ','))
        if (const auto *e = named(s, name))
            ids.push_back(e->id);
    if (ids == s.editor.selection())
        return false;
    s.editor.clear_selection();
    for (const auto id : ids)
        s.editor.select(id, true);
    s.selected_face.reset();
    selection_changed(s);
    return true;
}
std::optional<MapGizmoMode> tool_named(std::string_view name)
{
    if (name == "Select")
        return MapGizmoMode::Select;
    if (name == "Move")
        return MapGizmoMode::Move;
    if (name == "Rotate")
        return MapGizmoMode::Rotate;
    if (name == "Scale")
        return MapGizmoMode::Scale;
    return {};
}
// At eye height behind the first player start, looking the way that player will.
void start_view(State &s)
{
    for (const auto &e : s.editor.document().entities)
        if (rb_class_is_s3("player_start", e.property("classname")))
        {
            Vec3 angles{};
            if (!numbers(e.property("angles").c_str(), angles))
                angles = {};
            s.camera.custom = false;
            s.camera.yaw = angles.y * .017453292519943295;
            s.camera.pitch = std::clamp(-angles.x * .017453292519943295, -1.55, 1.55);
            s.camera.eye = e.origin() + Vec3{0, 0, 64} - s.camera.forward() * 128;
            return;
        }
    frame_all(s);
}
void show_outliner(State &s)
{
    script_outliner::close();
    layout_rt.layers = false;
    focus_panel(s, MapPanel::Outliner);
}
void set_filter(State &s, const char *text)
{
    std::snprintf(layout_rt.scene_query, sizeof(layout_rt.scene_query), "%s", text);
    s.scene_filter = layout_rt.scene_query;
}
void close_recovery()
{
    auto &g = *ImGui::GetCurrentContext();
    for (int i = 0; i < g.OpenPopupStack.Size; ++i)
        if (const auto *w = g.OpenPopupStack[i].Window; w && std::string_view(w->Name) == "Map recovery")
        {
            ImGui::ClosePopupToLevel(i, true);
            return;
        }
}
void edit(State &s, std::string_view action)
{
    if (action == "overlays_on" || action == "overlays_off")
    {
        if (s.edit_ops.overlays_hidden != (action == "overlays_off"))
            toggle_overlays(s);
        return;
    }
    if (!practice_map(s))
        return;
    if (action == "copy")
        clipboard_action(s, ClipboardAction::Copy);
    else if (action == "cut")
        clipboard_action(s, ClipboardAction::Cut);
    else if (action == "paste")
        clipboard_action(s, ClipboardAction::Paste);
    else if (action == "duplicate")
        clipboard_action(s, ClipboardAction::Duplicate);
    else if (action == "hide")
        hide_selection(s);
    else if (action == "reveal")
        unhide_all(s);
    else if (action == "undo" || action == "redo")
    {
        finish_material_stroke(s);
        if (action == "undo")
            s.editor.undo();
        else
            s.editor.redo();
        changed(s);
    }
    else if (action == "delete")
    {
        if (s.editor.erase_selection())
            RSR_TUT_EVENT("rebuild.editor.deleted");
        changed(s);
    }
    else if (action == "group" || action == "ungroup")
    {
        std::string error;
        const bool group = action == "group";
        if (group ? group_selected_brushes(s.editor, "Brush group", error) : ungroup_selected_brushes(s.editor, error))
        {
            adopt_group_edit(s);
            if (group)
                RSR_TUT_EVENT("rebuild.editor.grouped");
            else
                RSR_TUT_EVENT("rebuild.editor.ungrouped");
        }
        else
            s.status = error;
    }
}
void turn_or_scale(State &s, GeometryTransformOptions options)
{
    Vec3 low, high;
    if (!practice_map(s) || !selection_extent(s.editor, s.editor.selection(), low, high))
        return;
    options.pivot = (low + high) * .5;
    GeometryTransformStats stats;
    std::string error;
    if (redo_box::transform(s, options, stats, error))
        changed(s);
    else
        s.status = error;
}
void layout_request(State &s, std::string_view name)
{
    LayoutHold hold;
    if (name == "docked" || name == "floating")
        map_layout::set_floating(name == "floating");
    else if (name == "full")
        layout_rt.hide_all = true;
    else if (name == "panels")
    {
        layout_rt.hide_all = false;
        layout_rt.slot_hidden = {};
    }
    else if (map_layout::find_preset(name) && map_layout::active_preset().name != name)
        map_layout::select_preset(name);
}

void requests(State &s)
{
    if (const char *arg = RSR_TUT_REQUEST("rebuild.load_example"))
    {
        keep_way_back();
        if (unsaved(s))
            s.status = "Save your map first. The tutorial did not replace it.";
        else
        {
            std::string error;
            if (map_editor_load_path(tut::example(arg), error))
                start_view(s);
            else
                s.status = error;
        }
    }
    if (RSR_TUT_DO("rebuild.editor.begin"))
        keep_way_back();
    if (const char *arg = RSR_TUT_REQUEST("rebuild.editor.show_panel"))
    {
        keep_way_back();
        for (int i = 0; i < map_layout::panel_count; ++i)
            if (std::string_view(map_layout::panel_info(MapPanel(i)).title) == arg)
            {
                if (MapPanel(i) == MapPanel::Outliner)
                    show_outliner(s);
                else
                    focus_panel(s, MapPanel(i));
            }
    }
    if (const char *arg = RSR_TUT_REQUEST("rebuild.editor.show_tab"))
    {
        keep_way_back();
        for (int i = 0; i < int(PropTab::Count); ++i)
            if (std::string_view(map_layout::prop_tab_name(PropTab(i))) == arg)
                focus_prop_tab(s, PropTab(i));
    }
    if (const char *arg = RSR_TUT_REQUEST("rebuild.editor.show_object"))
    {
        keep_way_back();
        show_outliner(s);
        set_filter(s, "");
        if (std::exchange(layout_rt.filter, 0))
            ++s.outline_generation;
        if (const auto *e = named(s, arg))
            s.outline_groups_open.insert(e->property("classname"));
    }
    if (const char *arg = RSR_TUT_REQUEST("rebuild.editor.show_object_page"))
    {
        keep_way_back();
        select_named(s, arg);
        focus_prop_tab(s, PropTab::Object);
    }
    if (const char *arg = RSR_TUT_REQUEST("rebuild.editor.select"))
    {
        keep_way_back();
        select_named(s, arg);
    }
    if (const char *arg = RSR_TUT_REQUEST("rebuild.editor.prepare"))
    {
        keep_way_back();
        if (const auto parts = split(arg, ':'); parts.size() == 2)
        {
            if (const auto tool = tool_named(parts[0]))
                gizmo_tool(s, *tool);
            if (select_named(s, parts[1]))
                rebuild_and_focus(s, true);
        }
    }
    if (const char *arg = RSR_TUT_REQUEST("rebuild.editor.tool"))
    {
        keep_way_back();
        if (const auto tool = tool_named(arg))
            gizmo_tool(s, *tool);
    }
    if (const char *arg = RSR_TUT_REQUEST("rebuild.editor.move"))
    {
        keep_way_back();
        if (Vec3 by; practice_map(s) && numbers(arg, by) && redo_box::move(s, by))
            changed(s);
    }
    if (const char *arg = RSR_TUT_REQUEST("rebuild.editor.rotate"))
    {
        keep_way_back();
        GeometryTransformOptions options;
        if (numbers(arg, options.rotation_degrees))
            turn_or_scale(s, options);
    }
    if (const char *arg = RSR_TUT_REQUEST("rebuild.editor.scale"))
    {
        keep_way_back();
        GeometryTransformOptions options;
        if (const double by = std::atof(arg); by > 0)
        {
            options.scale = {by, by, by};
            turn_or_scale(s, options);
        }
    }
    if (const char *arg = RSR_TUT_REQUEST("rebuild.editor.edit"))
    {
        keep_way_back();
        edit(s, arg);
    }
    if (const char *arg = RSR_TUT_REQUEST("rebuild.editor.camera"))
    {
        keep_way_back();
        const std::string_view view = arg;
        hooks.frame_whole_map = false;
        if (view == "start")
            start_view(s);
        else if (view == "step")
        {
            s.camera.eye = s.camera.eye + s.camera.forward() * double(s.grid);
            RSR_TUT_EVENT("rebuild.editor.flew");
        }
        else if (view == "frame")
        {
            rebuild_and_focus(s, true);
            RSR_TUT_EVENT("rebuild.editor.framed");
        }
        else if (view == "all")
        {
            hooks.frame_whole_map = true;
            RSR_TUT_EVENT("rebuild.editor.framed_all");
        }
        else if (view == "outside")
        {
            select_named(s, "");
            hooks.frame_whole_map = true;
        }
    }
    if (const char *arg = RSR_TUT_REQUEST("rebuild.editor.shading"))
    {
        keep_way_back();
        const std::string_view mode = arg;
        s.wire = mode == "wireframe";
        s.effects.lighting_only = mode == "solid";
        s.effects.native_shaders = mode == "native";
        s.effects.albedo_only = false;
        changed(s);
    }
    if (const char *arg = RSR_TUT_REQUEST("rebuild.editor.grid"))
    {
        keep_way_back();
        step_grid(s, std::string_view(arg) == "halve" ? -1.f : 1.f);
    }
    if (const char *arg = RSR_TUT_REQUEST("rebuild.editor.filter"))
    {
        keep_way_back();
        set_filter(s, arg);
    }
    if (const char *arg = RSR_TUT_REQUEST("rebuild.editor.outliner_page"))
    {
        keep_way_back();
        show_outliner(s);
        layout_rt.layers = std::string_view(arg) == "Layers";
    }
    if (const char *arg = RSR_TUT_REQUEST("rebuild.editor.layout"))
    {
        keep_way_back();
        layout_request(s, arg);
    }
    if (const char *arg = RSR_TUT_REQUEST("rebuild.editor.show_workspace"))
    {
        keep_way_back();
        LayoutHold hold;
        for (int i = 0; i < map_layout::workspace_count; ++i)
            if (std::string_view(map_layout::workspace_name(map_layout::Workspace(i))) == arg)
                switch_workspace(s, map_layout::Workspace(i));
    }
    if (const char *arg = RSR_TUT_REQUEST("rebuild.editor.window"))
    {
        keep_way_back();
        const std::string_view window = arg;
        if (window == "shortcuts")
            s.show_shortcuts = true;
        else if (window == "recovery")
            s.show_recovery_popup = true;
        else if (window == "close")
        {
            s.show_shortcuts = false;
            close_recovery();
        }
    }
}

// What happened since the last frame, read from the document itself, so every way to do a thing counts: undo lowers
// the revision, redo returns to one already seen, a new edit is above every revision seen.
void events(State &s)
{
    auto &seen = hooks.seen;
    const auto revision = s.editor.revision(), generation = s.editor.load_generation();
    const bool hidden = !s.hidden_objects.empty();
    if (seen.valid && seen.generation != generation)
    {
        if (practice_map(s))
            RSR_TUT_EVENT("rebuild.editor.example_loaded");
        seen.valid = false;
    }
    if (seen.valid)
    {
        if (revision < seen.revision)
            RSR_TUT_EVENT("rebuild.editor.undone");
        else if (revision > seen.revision && revision <= seen.highest)
            RSR_TUT_EVENT("rebuild.editor.redone");
        else if (revision > seen.highest)
        {
            RSR_TUT_EVENT("rebuild.editor.edited");
            if (const auto &op = redo_box::current(); op && op->owner == &s && op->after == revision)
            {
                if (op->name == "Move")
                    RSR_TUT_EVENT("rebuild.editor.moved");
                else if (op->name == "Rotate")
                    RSR_TUT_EVENT("rebuild.editor.rotated");
                else if (op->name == "Scale")
                    RSR_TUT_EVENT("rebuild.editor.scaled");
            }
        }
        if (s.flying && length(s.camera.eye - seen.eye) > 0)
            RSR_TUT_EVENT("rebuild.editor.flew");
        if (s.grid != seen.grid)
            RSR_TUT_EVENT("rebuild.editor.grid_changed");
        if (seen.hidden && !hidden)
            RSR_TUT_EVENT("rebuild.editor.revealed");
    }
    seen = {revision, seen.valid ? std::max(seen.highest, revision) : revision, generation, s.camera.eye, s.grid, hidden,
            true};
}
void states(const State &s)
{
    RSR_TUT_STATE("rebuild.unsaved", unsaved(s));
    RSR_TUT_STATE("rebuild.has_map", practice_map(s));
    RSR_TUT_STATE("rebuild.editor.selected", !s.editor.selection().empty());
    RSR_TUT_STATE("rebuild.editor.selected_many", s.editor.selection().size() > 1);
    RSR_TUT_STATE("rebuild.editor.nothing_selected", s.editor.selection().empty());
    RSR_TUT_STATE("rebuild.editor.has_hidden", !s.hidden_objects.empty());
    RSR_TUT_STATE("rebuild.editor.overlays_hidden", s.edit_ops.overlays_hidden);
    RSR_TUT_STATE("rebuild.editor.overlays_shown", !s.edit_ops.overlays_hidden);
    RSR_TUT_STATE("rebuild.editor.filter_empty", s.scene_filter.empty());
    RSR_TUT_STATE("rebuild.editor.layers_page", layout_rt.layers);
    RSR_TUT_STATE("rebuild.editor.tool_select", plain_tool_state(s) && s.gizmo_mode == MapGizmoMode::Select);
    RSR_TUT_STATE("rebuild.editor.tool_move", plain_tool_state(s) && s.gizmo_mode == MapGizmoMode::Move);
    RSR_TUT_STATE("rebuild.editor.tool_rotate", plain_tool_state(s) && s.gizmo_mode == MapGizmoMode::Rotate);
    RSR_TUT_STATE("rebuild.editor.tool_scale", plain_tool_state(s) && s.gizmo_mode == MapGizmoMode::Scale);
    RSR_TUT_STATE("rebuild.editor.layout_workbench", map_layout::active_preset().name == "Workbench");
    RSR_TUT_STATE("rebuild.editor.layout_studio", map_layout::active_preset().name == "Studio");
    RSR_TUT_STATE("rebuild.editor.workspace_terrain", map_layout::active_workspace() == map_layout::Workspace::Terrain);
    RSR_TUT_STATE("rebuild.editor.workspace_layout", map_layout::active_workspace() == map_layout::Workspace::Layout);
    RSR_TUT_STATE("rebuild.editor.floating", map_layout::floating());
    RSR_TUT_STATE("rebuild.editor.docked", !map_layout::floating());
    RSR_TUT_STATE("rebuild.editor.full_view", layout_rt.hide_all);
    RSR_TUT_STATE("rebuild.editor.panels_shown", !layout_rt.hide_all);
    RSR_TUT_STATE("rebuild.editor.shortcuts_open", s.show_shortcuts);
}
void reopen_user_map(State &s)
{
    if (hooks.reopen.empty())
        return;
    const auto path = std::exchange(hooks.reopen, {});
    if (!practice_map(s))
        return;
    // Changes in the practice map are left for the user to keep or drop.
    if (s.editor.dirty())
    {
        s.status = "The practice map is still open. Your own map is in File, Recent projects.";
        return;
    }
    std::string error;
    if (map_editor_load_path(path, error))
        s.camera = hooks.reopen_camera;
    else
        s.status = error;
}
// Once per editor frame, before any of its UI.
void frame(State &s)
{
    if (!tut::g_live)
    {
        if (hooks.kept)
            restore();
        hooks.seen.valid = false;
        reopen_user_map(s);
        return;
    }
    // The arrangement exists once the dock host has drawn; until then requests wait.
    const bool ready = !docking() || (layout_rt.applied && !hooks.pending);
    if (ready && !hooks.kept)
        hooks.kept = take(s);
    states(s);
    events(s);
    if (ready)
        requests(s);
    if (Vec3 low, high; hooks.frame_whole_map && scene_bounds(s, low, high))
    {
        hooks.frame_whole_map = false;
        frame_all(s);
    }
}
} // namespace tutorial_hooks

// Dock host, once any preset change is applied: the user's own arrangement returns over the preset's defaults.
void tutorial_dock_arrangement()
{
    auto &hooks = tutorial_hooks::hooks;
    if (!hooks.pending)
        return;
    auto &rt = layout_rt;
    const auto &was = hooks.pending->runtime;
    rt.arrangement = was.arrangement;
    rt.pinned = was.pinned;
    rt.cards = was.cards;
    rt.cards_dirty = true;
    rt.slot_hidden = was.slot_hidden;
    rt.prop_tab = was.prop_tab;
    rt.tool_tab = was.tool_tab;
    rt.expanded = was.expanded;
    rt.layers = was.layers;
    rt.filter = was.filter;
    rt.drawer = was.drawer;
    rt.hide_all = was.hide_all;
    rt.content_tab = rt.content_request = was.content_tab;
    rt.place_open = was.place_open;
    rt.place_category = was.place_category;
    rt.place_active = was.place_active;
    rt.workspace_focus = rt.focus_request = -1;
    std::copy(std::begin(was.scene_query), std::end(was.scene_query), std::begin(rt.scene_query));
    std::copy(std::begin(was.property_filter), std::end(was.property_filter), std::begin(rt.property_filter));
    if (rt.rebuild_dock || hooks.dock_builds != hooks.pending->dock_builds)
        rt.rebuild_dock = true;
    else
        hooks.pending.reset();
}
// Dock host, before it builds the dock tree: the user's own panel sizes and positions return with it.
void tutorial_dock_plan(map_layout::Preset &plan)
{
    auto &hooks = tutorial_hooks::hooks;
    ++hooks.dock_builds;
    if (!hooks.pending)
        return;
    if (hooks.pending->dock)
        plan = *hooks.pending->dock;
    hooks.pending.reset();
}
} // namespace map_editor_detail
