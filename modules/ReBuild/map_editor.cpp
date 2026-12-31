#include "map_editor_internal.hpp"
#include "foundation/close_questions.hpp"
#include "foundation/dialogs.hpp"
#include "map_script_outliner.hpp"
#include "map_reference_map.hpp"
#include "modules/ReBuild/map_bsp_lump_read.hpp"
#include "foundation/ui_tutorial.hpp"

namespace rsr
{
void map_editor_detail::remember_open_view()
{
    if (!state)
        return;
    const auto &project = state->path.empty() ? state->import_source : state->path;
    // The saved view of this project is still to be applied: the current one is not the user's.
    if (project.empty() || state->view_pending)
        return;
    const auto &c = state->camera;
    map::remember_map_view(project, {c.eye, c.yaw, c.pitch, c.custom, c.custom_forward, c.custom_right, c.custom_up});
}
static void restore_saved_view(State &s, const std::filesystem::path &project)
{
    s.view_pending = !map::map_views_loaded();
    if (s.view_pending)
        return;
    const auto view = map::saved_map_view(project);
    if (!view)
        return;
    s.camera.eye = s.marker_eye = view->eye;
    s.camera.yaw = view->yaw;
    s.camera.pitch = std::clamp(view->pitch, -1.55, 1.55);
    s.camera.custom = view->custom;
    s.camera.custom_forward = view->forward;
    s.camera.custom_right = view->right;
    s.camera.custom_up = view->up;
}
void map_editor_set_font(ImFont *font)
{
    editor_font = font;
    editor_font_context = ImGui::GetCurrentContext();
    if (editor_font_context)
    {
        text_preferences();
        initialize_map_keybindings();
        initialize_map_recent_projects();
        initialize_starting_map();
        map::initialize_map_view_memory(remember_open_view);
        initialize_viewport_preferences();
        brush_presets::initialize_preferences();
        model_picker::initialize_preferences();
        blend_paint::initialize_preferences();
    }
}
// ReBuild's colours: lighter controls on dark wells, readable grey text, lit tiles. Light themes keep the kit's.
static void editor_tokens_tune(ui::Tokens &t, bool light)
{
    if (light)
        return;
    t.bg = IM_COL32(0x15, 0x17, 0x1a, 255);
    t.raised = IM_COL32(0x33, 0x37, 0x3e, 255);
    t.hover = IM_COL32(0x3f, 0x44, 0x4d, 255);
    t.line = IM_COL32(0x36, 0x3a, 0x42, 255);
    t.text = IM_COL32(0xe2, 0xe4, 0xe8, 255);
    t.dim = IM_COL32(0xa1, 0xa8, 0xb4, 255);
    t.faint = IM_COL32(0x7b, 0x82, 0x8d, 255);
    t.popup = IM_COL32(0x21, 0x24, 0x29, 255);
    t.on_accent = IM_COL32(0x0c, 0x27, 0x18, 255);
    t.warn = IM_COL32(0xf0, 0xbd, 0x4a, 255);
    t.tile_top = IM_COL32(0x7d, 0x85, 0x8d, 255);
    t.tile_bottom = IM_COL32(0x4a, 0x50, 0x58, 255);
    t.tile_edge = IM_COL32(0x59, 0x60, 0x6c, 255);
}
static std::optional<ui::TokensScope> editor_tokens;
void push_map_editor_style()
{
    // The host and editor nest style scopes. Apply the saved zoom exactly once.
    editor_styles.push_back(ImGui::GetStyle());
    if (editor_styles.size() == 1)
    {
        editor_metrics.emplace();
        const float base = std::max(19.f, ImGui::GetStyle().FontSizeBase);
        ImGui::GetStyle().FontSizeBase = base * text_preferences().percent / 100.f;
        ui::kit_begin_frame();
        editor_tokens.emplace(editor_tokens_tune);
    }
    const auto &m = ui::met();
    const auto &t = ui::tok();
    ImGui::PushFont(editor_font_context == ImGui::GetCurrentContext() ? editor_font : nullptr, m.type_body);
    auto &style = ImGui::GetStyle();
    style.WindowPadding = {m.space_s, m.space_xs};
    style.FramePadding = {m.space_s, 5 * m.scale};
    style.ItemSpacing = {m.space_xs, m.space_xs};
    style.ItemInnerSpacing = style.ItemSpacing;
    style.CellPadding = {m.space_xs, 0};
    style.IndentSpacing = 16 * m.scale;
    style.FrameRounding = 5 * m.scale;
    style.ChildRounding = 0;
    style.WindowRounding = 0;
    style.PopupRounding = m.radius_l;
    style.FrameBorderSize = style.ChildBorderSize = style.TabBorderSize = 0;
    style.PopupBorderSize = 1;
    auto color = [&](ImGuiCol key, ImU32 c) {
        style.Colors[key] = ImGui::ColorConvertU32ToFloat4(c);
    };
    color(ImGuiCol_Text, t.text);
    color(ImGuiCol_TextDisabled, t.dim);
    color(ImGuiCol_WindowBg, t.panel);
    color(ImGuiCol_ChildBg, 0);
    color(ImGuiCol_PopupBg, t.popup);
    color(ImGuiCol_Border, t.line);
    color(ImGuiCol_Separator, t.line);
    color(ImGuiCol_FrameBg, t.bg);
    color(ImGuiCol_FrameBgHovered, t.hover);
    color(ImGuiCol_FrameBgActive, t.raised);
    color(ImGuiCol_MenuBarBg, t.bg);
    color(ImGuiCol_Button, t.raised);
    color(ImGuiCol_ButtonHovered, t.hover);
    color(ImGuiCol_ButtonActive, t.accent_soft);
    color(ImGuiCol_CheckMark, t.accent);
    color(ImGuiCol_SliderGrab, t.accent);
    color(ImGuiCol_Header, t.accent_soft);
    color(ImGuiCol_HeaderHovered, t.hover);
    color(ImGuiCol_HeaderActive, t.accent_soft);
    color(ImGuiCol_Tab, t.panel);
    color(ImGuiCol_TabSelected, t.raised);
    color(ImGuiCol_TabSelectedOverline, t.accent);
}
void pop_map_editor_style()
{
    if (editor_styles.empty())
        return;
    ImGui::PopFont();
    ImGui::GetStyle() = editor_styles.back();
    editor_styles.pop_back();
    if (editor_styles.empty())
    {
        editor_tokens.reset();
        editor_metrics.reset();
    }
}
std::string map_editor_window_title()
{
    if (!state)
        state = std::make_unique<State>();
    auto &s = *state;
    return (s.path.empty() ? std::string("Untitled.rmap") : filename(s.path)) +
           (s.editor.dirty() || s.unsaved_import ? " *" : "") + " - ReSource Map Editor";
}
#include "map_editor_menu.inl"
#include "map_editor_tutorial.inl"

void draw_map_editor(ID3D11Device *device)
{
    if (!device)
    {
        ImGui::TextUnformatted("The 3D view needs a graphics card with Direct3D 11.");
        return;
    }
    struct ScopedStyle
    {
        ScopedStyle() { push_map_editor_style(); }
        ~ScopedStyle() { pop_map_editor_style(); }
    } scoped_style;
    if (!state)
        state = std::make_unique<State>();
    auto &s = *state;
    if (s.view_pending && map::map_views_loaded())
        restore_saved_view(s, s.path.empty() ? s.import_source : s.path);
    // First frame of an untouched editor; a path opened before it keeps its own contents.
    if (!std::exchange(s.started, true) && s.path.empty() && s.import_source.empty() && !s.editor.dirty() &&
        s.editor.document().entities.size() == 1 && s.editor.document().entities.front().brushes.empty() &&
        s.editor.document().terrains.empty())
        open_starting_map(s);
    // Items of a new map that come from the installed game land once their background data is ready.
    if (empty_map_poll(s.editor) || reference_map_poll(s.editor))
        s.rebuild = true;
    try
    {
        tutorial_hooks::frame(s);
        if (!(s.effects == remembered_view_effects))
        {
            remembered_view_effects = s.effects;
            ImGui::MarkIniSettingsDirty();
        }
        {
            StallTimer t{"ui:assets-poll"};
            stream_frame_begin(loading_screen.blocks_input());
            map_assets_poll(device, stream_left_ms(0));
            preset_pool::mount_missing_models(s.editor.load_generation());
            preset_pool::mount_missing_effects(s.editor.load_generation());
        }
        auto assets_revision = map_assets_geometry_revision();
        const bool assets_idle = map_assets_pending() == 0;
        // Asset arrivals append instances incrementally (cheap); a full build() only when the document state requires
        // it, or once loading is idle if a pending model failed and needs its marker. A background build in flight
        // takes the arrivals into account when installed (its pending_props).
        if ((s.asset_preview_revision != assets_revision || s.asset_append_more) && !s.build_job)
        {
            const double now = ImGui::GetTime();
            if (assets_idle || s.asset_append_more || now - s.asset_rebuild_time >= .25)
            {
                s.asset_preview_revision = assets_revision;
                s.asset_rebuild_time = now;
                s.asset_append_more = false;
                if (!s.rebuild && s.rendered_revision == s.editor.revision())
                { /* interactive: the shared streaming budget (resumed next frame via asset_append_more) instead of the
                     25 ms loading-screen budget */
                    const auto result = append_arrived_props(s, stream_left_ms(25) / 1000.);
                    if (result == AppendResult::Full)
                        s.rebuild = true;
                    else if (result == AppendResult::More)
                        s.asset_append_more = true;
                }
                else
                    s.rebuild = true;
            }
        }
        if (s.asset_marker_rebuild && !s.build_job && !s.asset_append_more && map_assets_pending() == 0 &&
            s.asset_preview_revision == assets_revision)
        {
            s.asset_marker_rebuild = false;
            s.rebuild = true;
            s.geometry_key.reset();
            rsr::load_trace("editor: full rebuild for failed-model markers");
        }
        if (s.show_shortcuts)
        {
            ImGui::SetNextWindowSize({700, 650}, ImGuiCond_FirstUseEver);
            if (ImGui::Begin("Keyboard shortcuts", &s.show_shortcuts))
            {
                RSR_TUT_TARGET_WINDOW("rebuild.editor.shortcuts");
                draw_map_keybindings_settings();
            }
            ImGui::End();
        }
        draw_cheat_sheet(s);
        if (!(ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_DockingEnable))
            draw_editor_authoring_windows(s, false);
        const bool docked_ui =
            (ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_DockingEnable) !=
            0; /* ui1 WP0: dock host in the app; legacy table when docking is off (headless tests, renders) */
        {
            StallTimer t{"ui:toolbar"};
            toolbar(s);
        }
        recovery_dialog(s);
        retail_map_dialog(s);
        poll_vpk_open(s);
        {
            StallTimer t{"ui:move-universe"};
            refresh_move_universe(s);
        }
        poll_recovery(s);
        poll_save(s);
        ImGui::Separator();
        const float height = std::max(1.f, ImGui::GetContentRegionAvail().y);
        ImGuiTableFlags flags =
            ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp;
        if (docked_ui)
        {
            StallTimer t{"ui:dock-workspace"};
            draw_dock_workspace(s, device, height);
        }
        else if (ImGui::BeginTable("map-workspace", 3, flags, {0, height}))
        {
            ImGui::TableSetupColumn("Scene", ImGuiTableColumnFlags_WidthStretch, .24f);
            ImGui::TableSetupColumn("Perspective", ImGuiTableColumnFlags_WidthStretch, .54f);
            ImGui::TableSetupColumn("Materials", ImGuiTableColumnFlags_WidthStretch, .22f);
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            if (ImGui::BeginChild("map-left", {0, height}, false,
                                  ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
            {
                StallTimer t{"ui:left-column"};
                left_column(s);
            }
            ImGui::EndChild();
            ImGui::TableSetColumnIndex(1);
            if (ImGui::BeginChild("map-center", {0, height}, false,
                                  ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
            {
                viewport(s, device);
                StallTimer t{"ui:loading-screen"};
                draw_loading_screen(s, device);
            }
            ImGui::EndChild();
            ImGui::TableSetColumnIndex(2);
            if (ImGui::BeginChild("map-right", {0, height}, false,
                                  ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
            {
                StallTimer t{"ui:right-column"};
                right_column(s, device);
            }
            ImGui::EndChild();
            ImGui::EndTable();
        }
        command_palette_frame(s);
    }
    catch (const std::exception &e)
    {
        s.status = e.what();
        std::fprintf(stderr, "Map editor frame failure: %s\n", e.what());
        ImGui::TextWrapped("Map editor: %s", e.what());
    }
}
bool map_editor_select_build_object(map::ObjectId object, std::uint64_t source_revision)
{
    if (!state || !object || state->editor.revision() != source_revision || state->terrain_stroke ||
        state->live_paint_transaction || state->authoring_drag)
        return false;
    auto &s = *state;
    bool found = false;
    for (const auto &entity : s.editor.document().entities)
    {
        found |= entity.id == object;
        for (const auto &brush : entity.brushes)
            found |= brush.id == object;
    }
    for (const auto &terrain : s.editor.document().terrains)
        found |= terrain.id == object;
    if (!found)
        return false;
    s.editor.select(object);
    changed(s);
    rebuild_and_focus(s, true, object); // background build on large scenes; focus once installed
    s.status = "Selected the object from the build message (" + std::to_string(object) + ")";
    return true;
}
bool map_editor_apply_document(map::Document document, std::string &error)
{
    if (!state)
        state = std::make_unique<State>();
    if (!state->editor.apply_document(std::move(document), error))
        return false;
    state->drag = {};
    state->drag_axis = -1;
    state->rebuild = true;
    state->status = "Terrain scene updated. Undo brings the previous map back.";
    return true;
}
bool map_editor_replace_document(map::Document document, std::string &error)
{
    if (!state)
        state = std::make_unique<State>();
    cancel_build_job(*state); // abort, never wait for, the previous map's build; its result is stale by generation
    remember_open_view();
    if (!state->editor.load_document(std::move(document), error))
        return false;
    state->view_pending = false;
    const auto &doc = state->editor.document();
    state->world_cache_pending = WorldCache::available() && import_vertex_tint(doc);
    state->editor.mark_unsaved();
    state->path.clear();
    state->import_source.clear();
    state->apex_s3_import = false;
    state->unsaved_import = true;
    state->rebuild = true;
    state->status = "Scene imported. Save it as .rmap to keep everything.";
    return true;
}
bool map_editor_load_path(const std::filesystem::path &path, std::string &error)
{
    rsr::load_trace("editor: load_path start");
    if (state)
        ++state->open_requests; // supersedes a VPK extraction still running for an earlier request
    if (map::is_map_vpk_path(path))
    {
        map::RetailMapVpk vpk;
        if (!map::resolve_retail_map_vpk(path, vpk, error))
            return false;
        auto cached = map::retail_map_vpk_cached_bsp(vpk);
        std::error_code ec;
        if (std::filesystem::is_regular_file(cached, ec))
            return map_editor_load_path(cached, error);
        if (state && ImGui::GetCurrentContext())
        {
            state->pending_vpk = vpk.dir_vpk;
            state->status = "Unpacking " + vpk.map + "...";
            arm_loading_screen(*state, vpk.map, vpk.dir_vpk);
            return true;
        }
        std::filesystem::path bsp;
        return map::extract_retail_map_vpk(vpk, bsp, error) && map_editor_load_path(bsp, error);
    }
    map::Document document;
    map::BspImportReport imported;
    const bool bsp = has_rbsp_header(path);
    if (bsp)
    {
        if (!map::load_titanfall2_bsp(path, document, imported, error))
            return false;
    }
    else
    {
        std::error_code ec;
        auto bytes = std::filesystem::file_size(path, ec);
        if (ec || bytes > map_project_max_bytes || bytes > std::uintmax_t(std::numeric_limits<std::streamsize>::max()))
        {
            error = ec ? "The map file cannot be read: " + ec.message() : std::string("The map file is larger than ReBuild can open");
            return false;
        }
        // One sized bulk read (not a per-character stream iterator copy): project files reach hundreds of MB.
        std::ifstream f(path, std::ios::binary);
        std::string text(std::size_t(bytes), '\0');
        if (!f || !f.read(text.data(), std::streamsize(text.size())))
        {
            error = "The map file cannot be read. Another program may be using it";
            return false;
        }
        if (!(_wcsicmp(path.extension().c_str(), L".rmap") == 0 ? map::parse_project(text, document, error)
                                                                : map::parse(text, document, error)))
            return false;
    }
    const bool recovered = is_recovered_import(document);
    Vec3 eye{}, angles{};
    bool camera = false;
    if (recovered)
    {
        auto &world = document.entities.front();
        std::istringstream pos(world.property("editor_drMapPos1")), rot(world.property("editor_drMapAngle1"));
        pos.imbue(std::locale::classic());
        rot.imbue(std::locale::classic());
        camera = bool(pos >> eye.x >> eye.y >> eye.z) && bool(rot >> angles.x >> angles.y >> angles.z);
        for (double n : {eye.x, eye.y, eye.z, angles.x, angles.y})
            camera &= std::isfinite(n);
    }
    rsr::load_trace("editor: bsp parsed");
    if (!map_editor_replace_document(std::move(document), error))
        return false;
    rsr::load_trace("editor: replace_document done");
    auto &s = *state;
    // An Apex Season 3 map of any header version its loader accepts.
    const bool apex_import = bsp && map::bsp::engine_version_accepted(imported.version);
    if (bsp)
    {
        s.import_source = path;
        s.apex_s3_import = apex_import;
    }
    if (camera)
    {
        s.camera.eye = eye;
        s.camera.yaw = angles.y * .017453292519943295;
        s.camera.pitch = std::clamp(-angles.x * .017453292519943295, -1.55, 1.55);
    }
    if (apex_import)
        apex_import_setup(s, camera);
    if (const char *rd = rsr::env_setting("RSR_RENDER_DISTANCE"); rd && std::atof(rd) > 0)
        s.effects.render_distance = float(std::atof(rd));
    rsr::load_trace("editor: render_distance " + std::to_string(int(s.effects.render_distance)));
    map::remember_map_recent_project(path);
    if (apex_import)
    {
        std::string sidecar_error;
        if (!map::ensure_apex_map_asset_sidecar(path, sidecar_error))
            s.status = sidecar_error;
    }
    rsr::load_trace("editor: sidecar done");
    try
    {
        map::map_assets_open_document(path);
    }
    catch (const std::exception &e)
    {
        s.status = std::string("The map is open, but its models and materials could not be loaded: ") + e.what();
    }
    if (!bsp)
    {
        s.path = path;
        s.unsaved_import = false;
        s.editor.mark_saved();
    }
    else
    {
        s.status =
            "Recovered " + std::to_string(imported.triangles) + " world triangles as shapes you can edit" +
            (apex_import
                 ? ", " + std::to_string(imported.entities) +
                       " entities and static props of the Apex Season 3 map. A build makes collision and lighting new. "
                       "Save it as .rmap."
                 : std::string(
                       " of the map. Static props, collision and lighting are not read from this kind of map. "
                       "Save it as .rmap."));
    }
    restore_saved_view(s, path);
    return true;
}
bool map_editor_select_objects(const std::vector<map::ObjectId> &ids, std::string &error)
{
    error.clear();
    if (!state)
        state = std::make_unique<State>();
    auto &s = *state;
    bool first = true;
    for (auto id : ids)
    {
        s.editor.select(id, !first);
        first = false;
    }
    selection_changed(s);
    s.rebuild = true;
    return true;
}
// Headless benchmark hook (map_editor_preview.cpp): turns the camera so per-frame culling work is measured.
void map_editor_bench_turn(double radians)
{
    if (state)
        state->camera.yaw += radians;
}
// Fly-through hook: moves the eye along the horizontal view heading (pitch kept) so new map regions stream in during
// the bench.
void map_editor_bench_fly(double units)
{
    if (!state)
        return;
    auto &c = state->camera;
    const Vec3 f = c.forward();
    const double l = std::sqrt(f.x * f.x + f.y * f.y);
    if (l > 1e-6)
        c.eye = c.eye + Vec3{f.x / l * units, f.y / l * units, 0};
}
/* Present-mode benchmark flight: puts the viewport in its interactive fly state for the next frame (marker and
 * terrain-LOD rebuilds suppressed, custom camera converted to yaw/pitch) exactly as holding the fly key does; the
 * viewport clears it again when the key is up. */
void map_editor_bench_flying()
{
    if (!state)
        return;
    auto &s = *state;
    s.flying = true;
    if (s.camera.custom)
    {
        auto f = s.camera.forward();
        s.camera.yaw = std::atan2(f.y, f.x);
        s.camera.pitch = std::asin(std::clamp(f.z, -1., 1.));
        s.camera.custom = false;
    }
}
namespace map_editor_detail
{

ObjectId g_bench_target{};
bool g_bench_target_set = false;
} // namespace map_editor_detail

void map_editor_bench_event_prepare(const char *kind)
{
    g_bench_target_set = false;
    if (!state || !kind)
        return;
    auto &s = *state;
    const auto &g = s.geometry();
    const Vec3 eye = s.camera.eye;
    double best = 1e300;
    ObjectId id{};
    for (const auto &prop : g.props)
    {
        if (!prop.id)
            continue; // a spliced-out slot (tombstone) names no object
        const double dx = prop.sphere[0] - eye.x, dy = prop.sphere[1] - eye.y, dz = prop.sphere[2] - eye.z,
                     d = dx * dx + dy * dy + dz * dz;
        if (d < best)
        {
            best = d;
            id = prop.id;
        }
    }
    g_bench_target = id;
    g_bench_target_set = true;
}
// RSR_PREVIEW_BENCH_EVENT=edits: one editor operation per event, in a fixed cycle, each timed on the UI thread
// ("bench: op <name> <ms>"); the frame after shows the viewport cost. Targets are taken from the map (the prop nearest
// the view, the first brush entity), never named.
void bench_edit_script(State &s)
{
    static unsigned step = 0;
    const unsigned op = step++ % 18;
    const auto start = std::chrono::steady_clock::now();
    const char *name = "none";
    double edit_ms = -1;
    auto commit = [&](const char *what) {
        name = what;
        edit_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        changed(s);
    };
    // A brush entity, else a single brush of any entity (an imported map may hold every brush in the world entity).
    auto pick_brush_entity = [&] {
        ObjectId brush{};
        for (const auto &e : s.editor.document().entities)
            if (!e.brushes.empty())
            {
                if (e.property("classname") != "worldspawn")
                    return e.id;
                if (!brush)
                    brush = e.brushes.front().id;
            }
        return brush;
    };
    auto select_target = [&] {
        if (g_bench_target_set && g_bench_target)
            s.editor.select(g_bench_target);
        selection_changed(s);
    };
    switch (op)
    {
    case 0:
        select_target();
        name = "select-prop";
        break;
    case 1:
        prepare_move_snap(s);
        name = "drag-begin-prop";
        break;
    case 2:
        redo_box::move(s, {64, 0, 0});
        s.move_selection.clear();
        s.move_collider.clear();
        commit("move-commit-prop");
        break;
    case 3:
        s.editor.undo();
        commit("undo");
        break;
    case 4:
        s.editor.redo();
        commit("redo");
        break;
    case 5:
    case 6:
    {
        select_target(); // undo/redo leave the selection to the editor: act on the target like a user would
        GeometryTransformOptions o;
        if (const auto *e = find_entity(s, g_bench_target))
            o.pivot = e->origin();
        if (op == 5)
            o.rotation_degrees = {0, 0, 15};
        else
            o.scale = {1.25, 1.25, 1.25};
        GeometryTransformStats stats;
        std::string error;
        const auto before = s.editor.revision();
        if (redo_box::transform(s, o, stats, error) && s.editor.revision() != before)
            commit(op == 5 ? "rotate" : "scale");
        else
        {
            name = op == 5 ? "rotate-failed" : "scale-failed";
            rsr::load_trace(std::string("bench: ") + name + ": " + (error.empty() ? "no change" : error));
        }
        break;
    }
    case 7:
        s.editor.set_entity_property(g_bench_target, "_rut_bench", std::to_string(step));
        commit("property-nontransform");
        break;
    case 8:
    case 9:
    case 10:
    case 11:
        s.editor.set_entity_property(g_bench_target, "_rut_bench", std::to_string(step));
        commit("property-during-build");
        break;
    case 12:
        select_target();
        s.editor.erase_selection();
        commit("delete");
        break;
    case 13:
        s.editor.undo();
        commit("undo-delete");
        break;
    case 14:
        if (const auto id = pick_brush_entity())
        {
            s.editor.select(id);
            selection_changed(s);
            prepare_move_snap(s);
        }
        name = "drag-begin-brush";
        break;
    case 15:
    {
        const auto before = s.editor.revision();
        const bool moved = redo_box::move(s, {0, 0, 32}) && s.editor.revision() != before;
        s.move_selection.clear();
        s.move_collider.clear();
        if (moved)
            commit("move-commit-brush");
        else
        {
            name = "move-commit-brush-failed";
            rsr::load_trace("bench: move-commit-brush-failed: selection " +
                            std::to_string(s.editor.selection().size()) + " first " +
                            std::to_string(s.editor.selection().empty() ? 0 : s.editor.selection().front()));
        }
        break;
    }
    case 16:
        // Place: a copy of the bench target as a new entity, through the same insert step the placement tool uses.
        if (const auto *e = find_entity(s, g_bench_target))
        {
            auto copy = *e;
            const auto o = e->origin() + Vec3{128, 0, 0};
            copy.set_property("origin", std::to_string(o.x) + " " + std::to_string(o.y) + " " + std::to_string(o.z));
            std::vector<ObjectId> ids;
            std::string error;
            if (s.editor.insert_entities({}, {std::move(copy)}, ids, error))
                commit("place");
            else
            {
                name = "place-failed";
                rsr::load_trace("bench: place-failed: " + error);
            }
        }
        else
        {
            name = "place-no-target";
            rsr::load_trace("bench: place-no-target: target " + std::to_string(g_bench_target) + " set " +
                            std::to_string(int(g_bench_target_set)));
        }
        break;
    default:
        s.editor.undo();
        commit("undo-place");
        break;
    }
    rsr::load_trace(std::string("bench: op ") + name + " " +
                    std::to_string(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                                       .count()) +
                    " ms" + (edit_ms >= 0 ? " (edit " + std::to_string(edit_ms) + " ms)" : std::string()) +
                    (s.build_job ? " (build running)" : ""));
}
// RSR_PREVIEW_BENCH_DRAG=move|rotate|place (suffix _stale: delete a prop, let the move universe catch up, undo, then
// drag, so the drag starts on a universe the journal cannot reach). Called before every bench frame; drives the real
// editor input path with injected ImGui events (G / R key or an armed placement of the prop nearest the view, then a
// circular cursor path, then a left click that commits). Each interval between two calls is one full frame (the
// bench waits for the GPU), attributed to the phase injected before it. Prints one "bench-drag:" summary line.
namespace map_editor_detail
{
void end_placement(State &s); // map_editor_placement.inl
}
bool map_editor_capture_viewport(float rect[4]); // below
bool map_editor_bench_drag(const char *kinds)
{
    if (!state || !kinds)
        return false;
    // A comma-separated list runs one after another in the same session (the map loads once).
    static std::vector<std::string> list = [&] {
        std::vector<std::string> out;
        std::stringstream in(kinds);
        for (std::string k; std::getline(in, k, ',');)
            if (!k.empty())
                out.push_back(k);
        return out;
    }();
    static std::size_t current = 0;
    if (current >= list.size())
        return false;
    const char *kind = list[current].c_str();
    auto &s = *state;
    enum Phase
    {
        Setup,
        Deleted,
        Undone,
        Begin,
        Release,
        Drag,
        Confirm,
        Commit,
        After,
        Done
    };
    static Phase phase = Setup, last = Setup;
    static std::vector<double> times[Done + 1];
    static std::chrono::steady_clock::time_point previous{};
    static unsigned drag_frames = 0, waited = 0, drag_total = [] {
        const char *v = rsr::env_setting("RSR_PREVIEW_BENCH_DRAG_FRAMES");
        return v && std::atoi(v) > 0 ? unsigned(std::atoi(v)) : 240u;
    }();
    static ObjectId target{};
    const auto now = std::chrono::steady_clock::now();
    if (previous != std::chrono::steady_clock::time_point{})
        times[last].push_back(std::chrono::duration<double, std::milli>(now - previous).count());
    previous = now;
    const std::string_view k(kind);
    const bool rotate = k.starts_with("rotate"), place = k.starts_with("place"), stale = k.ends_with("_stale");
    auto &io = ImGui::GetIO();
    float rect[4]{};
    const bool have_view = map_editor_capture_viewport(rect);
    const ImVec2 centre{rect[0] + rect[2] * .5f, rect[1] + rect[3] * .5f};
    // Props sorted by distance to the eye: the nearest is dragged, the next one is deleted and restored (_stale).
    auto nearest = [&](std::size_t rank) {
        std::vector<std::pair<double, ObjectId>> all;
        const Vec3 eye = s.camera.eye;
        for (const auto &prop : s.geometry().props)
        {
            if (!prop.id)
                continue; // tombstoned slot
            const double dx = prop.sphere[0] - eye.x, dy = prop.sphere[1] - eye.y, dz = prop.sphere[2] - eye.z;
            all.push_back({dx * dx + dy * dy + dz * dz, prop.id});
        }
        if (rank >= all.size())
            return ObjectId{};
        std::nth_element(all.begin(), all.begin() + std::ptrdiff_t(rank), all.end());
        return all[rank].second;
    };
    auto start = [&] {
        last = Begin; // the next frame processes the begin (key press, or the armed placement's first frame)
        s.editor.select(target);
        selection_changed(s);
        io.AddMousePosEvent(centre.x, centre.y);
        if (place)
        {
            if (const auto *e = find_entity(s, target))
                arm_entity_placement(s, *e);
            phase = Drag;
        }
        else
        {
            io.AddKeyEvent(rotate ? ImGuiKey_R : ImGuiKey_G, true);
            phase = Begin;
        }
    };
    last = phase;
    switch (phase)
    {
    case Setup:
        // Settle: no scene build running and the move universe caught up (or 2000 frames), as before a user's drag.
        if (static unsigned polls = 0; ++polls % 5000 == 0)
            rsr::load_trace("bench-drag: setup waits view " + std::to_string(int(have_view)) + " props " +
                            std::to_string(s.geometry().props.size()) + " build " +
                            std::to_string(int(bool(s.build_job))) + " job " +
                            std::to_string(int(s.move_universe_job.valid())) + " current " +
                            std::to_string(int(s.move_collider.current(s.editor, move_sources_key(s)))));
        if (!have_view || s.geometry().props.empty() || s.build_job)
            break;
        if (s.move_universe_job.valid()) // setup, not measured as drag: let the worker finish (big maps take seconds)
            s.move_universe_job.wait();
        if (!s.move_collider.current(s.editor, move_sources_key(s)) && ++waited < 2000)
            break;
        waited = 0;
        target = nearest(0);
        if (stale)
        {
            if (const auto other = nearest(1))
            {
                s.editor.select(other);
                selection_changed(s);
                s.editor.erase_selection();
                changed(s);
            }
            phase = Deleted;
        }
        else
            start();
        break;
    case Deleted: // wait until the move universe reached the deleted state, so the undo is not journal-reachable
        if (s.move_universe_job.valid())
            s.move_universe_job.wait();
        if (s.move_collider.current(s.editor, move_sources_key(s)) || ++waited > 2000)
        {
            s.editor.undo();
            changed(s);
            phase = Undone;
        }
        break;
    case Undone:
        start();
        break;
    case Begin:
        io.AddKeyEvent(rotate ? ImGuiKey_R : ImGuiKey_G, false);
        phase = Drag;
        break;
    case Release:
        break;
    case Drag:
    {
        // Each event gets its own frame, so a frame's time is charged to the event it processed.
        if (drag_frames >= drag_total)
        {
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
            last = Confirm;
            phase = Commit;
            break;
        }
        const float r = std::min(rect[2], rect[3]) * .2f;
        const float a = float(drag_frames++) * 6.2831853f * 2 / float(drag_total);
        io.AddMousePosEvent(centre.x + r * std::cos(a) - r, centre.y + r * std::sin(a));
        break;
    }
    case Confirm:
        phase = Commit;
        break;
    case Commit:
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
        phase = After;
        break;
    case After:
    {
        phase = Done;
        auto sorted = times[Drag];
        std::sort(sorted.begin(), sorted.end());
        auto pick = [&](double q) { return sorted.empty() ? 0. : sorted[std::min(sorted.size() - 1, std::size_t(q * double(sorted.size())))]; };
        auto first = [&](Phase p) { return times[p].empty() ? -1. : times[p].front(); };
        char line[512];
        std::snprintf(line, sizeof line,
                      "bench-drag: %s props %zu | begin %.2f ms | drag %zu frames p50 %.2f p95 %.2f max %.2f ms | "
                      "commit %.2f ms | after %.2f ms | modal %d placing %d",
                      kind, s.geometry().props.size(), first(Begin) >= 0 ? first(Begin) : first(Undone), sorted.size(),
                      pick(.5), pick(.95), sorted.empty() ? 0. : sorted.back(), first(Confirm), first(Commit),
                      int(s.edit_ops.modal != ModalOp::None), int(placing(s)));
        rsr::load_trace(line);
        std::fprintf(stderr, "%s\n", line);
        if (placing(s))
            end_placement(s);
        // Next kind: fresh phase state; a short settle so the commit's rebuild is not charged to the next start.
        ++current;
        for (auto &t : times)
            t.clear();
        drag_frames = waited = 0;
        phase = Setup;
        last = Done;
        break;
    }
    case Done:
        break;
    }
    return true;
}
void map_editor_bench_event(const char *kind)
{
    if (!state || !kind)
        return;
    auto &s = *state;
    struct EventTimer
    {
        std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
        ~EventTimer()
        {
            rsr::load_trace(
                "bench: event call " +
                std::to_string(
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count()) +
                " ms");
        }
    } event_timer;
    if (std::string_view(kind) == "undo" || std::string_view(kind) == "undo_back")
    { // edit (move the prop nearest the view centre up 256), undo, then redo ("undo") or undo ("undo_back": [edit, -,
      // undo], original state at the end)
        static unsigned step = 0;
        const unsigned call = step++ % 3;
        const bool back = std::string_view(kind) == "undo_back";
        /* retained history left by the previous steps (document Steps + whole-geometry snapshots/deltas) */ rsr::
            load_trace("bench: history doc " + std::to_string(s.editor.history_bytes()) + " B geometry " +
                       std::to_string(s.geometry_history.stats().bytes + s.geometry_delta_bytes) + " B" +
                       (s.build_job ? " (build running)" : ""));
        if (call == 0)
        {
            const auto &g = s.geometry();
            const auto &entities = s.editor.document().entities;
            const Vec3 eye = s.camera.eye;
            double best = 1e300;
            ObjectId id{};
            if (g_bench_target_set)
                id = g_bench_target;
            else
                for (const auto &prop : g.props)
                {
                    const double dx = prop.sphere[0] - eye.x, dy = prop.sphere[1] - eye.y, dz = prop.sphere[2] - eye.z,
                                 d = dx * dx + dy * dy + dz * dz;
                    if (d < best)
                    {
                        best = d;
                        id = prop.id;
                    }
                }
            for (const auto &e : entities)
                if (e.id == id)
                {
                    PropTransform t;
                    if (!parse_prop_transform(e, t))
                    {
                        char text[96];
                        std::snprintf(text, sizeof text, "%.17g %.17g %.17g", t.origin.x, t.origin.y, t.origin.z + 256);
                        s.editor.set_entity_property(id, "origin", text);
                    }
                    break;
                }
        }
        else if (call == 1)
        {
            if (!back)
                s.editor.undo();
        }
        else
        {
            if (back)
                s.editor.undo();
            else
                s.editor.redo();
        }
        rsr::load_trace("bench: undo step " + std::to_string(call) + " revision " +
                        std::to_string(s.editor.revision()));
        changed(s);
    }
    else if (std::string_view(kind) == "edits")
        bench_edit_script(s);
    else if (std::string_view(kind) == "rebuild")
    {
        static unsigned serial = 0;
        for (const auto &e : s.editor.document().entities)
            if (!entity_value(e, "model").empty())
            {
                s.editor.set_entity_property(e.id, "_rut_bench", std::to_string(++serial));
                break;
            }
        changed(s);
    }
    else if (std::string_view(kind) == "select")
    {
        const auto &entities = s.editor.document().entities;
        if (!s.editor.selection().empty())
            s.editor.clear_selection();
        else if (!s.geometry().props.empty())
            s.editor.select(s.geometry().props[s.geometry().props.size() / 2].id);
        else
            for (const auto &e : entities)
                if (!entity_value(e, "model").empty())
                {
                    s.editor.select(e.id);
                    break;
                }
        selection_changed(s);
    }
}
// Streamed prop appends are budgeted per frame (asset_append_more) and asset arrivals not yet appended
// (asset_preview_revision behind) or a pending marker rebuild also mean the scene is incomplete.
bool map_editor_loading_screen_active()
{
    return loading_screen.armed;
}
bool ui_create_trace_after_load()
{
    return ui_create_trace_seen_load && !loading_screen.armed;
}
} // namespace rsr

namespace ui_create_trace
{

bool after_load()
{
    return rsr::ui_create_trace_after_load();
}
} // namespace ui_create_trace

namespace rsr
{

bool map_editor_busy()
{
    return state && (state->auto_sky_job.valid() || state->vpk_job.valid() || !state->pending_vpk.empty() || (state->canvas && state->canvas->native_pending()) ||
                     (state->sky_canvas && state->sky_canvas->shaders_pending()) ||
                     (state->sky_canvas && state->sky_canvas->props_pending()) || state->build_job || state->rebuild ||
                     state->asset_append_more || state->asset_marker_rebuild ||
                     state->asset_preview_revision != map_assets_geometry_revision());
}
bool map_editor_set_camera(map::Vec3 eye, map::Vec3 target, std::string &error)
{
    error.clear();
    for (double n : {eye.x, eye.y, eye.z, target.x, target.y, target.z})
        if (!std::isfinite(n))
        {
            error = "Camera coordinates are not finite";
            return false;
        }
    auto direction = target - eye;
    if (length(direction) < 1e-6)
    {
        error = "Camera target coincides with eye";
        return false;
    }
    if (!state)
        state = std::make_unique<State>();
    auto &s = *state;
    s.camera.eye = eye;
    s.camera.yaw = std::atan2(direction.y, direction.x);
    s.camera.pitch = std::atan2(direction.z, std::hypot(direction.x, direction.y));
    s.rebuild = true;
    return true;
}
// Headless map capture hooks (map_editor_preview.cpp run_map_capture). Framing runs once the scene has settled, so
// built bounds exist. Query: an object id (entity or brush), else every entity whose classname or targetname matches
// (case-insensitive); empty = whole map.
bool map_editor_capture_frame(std::string_view query, unsigned &framed, double bounds[6], std::string &error)
{
    error.clear();
    framed = 0;
    if (!state)
    {
        error = "No map is loaded";
        return false;
    }
    auto &s = *state;
    s.camera.custom = false;
    if (query.empty())
    {
        Vec3 low{}, high{};
        if (!scene_bounds(s, low, high))
        {
            error = "The map has no geometry to frame";
            return false;
        }
        frame_bounds(s, low, high);
        s.marker_eye = s.camera.eye;
        framed = 1;
        const double b[6]{low.x, low.y, low.z, high.x, high.y, high.z};
        std::copy(b, b + 6, bounds);
        return true;
    }
    const auto same = [](std::string_view a, std::string_view b) {
        return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
                   return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
               });
    };
    ObjectId number{};
    const bool numeric = query.find_first_not_of("0123456789") == std::string_view::npos &&
                         std::from_chars(query.data(), query.data() + query.size(), number).ec == std::errc{};
    std::unordered_set<ObjectId> ids;
    std::vector<ObjectId> picked;
    bool any = false;
    Vec3 low{}, high{};
    const auto add = [&](Vec3 p) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))
            return;
        if (!any)
        {
            low = high = p;
            any = true;
        }
        else
        {
            low = {std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
            high = {std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
        }
    };
    for (const auto &e : s.editor.document().entities)
    {
        const bool entity =
            numeric ? e.id == number : same(e.property("classname"), query) || same(e.property("targetname"), query);
        if (entity)
        {
            picked.push_back(e.id);
            ids.insert(e.id);
            for (const auto &b : e.brushes)
                ids.insert(b.id);
            if (e.brushes.empty())
                add(e.origin());
        }
        else if (numeric)
            for (const auto &b : e.brushes)
                if (b.id == number)
                {
                    picked.push_back(b.id);
                    ids.insert(b.id);
                }
    }
    if (picked.empty())
    {
        error = "No entity or object matches " + std::string(query);
        return false;
    }
    for (const auto &b : s.geometry().object_bounds)
        if (ids.count(b.id))
        {
            add(b.minimum);
            add(b.maximum);
        }
    if (!any)
    {
        error = "Objects matching " + std::string(query) + " have no position to frame";
        return false;
    }
    bool first = true;
    for (auto id : picked)
    {
        s.editor.select(id, !first);
        first = false;
    }
    selection_changed(s);
    frame_bounds(s, low, high);
    s.marker_eye = s.camera.eye;
    framed = unsigned(picked.size());
    const double b[6]{low.x, low.y, low.z, high.x, high.y, high.z};
    std::copy(b, b + 6, bounds);
    return true;
}
// Same four shading modes as the viewport toolbar (Wire, Solid, Textured, Lit native).
bool map_editor_capture_shading(std::string_view mode, std::string &error)
{
    error.clear();
    if (!state)
        state = std::make_unique<State>();
    auto &s = *state;
    constexpr std::string_view modes[] = {"wire", "solid", "textured", "lit"};
    for (int i = 0; i < 4; ++i)
        if (mode == modes[i])
        {
            s.wire = i == 0;
            s.effects.lighting_only = i == 1;
            s.effects.native_shaders = i == 3;
            s.effects.albedo_only = false;
            changed(s);
            return true;
        }
    error = "Unknown shading mode " + std::string(mode) + " (wire, solid, textured, lit)";
    return false;
}
// Same visibility controls as the editor's Hide triggers toggle and Hide classnames field.
void map_editor_capture_visibility(std::string_view prefixes, bool hide_triggers)
{
    if (!state)
        state = std::make_unique<State>();
    auto &s = *state;
    s.hidden_prefixes = std::string(prefixes);
    s.hide_triggers = hide_triggers;
    changed(s);
}
bool map_editor_capture_viewport(float rect[4])
{
    if (!state || state->viewport_size.x < 1 || state->viewport_size.y < 1)
        return false;
    rect[0] = state->viewport_origin.x;
    rect[1] = state->viewport_origin.y;
    rect[2] = state->viewport_size.x;
    rect[3] = state->viewport_size.y;
    return true;
}
void map_editor_capture_camera(double out[5])
{
    if (!state)
        return;
    const auto &c = state->camera;
    const auto f = c.forward();
    out[0] = c.eye.x;
    out[1] = c.eye.y;
    out[2] = c.eye.z;
    out[3] = -std::asin(std::clamp(f.z, -1., 1.)) * 57.29577951308232;
    out[4] = std::atan2(f.y, f.x) * 57.29577951308232;
}
std::string map_editor_capture_status()
{
    return state ? state->status : std::string{};
}
// Centre-of-view readout through the editor's own pick path: object kind and id, material, and how the viewport
// resolved it.
std::string map_editor_capture_probe()
{
    if (!state)
        return {};
    auto &s = *state;
    const auto forward = s.camera.forward();
    const auto hit = pick_surface(s.geometry(), s.camera.eye, forward, forward, nullptr, s.hide_triggers);
    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer> w(buffer);
    w.StartObject();
    w.Key("id");
    w.Uint64(hit.id);
    if (hit.id)
    {
        w.Key("distance");
        w.Double(length(hit.position - s.camera.eye));
        w.Key("position");
        w.StartArray();
        w.Double(hit.position.x);
        w.Double(hit.position.y);
        w.Double(hit.position.z);
        w.EndArray();
        w.Key("normal_facing_camera");
        w.Bool(dot(hit.normal, forward) < 0);
    }
    std::string material, kind = "none";
    const auto &document = s.editor.document();
    for (const auto &t : document.terrains)
        if (hit.id && t.id == hit.id)
        {
            kind = t.kind == TerrainMeshKind::Surface ? "terrain_surface" : "terrain_other";
            if (hit.mesh_face() && hit.face_index < t.triangles.size())
                material = terrain_triangle_material(t, t.triangles[hit.face_index]);
            if (t.material_layers.size() > 1)
            {
                w.Key("material_layers");
                w.StartArray();
                for (const auto &layer : t.material_layers)
                    w.String(layer.c_str());
                w.EndArray();
            }
            w.Key("mesh_triangles");
            w.Uint64(t.triangles.size());
            break;
        }
    if (kind == "none" && hit.id)
        for (const auto &e : document.entities)
        {
            for (const auto &b : e.brushes)
                if (b.id == hit.id)
                {
                    kind = "brush";
                    w.Key("classname");
                    w.String(e.property("classname").c_str());
                    if (hit.brush_face() && hit.face_index < b.faces.size())
                        material = b.faces[hit.face_index].material;
                    break;
                }
            if (kind == "none" && e.id == hit.id)
            {
                kind = "entity";
                w.Key("classname");
                w.String(e.property("classname").c_str());
                w.Key("model");
                w.String(e.property("model").c_str());
            }
            if (kind != "none")
                break;
        }
    if (hit.id)
        for (const auto &p : s.geometry().props)
            if (p.id == hit.id)
            {
                kind = "prop";
                if (p.model < s.geometry().prop_model_names.size())
                {
                    w.Key("prop_model");
                    w.String(s.geometry().prop_model_names[p.model].c_str());
                }
                break;
            }
    w.Key("kind");
    w.String(kind.c_str());
    w.Key("material");
    w.String(material.c_str());
    if (!material.empty() && s.canvas)
        s.canvas->material_readout(w, material);
    w.EndObject();
    return buffer.GetString();
}
bool map_editor_load_text(std::string_view text, std::string &error)
{
    map::Document document;
    if (!map::parse(text, document, error))
        return false;
    return map_editor_replace_document(std::move(document), error);
}
const map::Editor &map_editor_session()
{
    if (!state)
        state = std::make_unique<State>();
    return state->editor;
}
bool map_editor_select_inspector(std::string_view name)
{
    if (name == "ziplines" || name == "skybox" || name == "npc" || name == "audio")
    {
        if (!state)
            state = std::make_unique<State>();
        activate_authoring(*state, AuthoringMode::None);
        state->authoring_page = name == "ziplines" ? 1 : name == "skybox" ? 2 : name == "audio" ? 4 : 3;
        focus_prop_tab(*state, PropTab::Authoring);
        return true;
    }
    if (name == "particles")
    {
        if (!state)
            state = std::make_unique<State>();
        activate_authoring(*state, AuthoringMode::Particles);
        focus_prop_tab(*state, PropTab::Authoring);
        return true;
    }
    const std::string_view names[] = {"materials", "surface", "authoring", "build",   "view",
                                      "navmesh",   "models",  "assets",    "triggers"};
    for (int i = 0; i < 9; ++i)
        if (name == names[i])
        {
            if (!state)
                state = std::make_unique<State>();
            focus_prop_tab(*state, prop_tab_from_legacy(i));
            return true;
        }
    return false;
}
void map_editor_enable_demo_effects()
{
    if (!state)
        state = std::make_unique<State>();
    state->demo_capture = true;
    state->effects.reflection_strength = .8f;
    state->effects.bloom = true;
    state->effects.bloom_strength = .12f;
}
// Extra static frames a headless render needs so temporal AA converges (exact 32-sample running average); 0 when off.
unsigned map_editor_temporal_settle_frames();
// Quiet frames after which the view counts as settled: late arrivals have shown up and temporal AA has converged.
unsigned map_editor_settle_frames() { return 9 + map_editor_temporal_settle_frames(); }
unsigned map_editor_temporal_settle_frames()
{
    const auto &effects = state ? state->effects : remembered_view_effects;
    const char *env = rsr::env_setting("RSR_TAA");
    return effects.temporal_aa && !(env && env[0] == '0') ? 40u : 0u;
}
namespace map_editor_detail
{

struct CaptureSample
{
    bool armed = false, clean = false, reported = false;
    std::string select, action; // action: RUT_CAPTURE_ACTION, run after the selection (redo_box::capture_action)
    int counted_frame = -1;
    unsigned quiet = 0;
};
CaptureSample capture_sample;
} // namespace map_editor_detail

bool map_editor_capture_sample()
{
    auto &c = capture_sample;
    c = {};
    std::vector<wchar_t> buffer(32768);
    auto n = rsr::env_setting_w(L"RUT_CAPTURE_OPEN", buffer.data(), DWORD(buffer.size()));
    if (n >= buffer.size())
    {
        buffer.resize(n);
        n = rsr::env_setting_w(L"RUT_CAPTURE_OPEN", buffer.data(), DWORD(buffer.size()));
    }
    if (!n || n >= buffer.size())
        return false;
    std::vector<std::filesystem::path> paths;
    std::wstring_view list(buffer.data(), n);
    while (!list.empty())
    {
        const auto cut = list.find(L';');
        auto item = list.substr(0, cut);
        while (!item.empty() && (item.front() <= L' ' || item.front() == L'"'))
            item.remove_prefix(1);
        while (!item.empty() && (item.back() <= L' ' || item.back() == L'"'))
            item.remove_suffix(1);
        if (!item.empty())
            paths.emplace_back(item);
        list = cut == std::wstring_view::npos ? std::wstring_view{} : list.substr(cut + 1);
    }
    if (paths.empty())
        return false;
    if (!state)
        state = std::make_unique<State>();
    auto &s = *state;
    if (paths.size() != 1)
    {
        s.status = "Drop 1 map at a time.";
        return false;
    }
    std::string error;
    map_editor_capture_shading("lit", error);
    s.pending_open_path = paths.front();
    request(s, 2);
    c.select = rsr::env_setting_text("RUT_CAPTURE_SELECT");
    c.action = rsr::env_setting_text("RUT_CAPTURE_ACTION");
    c.clean = contains_text(rsr::env_setting_text("RUT_CAPTURE_VIEW"), "clean");
    c.armed = true;
    return true;
}
// True while the captured map is still opening (VPK extraction, asset packages, catalog, models, materials, viewport
// build, prop appends, texture streaming, loading screen) and until temporal AA has converged on a quiet view; it
// then applies RUT_CAPTURE_SELECT and holds again until the selection's rebuild and focus have settled. Quiet frames
// are counted once per ImGui frame.
bool map_editor_capture_loading()
{
    auto &c = capture_sample;
    if (!c.armed || !state)
        return false;
    auto &s = *state;
    const bool pending = !s.pending_open_path.empty() || !s.pending_vpk.empty() || s.vpk_job.valid() || universal_map_packages_pending() ||
                         map_assets_pending() != 0 || map_editor_busy() || loading_screen.armed ||
                         background_loading(s).active || !::rsr::tex_stream::settled() ||
                         ::rsr::map::map_library_scanning() || ::rsr::map::map_material_thumbnails_pending();
    const int frame = ImGui::GetCurrentContext() ? ImGui::GetFrameCount() : c.counted_frame + 1;
    if (pending)
        c.quiet = 0;
    else if (frame != c.counted_frame)
        ++c.quiet;
    c.counted_frame = frame;
    if (c.quiet < map_editor_settle_frames())
        return true;
    if (!std::exchange(c.reported, true))
    {
        // The menu bar chip's sources, listed so a capture never shows a problem count nobody can read.
        const auto summary = map_assets_loading_summary();
        for (const auto &line : summary.errors)
            std::fprintf(stderr, "[ReBuild capture] asset problem: %s\n", line.c_str());
        if (!summary.catalog_error.empty())
            std::fprintf(stderr, "[ReBuild capture] asset catalog: %s\n", summary.catalog_error.c_str());
        if (!map_editor_host_load.error.empty())
            std::fprintf(stderr, "[ReBuild capture] package load: %s\n", map_editor_host_load.error.c_str());
    }
    if (std::exchange(c.clean, false))
    {
        if (!s.edit_ops.overlays_hidden)
            toggle_overlays(s);
        s.hide_point_markers = s.hide_triggers = true;
        changed(s);
        c.quiet = 0;
        return true;
    }
    if (c.select.empty())
    {
        if (c.action.empty())
            return false;
        // Runs, adjusts and checks the action, then settles again so the shot shows the adjust last operation box.
        std::string report;
        const bool ok = redo_box::capture_action(s, std::exchange(c.action, std::string{}), report);
        report += ok ? "PASS\n" : "";
        const auto where = rsr::env_setting_text("RUT_CAPTURE_ACTION_REPORT");
        if (!where.empty())
            std::ofstream(rsr::path_utf8(where), std::ios::binary) << report;
        std::fputs(report.c_str(), stderr);
        changed(s);
        c.quiet = 0;
        return true;
    }
    const auto query = std::exchange(c.select, std::string{});
    for (const auto &e : s.editor.document().entities)
    {
        const auto cls = e.property("classname");
        auto name = is_editor_brush_group(e) ? e.property("_editor_group_name") : cls;
        if (name.empty())
            name = is_editor_brush_group(e) ? "Brush group" : "Entity";
        if (contains_text(name + " #" + std::to_string(e.id), query) || contains_text(cls, query) ||
            contains_text(e.property("targetname"), query))
        {
            scene_select(s, e.id);
            c.quiet = 0;
            return true;
        }
    }
    s.status = "No entity matches " + query;
    return false;
}
void test_editor_water_authoring()
{
    auto need = [](bool value, const std::string &why) {
        if (!value)
            throw std::runtime_error(why);
    };
    State sample;
    sample.show_grid = false;
    need(!place_editor_water(sample) && !sample.editor.can_undo(),
         "Water UI invented an unspecified material or committed a failed placement");
    sample.water_material = "world/water/explicit-authored-test";
    need(place_editor_water(sample), sample.status.c_str());
    auto id = sample.editor.selection().at(0);
    auto brush_id = sample.editor.document().entities.back().brushes.at(0).id;
    build(sample);
    need(sample.geometry().triangles.size() == 2 && sample.geometry().solid.size() == 6 &&
             !sample.geometry().surface_ids.contains(id) && !sample.geometry().surface_ids.contains(brush_id) &&
             sample.geometry().faces.empty(),
         "Fluid preview entered solid face-paint/vegetation geometry");
    for (const auto &triangle : sample.geometry().triangles)
        need(triangle.id == id, "Fluid top picking does not address the parent entity");
    auto hit = pick_surface(sample.geometry(), {0, 0, 128}, {0, 0, -1}, {0, 0, -1});
    need(hit.id == id && !hit.brush_face(), "Fluid top was not selectable as an inspector entity");
    std::string text, error;
    need(serialize(sample.editor.document(), text, error), error);
    Document roundtrip;
    need(parse(text, roundtrip, error), error);
    WaterDocumentInput water;
    need(collect_water_volumes(roundtrip, water, error) && water.volumes.size() == 1 &&
             water.volumes[0].material == sample.water_material,
         "Serialized water lost fluid classification/material");
    for (const auto &entity : water.solid_document.entities)
        need(!rb_class_is_s3("fluid_volume", entity.property("classname")),
             "Serialized fluid remained in the solid compile document");
    need(!place_editor_water(sample), "Overlapping water UI placement unexpectedly succeeded");
    need(sample.editor.undo() && !sample.editor.can_undo() && sample.editor.redo(),
         "Water placement is not exactly one undo edit");
    {
        Document overlapped = sample.editor.document();
        ObjectId extra{};
        auto bigger = water.volumes[0].bounds;
        bigger.maximum.x += 64;
        bigger.maximum.z += 16;
        WaterDocumentInput filled;
        need(make_water_volume(overlapped, bigger, sample.water_material, extra, error) &&
                 collect_water_volumes(overlapped, filled, error) && filled.volumes.size() == 3,
             "Placing over existing water did not fill the remaining space");
    }
    sample.editor.select(id);
    need(sample.editor.translate_selection({32, 16, 8}), "Selected water entity could not be moved");
    need(collect_water_volumes(sample.editor.document(), water, error) && water.volumes[0].bounds.minimum.x == -96 &&
             water.volumes[0].bounds.maximum.z == 72,
         "Entity movement did not translate all fluid box faces");
    need(sample.editor.undo() && sample.editor.undo() && !sample.editor.can_undo(),
         "Water move and placement undo boundaries were lost");
}
// Per-object splice (apply_incremental_edit): brush, terrain and marker edits on a large generated map splice only
// the changed objects, and the result matches a full build of the edited document object for object.
void test_map_rebuild_splice()
{
    using clock = std::chrono::steady_clock;
    auto ms = [](clock::time_point from) {
        return std::chrono::duration<double, std::milli>(clock::now() - from).count();
    };
    Document doc;
    Entity world;
    world.id = doc.next_id++;
    world.set_property("classname", "worldspawn");
    const int side = 120; // 14400 world brushes
    for (int y = 0; y < side; ++y)
        for (int x = 0; x < side; ++x)
        {
            const double h = 16 + (x * 7 + y * 13) % 5 * 16;
            world.brushes.push_back(make_box(doc.next_id++, {x * 128., y * 128., 0}, {x * 128. + 96, y * 128. + 96, h},
                                             (x + y) % 3 ? "dev/dev_measuregeneric01" : "dev/dev_measurewall01"));
        }
    doc.entities.push_back(std::move(world));
    for (int i = 0; i < 400; ++i)
    {
        Entity marker;
        marker.id = doc.next_id++;
        marker.set_property("classname", "info_target");
        marker.set_property("origin", std::to_string(i * 37 % 15000) + " " + std::to_string(i * 53 % 15000) + " 256");
        doc.entities.push_back(std::move(marker));
    }
    // Relational overlay fixture: 2 AI nodes and the authored link between them, and a scene light.
    const auto node_entity = doc.entities.size();
    for (int i = 0; i < 2; ++i)
    {
        Entity node;
        node.id = doc.next_id++;
        node.set_property("classname", "info_node");
        node.set_property("nodeid", std::to_string(i + 1));
        node.set_property("origin", std::to_string(1000 + i * 700) + " 2000 128");
        doc.entities.push_back(std::move(node));
    }
    {
        Entity link;
        link.id = doc.next_id++;
        link.set_property("classname", std::string(rb_class_of_kind_s3("node_link")));
        link.set_property("startnode", "1");
        link.set_property("endnode", "2");
        link.set_property("origin", "1300 2000 128");
        doc.entities.push_back(std::move(link));
        Entity light;
        light.id = doc.next_id++;
        light.set_property("classname", std::string(rb_class_of_kind_s3("point_light")));
        light.set_property("origin", "3000 3000 300");
        light.set_property("_light", "255 200 160 400");
        doc.entities.push_back(std::move(light));
    }
    for (int i = 0; i < 16; ++i)
    {
        auto mesh = make_flat_terrain_grid(96, 96, 32);
        mesh.id = doc.next_id++;
        for (auto &v : mesh.vertices)
        {
            v.position.x += i % 4 * 3200 - 1600;
            v.position.y += i / 4 * 3200 - 1600;
            v.position.z = -64 + (int(v.position.x + v.position.y) % 97);
        }
        doc.terrains.push_back(std::move(mesh));
    }
    State s;
    std::string error;
    if (!s.editor.load_document(doc, error))
        throw std::runtime_error("Splice fixture did not load: " + error);
    auto start = clock::now();
    build(s);
    const double first_build = ms(start);
    if (!s.geometry_key || s.geometry().solid.empty())
        throw std::runtime_error("Splice fixture produced no geometry");
    double splice_ms[8]{};
    auto splice = [&](int step, const char *what) {
        s.rendered_revision = s.geometry_key->state_id; // the viewport drew the installed geometry
        s.rebuild = true;
        const auto t = clock::now();
        if (!apply_incremental_edit(s))
            throw std::runtime_error(std::string("Splice refused a ") + what + " edit");
        splice_ms[step] = ms(t);
        if (s.geometry_key->state_id != s.editor.revision())
            throw std::runtime_error(std::string("Splice did not catch up a ") + what + " edit");
        s.rebuild = false;
    };
    const auto &d = s.editor.document();
    const ObjectId brush = d.entities[0].brushes[side * side / 2 + side / 3].id;
    s.editor.select(brush);
    if (!s.editor.translate_selection({8, 24, 32}))
        throw std::runtime_error("Splice fixture brush did not move");
    splice(0, "brush");
    auto mesh = s.editor.document().terrains[5];
    for (auto &v : mesh.vertices)
        v.position.z += 40 + v.position.x * .01;
    if (!s.editor.replace_terrain(mesh, error))
        throw std::runtime_error("Splice fixture terrain did not change: " + error);
    splice(1, "terrain");
    // Relational overlay: moving a linked AI node reruns only the node-link overlay (no full build); undo and redo
    // go through the same journal splice.
    const ObjectId node = s.editor.document().entities[node_entity + 1].id;
    if (!s.editor.set_entity_property(node, "origin", "1900 2600 160"))
        throw std::runtime_error("Splice fixture node did not move");
    splice(3, "linked AI node");
    if (!s.editor.undo())
        throw std::runtime_error("Splice fixture node edit did not undo");
    splice(4, "undo");
    if (!s.editor.redo())
        throw std::runtime_error("Splice fixture node edit did not redo");
    splice(5, "redo");
    // An invalid light definition: the count follows the splice.
    const ObjectId light = s.editor.document().entities[node_entity + 3].id;
    if (!s.editor.set_entity_property(light, "_light", "invalid"))
        throw std::runtime_error("Splice fixture light did not change");
    splice(6, "light");
    if (s.geometry().invalid_lights != 1 || !s.geometry().lights.empty())
        throw std::runtime_error("Splice kept a stale light count (" + std::to_string(s.geometry().invalid_lights) +
                                 " invalid)");
    // Running out of spare space: more moved geometry than the build's spare holds grows the streams and asks for
    // a compaction.
    {
        const auto &world_brushes = s.editor.document().entities[0].brushes;
        const auto &g0 = s.geometry();
        const std::size_t per_brush = g0.solid_objects.empty() ? 1 : std::max<std::size_t>(1, g0.solid_objects[0].count);
        const std::size_t want = std::min(world_brushes.size(), g0.solid_spare / per_brush + 2);
        s.editor.clear_selection();
        for (std::size_t i = 0; i < want; ++i)
            s.editor.select(world_brushes[i].id, true);
        if (!s.editor.translate_selection({0, 0, 8}))
            throw std::runtime_error("Splice fixture brushes did not move");
        splice(7, "spare-exhausting");
        if (!s.geometry().splice_grown || !s.compact_pending)
            throw std::runtime_error("Spare exhaustion did not grow the streams or request a compaction");
    }
    s.editor.select(s.editor.document().entities[7].id);
    s.editor.select(brush, true);
    if (!s.editor.translate_selection({-64, 0, 16}))
        throw std::runtime_error("Splice fixture marker and brush did not move");
    splice(2, "marker and brush");
    // Reference: a full build of the edited document.
    State full;
    if (!full.editor.load_document(s.editor.document(), error))
        throw std::runtime_error("Splice reference did not load: " + error);
    full.editor.select(s.editor.document().entities[7].id); // selection is drawn into vertex colors
    full.editor.select(brush, true);
    start = clock::now();
    build(full);
    const double full_build = ms(start);
    using Record = std::vector<float>;
    auto objects = [](const Geometry &g) {
        std::map<ObjectId, std::vector<Record>> out;
        std::vector<const MaterialRange *> material(g.solid.size());
        for (const auto &r : g.material_ranges)
            for (auto i = r.first; i < r.first + r.count && i < material.size(); ++i)
                material[i] = &r;
        auto add = [&](ObjectId id, const Vertex &v, float kind, const MaterialRange *m) {
            Record r{kind, v.x, v.y, v.z, v.r, v.g, v.b, v.nx, v.ny, v.nz, v.u, v.v,
                     v.weights[0], v.weights[1], v.weights[2], v.weights[3]};
            if (m)
            {
                r.push_back(float(std::hash<std::string>{}(m->material.name) & 0xffffff));
                r.push_back(float(m->material.guid & 0xffffff));
            }
            out[id].push_back(std::move(r));
        };
        for (const auto &o : g.solid_objects)
            for (auto i = o.first; i < o.first + o.count; ++i)
                add(o.id, g.solid[i], 0, material[i]);
        for (const auto &o : g.line_objects)
            for (auto i = o.first; i < o.first + o.count; ++i)
                add(o.id, g.lines[i], 1, nullptr);
        for (const auto &t : g.triangles)
            if (t.id)
                out[t.id].push_back({2, float(t.a.x), float(t.a.y), float(t.a.z), float(t.b.x), float(t.b.y),
                                     float(t.b.z), float(t.c.x), float(t.c.y), float(t.c.z), float(t.face_index),
                                     float(t.trigger_volume), float(t.mesh_face)});
        for (const auto &f : g.faces)
            if (f.brush_id)
            {
                Record r{3, float(f.face_index)};
                for (const auto &p : f.points)
                    r.insert(r.end(), {float(p.x), float(p.y), float(p.z)});
                out[f.brush_id].push_back(std::move(r));
            }
        for (const auto &b : g.object_bounds)
            out[b.id].push_back({4, float(b.minimum.x), float(b.minimum.y), float(b.minimum.z), float(b.maximum.x),
                                 float(b.maximum.y), float(b.maximum.z)});
        for (const auto &t : g.terrain_ranges)
            if (t.id)
            {
                Record r{5, float(t.count)};
                for (const auto v : t.source_vertices)
                    r.push_back(float(v));
                out[t.id].push_back(std::move(r));
            }
        for (const auto &l : g.marker_labels)
            out[l.id].push_back({6, float(l.position.x), float(l.position.y), float(l.position.z),
                                 float(std::hash<std::string>{}(l.text) & 0xffffff)});
        for (const auto &f : g.volume_fills)
        {
            Record r{10, f.opacity};
            for (const auto &p : f.corners)
                r.insert(r.end(), {float(p.x), float(p.y), float(p.z)});
            out[f.id].push_back(std::move(r));
        }
        for (const auto &l : g.lights)
            out[l.id].push_back({7});
        for (const auto id : g.surface_ids)
            out[id].push_back({8});
        for (const auto id : g.filtered)
            out[id].push_back({9});
        for (auto &[id, records] : out)
            std::sort(records.begin(), records.end());
        return out;
    };
    const auto spliced = objects(s.geometry()), reference = objects(full.geometry());
    auto relational_lines = [](const Geometry &g) {
        std::vector<std::vector<float>> out;
        for (const auto &r : g.relational)
        {
            auto &kind = out.emplace_back();
            for (auto i = r.first; i < r.first + r.count; ++i)
                kind.insert(kind.end(), {g.lines[i].x, g.lines[i].y, g.lines[i].z, g.lines[i].r, g.lines[i].g,
                                         g.lines[i].b, float(g.lines[i].selected)});
        }
        return out;
    };
    if (relational_lines(s.geometry()) != relational_lines(full.geometry()) || s.geometry().relational[0].count == 0)
    {
        std::string why;
        const auto a = relational_lines(s.geometry()), b = relational_lines(full.geometry());
        for (std::size_t k = 0; k < a.size(); ++k)
        {
            why += " " + std::to_string(a[k].size()) + "/" + std::to_string(b[k].size());
            for (std::size_t i = 0; i < a[k].size() && i < b[k].size(); ++i)
                if (a[k][i] != b[k][i])
                {
                    why += " at " + std::to_string(i) + ": " + std::to_string(a[k][i]) + " vs " + std::to_string(b[k][i]);
                    break;
                }
        }
        throw std::runtime_error("Spliced relational overlay lines differ from a full build:" + why);
    }
    if (s.geometry().invalid_lights != full.geometry().invalid_lights || s.terrain_lod_source != full.terrain_lod_source ||
        s.terrain_lod_rendered != full.terrain_lod_rendered || s.terrain_lod_layers != full.terrain_lod_layers)
        throw std::runtime_error("Spliced statistics differ from a full build (terrain LOD " +
                                 std::to_string(s.terrain_lod_source) + "/" + std::to_string(s.terrain_lod_rendered) +
                                 "/" + std::to_string(s.terrain_lod_layers) + " vs " +
                                 std::to_string(full.terrain_lod_source) + "/" +
                                 std::to_string(full.terrain_lod_rendered) + "/" +
                                 std::to_string(full.terrain_lod_layers) + ")");
    for (const auto &[id, records] : reference)
    {
        const auto it = spliced.find(id);
        if (it != spliced.end() && it->second != records)
        {
            std::string why;
            for (std::size_t i = 0; i < records.size() && i < it->second.size() && why.empty(); ++i)
                if (records[i] != it->second[i])
                {
                    why = " record " + std::to_string(i) + ":";
                    for (std::size_t k = 0; k < std::max(records[i].size(), it->second[i].size()); ++k)
                        why += " " + (k < it->second[i].size() ? std::to_string(it->second[i][k]) : "-") + "/" +
                               (k < records[i].size() ? std::to_string(records[i][k]) : "-");
                }
            throw std::runtime_error("Spliced geometry differs from a full build for object " + std::to_string(id) +
                                     why);
        }
        if (it == spliced.end())
            throw std::runtime_error("Spliced geometry differs from a full build for object " + std::to_string(id) +
                                     (it == spliced.end() ? " (missing)"
                                                          : " (" + std::to_string(it->second.size()) + " vs " +
                                                                std::to_string(records.size()) + " records)"));
    }
    for (const auto &[id, records] : spliced)
        if (!reference.contains(id))
            throw std::runtime_error("Spliced geometry keeps stale object " + std::to_string(id));
    std::cout << "{\"suite\":\"map-rebuild-splice\",\"brushes\":" << side * side << ",\"terrains\":16"
              << ",\"first_build_ms\":" << first_build << ",\"full_build_ms\":" << full_build
              << ",\"splice_brush_ms\":" << splice_ms[0] << ",\"splice_terrain_ms\":" << splice_ms[1]
              << ",\"splice_marker_brush_ms\":" << splice_ms[2] << ",\"splice_node_ms\":" << splice_ms[3]
              << ",\"splice_undo_ms\":" << splice_ms[4] << ",\"splice_redo_ms\":" << splice_ms[5]
              << ",\"splice_light_ms\":" << splice_ms[6] << ",\"splice_grow_ms\":" << splice_ms[7] << "}\n";
}
void test_map_live_terrain_paint()
{
    struct Context
    {
        ImGuiContext *previous = ImGui::GetCurrentContext();
        ImGuiContext *created = ImGui::CreateContext();
        ~Context()
        {
            ImGui::DestroyContext(created);
            ImGui::SetCurrentContext(previous);
        }
    } context;
    auto &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.DisplaySize = {640, 640};
    io.DeltaTime = .04f;
    unsigned char *pixels{};
    int width{}, height{};
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    State sample;
    sample.authoring = AuthoringMode::TerrainPaint;
    sample.camera.eye = {0, 0, 256};
    sample.terrain_paint.radius = 48;
    sample.terrain_paint.cell_size = 16;
    sample.terrain_paint.material = "authored/live-terrain";
    auto frame = [&](bool down, bool hovered, Vec3 ray) {
        io.AddMousePosEvent(128, 128);
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
        ImGui::NewFrame();
        ImGui::SetNextWindowSize({640, 640});
        ImGui::Begin("Live terrain input fixture");
        authoring_viewport(sample, hovered, ray, ImGui::GetWindowDrawList(), {0, 0}, {640, 640});
        ImGui::End();
        ImGui::Render();
    };
    frame(false, true, {0, 0, -1});
    frame(true, true, {0, 0, -1});
    if (!io.MouseDown[0] || !sample.authoring_drag || !sample.live_paint_transaction ||
        sample.editor.document().terrains.size() != 1)
        throw std::runtime_error("Terrain did not publish on mouse-down before release");
    const auto id = sample.paint_layer, first = sample.editor.document().terrains[0].triangles.size();
    build(sample);
    if (sample.geometry().solid.empty())
        throw std::runtime_error("Live terrain was absent from render geometry while held");
    sample.terrain_paint.cell_size = 64; // Stroke settings remain immutable while painting.
    frame(true, true, {1, 0, -1});
    if (!io.MouseDown[0] || !sample.live_paint_transaction || sample.paint_layer != id ||
        sample.editor.document().terrains[0].triangles.size() <= first)
        throw std::runtime_error("Held terrain brush did not grow the same visible layer");
    const auto final = sample.editor.document().terrains[0].triangles.size();
    frame(false, false, {1, 0, -1});
    if (sample.live_paint_transaction || sample.authoring_drag ||
        sample.editor.document().terrains[0].triangles.size() != final)
        throw std::runtime_error("Releasing outside the viewport lost or duplicated live terrain");
    if (!sample.editor.undo() || !sample.editor.document().terrains.empty() || sample.editor.can_undo())
        throw std::runtime_error("Live terrain stamps were not grouped into exactly one undo step");
    if (!sample.editor.redo() || sample.editor.document().terrains.size() != 1 ||
        sample.editor.document().terrains[0].triangles.size() != final)
        throw std::runtime_error("Live terrain redo did not restore the complete stroke");
    sample.paint_layer = 0;
    sample.terrain_paint.cell_size = 16;
    frame(true, true, {0, 1, -1});
    if (!sample.live_paint_transaction)
        throw std::runtime_error("Second live terrain stroke did not start");
    activate_authoring(sample, AuthoringMode::Decal);
    if (sample.live_paint_transaction || sample.authoring_drag || sample.authoring != AuthoringMode::Decal)
        throw std::runtime_error("Tool switch left a live terrain transaction open");
    if (!sample.editor.undo() || sample.editor.document().terrains.size() != 1)
        throw std::runtime_error("Tool switch merged a terrain stroke with previous history");
    // Exercise the sculpt gesture controller without a graphics window/device.
    // A stroke retains its initial tool and settings, pauses off its own mesh,
    // discards elapsed off-surface time and publishes one undoable edit.
    State sculpt;
    std::string error;
    auto terrain_id = sculpt.editor.add_terrain(make_flat_terrain_grid(4, 4, 16, "authored/sculpt"), error);
    auto other_mesh = make_flat_terrain_grid(4, 4, 16, "authored/other");
    for (auto &v : other_mesh.vertices)
        v.position.x += 128;
    auto other_id = sculpt.editor.add_terrain(std::move(other_mesh), error);
    if (!terrain_id || !other_id || !sculpt.editor.load_document(sculpt.editor.document(), error))
        throw std::runtime_error("Sculpt gesture fixture invalid: " + error);
    sculpt.sculpt_mode = true;
    sculpt.sculpt_radius = 24;
    sculpt.sculpt_strength = 30;
    sculpt.terrain_projected_xy = true;
    PickResult contact;
    contact.id = terrain_id;
    contact.position = {32, 32, 0};
    contact.normal = {0, 0, 1};
    auto sculpt_frame = [&](bool down, bool hovered, PickResult hit, float seconds = .04f) {
        io.DeltaTime = seconds;
        io.AddMousePosEvent(128, 128);
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
        ImGui::NewFrame();
        ImGui::Begin("Sculpt input fixture");
        update_sculpt_stroke(sculpt, hovered, hit);
        ImGui::End();
        ImGui::Render();
    };
    auto sculpt_height = [&]() {
        return sculpt.editor.document().terrains.at(0).vertices.at(12).position.z;
    };
    sculpt_frame(false, true, contact);
    sculpt_frame(true, true, contact);
    if (!sculpt.terrain_stroke || sculpt_height() <= 0)
        throw std::runtime_error("Sculpt did not publish its first stamp while held");
    const auto first_height = sculpt_height();
    sculpt.sculpt_radius = 8192;
    sculpt.sculpt_strength = 1024;
    sculpt.terrain_brush_mode = TerrainBrushMode::Flatten;
    sculpt_frame(true, true, contact);
    if (sculpt_height() <= first_height || sculpt_height() - first_height > 1.21 ||
        sculpt.live_sculpt_options.mode != TerrainBrushMode::RaiseLower || sculpt.live_sculpt_options.radius != 24)
        throw std::runtime_error("Sculpt changed settings during a held stroke");
    const auto before_gap = sculpt_height();
    const auto revision = sculpt.editor.revision();
    sculpt_frame(true, false, contact, .5f);
    sculpt_frame(true, true, {}, .5f);
    PickResult other_contact = contact;
    other_contact.id = other_id;
    other_contact.position.x += 128;
    sculpt_frame(true, true, other_contact, .5f);
    if (sculpt_height() != before_gap || sculpt.editor.revision() != revision)
        throw std::runtime_error("Sculpt edited empty space, another surface or outside the viewport");
    sculpt_frame(true, true, contact);
    if (sculpt_height() <= before_gap || sculpt_height() - before_gap > 1.21)
        throw std::runtime_error("Sculpt caught up elapsed off-surface time");
    sculpt_frame(false, false, {});
    if (sculpt.terrain_stroke || !sculpt.editor.undo() || sculpt_height() != 0 || sculpt.editor.can_undo())
        throw std::runtime_error("Sculpt stroke was not exactly one undo edit");
    if (!sculpt.editor.redo() || sculpt_height() <= 0)
        throw std::runtime_error("Sculpt redo lost the completed stroke");
    sculpt.sculpt_radius = 24;
    sculpt.terrain_brush_mode = TerrainBrushMode::RaiseLower;
    sculpt_frame(true, true, contact);
    sculpt.flying = true;
    sculpt_frame(true, true, contact);
    if (sculpt.terrain_stroke)
        throw std::runtime_error("Entering fly mode left the sculpt transaction open");
    sculpt_frame(false, false, {});
    sculpt.flying = false;
    // UI refinement is a complete validated replacement and its own undo step.
    if (!sculpt.editor.load_document(sculpt.editor.document(), error))
        throw std::runtime_error(error);
    sculpt.editor.select(terrain_id);
    const auto old_triangles = sculpt.editor.document().terrains[0].triangles.size();
    if (!refine_selected_terrain(sculpt) ||
        sculpt.editor.document().terrains[0].triangles.size() != old_triangles * 4 ||
        sculpt.editor.document().terrains[0].id != terrain_id)
        throw std::runtime_error("UI terrain refinement lost geometry identity or 4x topology");
    if (!sculpt.editor.undo() || sculpt.editor.document().terrains[0].triangles.size() != old_triangles ||
        sculpt.editor.can_undo())
        throw std::runtime_error("UI terrain refinement was not a single undo step");

    // Explicit sampling consumes one click without creating an edit or stroke.
    sculpt.sculpt_mode = true;
    sculpt.terrain_brush_mode = TerrainBrushMode::Flatten;
    sculpt.terrain_pick_height = true;
    contact.position.z = 42;
    const auto sample_revision = sculpt.editor.revision();
    sculpt_frame(true, true, contact);
    if (sculpt.terrain_pick_height || sculpt.terrain_stroke || sculpt.editor.revision() != sample_revision ||
        sculpt.terrain_flatten_height != 42 || sculpt.terrain_sample_height)
        throw std::runtime_error("Explicit terrain height sampling changed geometry or failed to capture height");
    sculpt_frame(false, false, {});
    // Long spatial steps interpolate at bounded distance intervals, sharing the
    // original time slice. A discontinuous jump never fills its skipped path.
    State spaced;
    auto spaced_id = spaced.editor.add_terrain(make_flat_terrain_grid(32, 8, 16, "authored/spaced"), error);
    if (!spaced_id || !spaced.editor.load_document(spaced.editor.document(), error))
        throw std::runtime_error(error);
    spaced.sculpt_mode = true;
    spaced.sculpt_radius = 24;
    spaced.sculpt_strength = 30;
    spaced.terrain_projected_xy = true;
    auto spaced_frame = [&](bool down, Vec3 position) {
        io.DeltaTime = .04f;
        io.AddMousePosEvent(128, 128);
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
        ImGui::NewFrame();
        ImGui::Begin("Interpolated sculpt fixture");
        PickResult hit;
        hit.id = spaced_id;
        hit.position = position;
        update_sculpt_stroke(spaced, true, hit);
        ImGui::End();
        ImGui::Render();
    };
    spaced_frame(false, {16, 64, 0});
    spaced_frame(true, {16, 64, 0});
    spaced_frame(true, {112, 64, 0});
    const auto &interpolated = spaced.editor.document().terrains[0];
    if (interpolated.vertices[4 * 33 + 4].position.z <= 0 || spaced.terrain_stroke_stamps != 17)
        throw std::runtime_error("Distance-interpolated sculpt left its ordinary cursor path untouched");
    for (const auto &vertex : interpolated.vertices)
        if (vertex.position.z > 2.21)
            throw std::runtime_error("Interpolated sculpt multiplied strength by its sample count");
    spaced_frame(true, {496, 64, 0});
    spaced_frame(true, {496, 64, 0});
    if (spaced.editor.document().terrains[0].vertices[4 * 33 + 19].position.z != 0)
        throw std::runtime_error("Sculpt caught up a discarded long cursor jump");
    spaced_frame(false, {496, 64, 0});
    if (!spaced.editor.undo() || spaced.editor.can_undo())
        throw std::runtime_error("Interpolated sculpt did not remain one undoable gesture");
    for (const auto &vertex : spaced.editor.document().terrains[0].vertices)
        if (vertex.position.z != 0)
            throw std::runtime_error("Interpolated gesture undo left residual terrain changes");
}
/* ui1 WP0: layout presets (JSON round trip, workspaces) and the docked host. Every built-in preset, docked and
   floating, forms valid headless frames (no OS window) with the viewport keeping most of the width and the map
   unchanged. */
void test_map_editor_docked_layout()
{
    brush_presets::test_templates();
    place_ui::test_panes();
    map_layout::self_test();
    auto graphics = create_map_hardware_device();
    auto device = graphics.device;
    struct RestoreUI
    {
        ImGuiContext *previous = ImGui::GetCurrentContext();
        ImGuiContext *created = ImGui::CreateContext();
        std::unique_ptr<State> previous_state = std::move(state);
        ~RestoreUI()
        {
            state = std::move(previous_state);
            layout_rt = LayoutRuntime{};
            ImGui::DestroyContext(created);
            ImGui::SetCurrentContext(previous);
        }
    } restore;
    ImGui::SetCurrentContext(restore.created);
    auto &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.DeltaTime = 1.f / 60;
    unsigned char *pixels{};
    int width{}, height{};
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    state = std::make_unique<State>();
    state->editor.add_box({-32, -32, 0}, {32, 32, 64});
    {
        io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
        const auto revision = state->editor.revision();
        for (const auto &preset : map_layout::builtin_presets())
            for (bool floating : {false, true})
            {
                map_layout::select_preset(preset.name);
                map_layout::set_floating(floating);
                for (int f = 0; f < 4; ++f)
                {
                    io.DisplaySize = {1600, 900};
                    ui::kit_begin_frame();
                    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
                    ImGui::NewFrame();
                    ImGui::SetNextWindowPos({0, 0});
                    ImGui::SetNextWindowSize(io.DisplaySize);
                    ImGui::Begin("Headless docked layout", nullptr,
                                 ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDecoration |
                                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus);
                    draw_map_editor(device.Get());
                    ImGui::End();
                    ImGui::Render();
                    if (!ImGui::GetDrawData() || ImGui::GetDrawData()->TotalVtxCount == 0)
                        throw std::runtime_error("Docked map layout emitted no draw data: " + preset.name);
                }
                { // Contract: the viewport fills the dock central node (up to style border/separator pixels) and that
                  // node keeps most of the dockspace width.
                    const auto *root = layout_rt.dock_id ? ImGui::DockBuilderGetNode(layout_rt.dock_id) : nullptr;
                    const auto *central =
                        layout_rt.dock_id ? ImGui::DockBuilderGetCentralNode(layout_rt.dock_id) : nullptr;
                    const auto &st = ImGui::GetStyle();
                    if (!root || !central ||
                        state->viewport_size.x + 2 * (st.WindowBorderSize + st.DockingSeparatorSize) <
                            central->Size.x ||
                        state->viewport_size.x * 2 < root->Size.x)
                        throw std::runtime_error("Docked layout " + preset.name + (floating ? " (floating)" : "") +
                                                 " left the viewport " + std::to_string(int(state->viewport_size.x)) +
                                                 " px wide (central node " +
                                                 std::to_string(central ? int(central->Size.x) : 0) + " of " +
                                                 std::to_string(root ? int(root->Size.x) : 0) + " px)");
                }
            }
        if (state->editor.revision() != revision)
            throw std::runtime_error("Docked layout frames mutated the map");
        map_layout::select_preset("Studio");
        map_layout::set_floating(false);
        layout_rt = LayoutRuntime{};
        io.ConfigFlags &= ~ImGuiConfigFlags_DockingEnable;
    }
}
void test_map_editor_canvas()
{
    // Background viewport build: installs the same geometry a synchronous build makes, applies selection changes made
    // while it ran, and an edit stops a running job before the document changes.
    {
        State bg;
        bg.show_grid = false;
        for (int i = 0; i < 64; ++i)
            bg.editor.add_box({i * 64., 0, 0}, {i * 64. + 32, 32, 32});
        bg.editor.clear_selection();
        build(bg);
        // Live vertices only: each build leaves splice spare vertices after them (Geometry::solid_spare).
        const auto expected_solid = bg.geometry().solid.size() - bg.geometry().solid_spare;
        const auto id = bg.editor.add_box({0, 512, 0}, {32, 544, 32});
        bg.editor.clear_selection();
        bg.rebuild = true;
        bg.last_build_seconds = 1;
        // A small edit is spliced in place (apply_incremental_edit) without a job; dropping the installed key makes
        // this a full rebuild, which a slow previous build sends to the worker.
        bg.geometry_key.reset();
        update_build(bg);
        if (!bg.build_job)
            throw std::runtime_error("Background viewport build did not launch");
        bg.editor.select(id);
        selection_changed(bg);
        while (!bg.build_job->done.load())
            std::this_thread::yield();
        update_build(bg);
        if (bg.build_job || bg.rendered_revision != bg.editor.revision() ||
            bg.geometry().solid.size() - bg.geometry().solid_spare != expected_solid + 36 || !bg.geometry().selected ||
            pick_surface(bg.geometry(), {16, 528, 100}, {0, 0, -1}, {0, 0, -1}).id != id)
            throw std::runtime_error("Background viewport build was not installed consistently");
        bg.rebuild = true;
        bg.geometry_key.reset();
        bg.last_build_seconds = 1;
        update_build(bg);
        if (!bg.build_job)
            throw std::runtime_error("Background viewport rebuild did not launch");
        // The running build reads its own document snapshot: an edit neither cancels nor waits for it. It finishes
        // and installs, then the newer revision follows.
        if (!bg.editor.translate_selection({8, 0, 0}) || !bg.build_job)
            throw std::runtime_error("Edit cancelled or blocked the background viewport build");
        bg.last_build_seconds = 0;
        for (int pass = 0; pass < 3 && (bg.build_job || bg.rendered_revision != bg.editor.revision()); ++pass)
        {
            if (bg.build_job)
                while (!bg.build_job->done.load())
                    std::this_thread::yield();
            bg.rebuild = true;
            update_build(bg);
        }
        if (bg.build_job || bg.rendered_revision != bg.editor.revision() ||
            pick_surface(bg.geometry(), {36, 528, 100}, {0, 0, -1}, {0, 0, -1}).id != id)
            throw std::runtime_error("Rebuild after a stopped background build failed");
    }
    // Wheel deltas may contain many notches; consume only one step per100ms.
    {
        State controls;
        if (!grid_wheel(controls, 1, 20) || controls.grid != 32 || grid_wheel(controls, 1.05, 1) ||
            controls.grid != 32 || !grid_wheel(controls, 1.101, -30) || controls.grid != 16)
            throw std::runtime_error("Grid wheel direction/debounce failed");
        controls.grid = 128;
        if (grid_wheel(controls, 2, 1) || controls.grid != 128)
            throw std::runtime_error("Grid wheel upper bound failed");
        controls.grid = 1;
        if (grid_wheel(controls, 3, -1) || controls.grid != 1)
            throw std::runtime_error("Grid wheel lower bound failed");
    }
    {
        auto *previous = ImGui::GetCurrentContext();
        auto *context = ImGui::CreateContext();
        ImGui::GetIO().IniFilename = nullptr;
        try
        {
            text_preferences();
            ImGui::LoadIniSettingsFromMemory("[ReSourceMapEditor][Appearance]\nTextScalePercent=125\n");
            if (text_preferences().percent != 125)
                throw std::runtime_error("Editor text scaling did not restore");
            ImGui::LoadIniSettingsFromMemory("[ReSourceMapEditor][Appearance]\nTextScalePercent=999\n");
            if (text_preferences().percent != 125)
                throw std::runtime_error("Editor text scaling admitted an invalid value");
            auto saved = std::string(ImGui::SaveIniSettingsToMemory());
            if (saved.find("TextScalePercent=125") == saved.npos)
                throw std::runtime_error("Editor text scaling did not save");
        }
        catch (...)
        {
            ImGui::DestroyContext(context);
            editor_text_preferences.erase(context);
            ImGui::SetCurrentContext(previous);
            throw;
        }
        ImGui::DestroyContext(context);
        editor_text_preferences.erase(context);
        ImGui::SetCurrentContext(previous);
    }
    test_editor_water_authoring();
    // Orthographic coordinate/depth math is independent of projection widgets.
    auto top = ortho_project({10, 20, 30}, 0, {0, 0}, 2, {0, 0}, {100, 100}), front = ortho_axes({10, 20, 30}, 1),
         side = ortho_axes({10, 20, 30}, 2);
    if (top.x != 70 || top.y != 10 || front.x != 10 || front.y != 30 || side.x != 20 || side.y != 30)
        throw std::runtime_error("Map orthographic projection axes changed");
    if (!triangle_contains({1, 1}, {0, 0}, {4, 0}, {0, 4}) || triangle_contains({3, 3}, {0, 0}, {4, 0}, {0, 4}) ||
        triangle_contains({0, 0}, {0, 0}, {1, 1}, {2, 2}))
        throw std::runtime_error("Map orthographic triangle selection failed");
    Triangle slope{{0, 0, 0}, {4, 0, 4}, {0, 4, 8}, 1};
    if (std::abs(ortho_depth(slope, 0, {1, 1}, {0, 0}, {4, 0}, {0, 4}) - 3) > 1e-8)
        throw std::runtime_error("Map orthographic selection ignored hit-point depth");
    auto graphics = create_map_hardware_device();
    auto device = graphics.device;
    auto context = graphics.context;
    test_map_model_thumbnails(device.Get());
    test_map_viewport_shadow(device.Get());
#ifndef RUT_RELEASE
    test_map_baked_scene_gpu(device.Get());
#endif
    {
        State lod;
        lod.show_grid = false;
        lod.camera.eye = {512, -8000, 2000};
        std::string why;
        const auto id = lod.editor.add_terrain(make_flat_terrain_grid(64, 64, 16, "terrain/lod-fixture"), why);
        if (!id)
            throw std::runtime_error(why);
        lod.editor.clear_selection();
        build(lod);
        if (lod.geometry().triangles.size() != 8192 || (lod.geometry().solid.size() - lod.geometry().solid_spare) >= 8192 * 3 ||
            lod.terrain_lod_layers != 1)
            throw std::runtime_error("Editor terrain LOD failed reduced solids/exact picking separation");
        const auto revision = lod.editor.revision();
        lod.editor.select(id);
        build(lod);
        if ((lod.geometry().solid.size() - lod.geometry().solid_spare) != 8192 * 3 || lod.geometry().triangles.size() != 8192 ||
            lod.editor.revision() != revision)
            throw std::runtime_error("Selected terrain did not restore exact geometry without editing source");
        lod.editor.clear_selection();
        lod.camera.eye = {512, 512, 256};
        build(lod);
        if ((lod.geometry().solid.size() - lod.geometry().solid_spare) != 8192 * 3 || lod.terrain_lod_layers)
            throw std::runtime_error("Nearby terrain remained simplified");
        lod.camera.eye = {512, -8000, 2000};
        lod.sculpt_mode = true;
        build(lod);
        if ((lod.geometry().solid.size() - lod.geometry().solid_spare) != 8192 * 3)
            throw std::runtime_error("Active sculpt target used a simplified render mesh");
    }
    Canvas canvas(device.Get());
    State sample;
    sample.show_grid = false;
    sample.camera.eye = {0, -256, 0};
    sample.camera.yaw = 1.5707963267948966;
    sample.camera.pitch = 0;
    sample.editor.add_box({-64, -64, -64}, {64, 64, 64});
    build(sample);
    // Ray picking carries the original convex face index, not its triangulated
    // fan index. Nonpaintable geometry still blocks faces behind it.
    auto face_hit =
        pick_surface(sample.geometry(), sample.camera.eye, sample.camera.forward(), sample.camera.forward());
    if (!face_hit.brush_face())
        throw std::runtime_error("Map paint picker failed brush face identity");
    if (std::abs(length(face_hit.normal) - 1) > 1e-8)
        throw std::runtime_error("Authoring surface pick did not retain a unit normal");
    const auto &original_brush = sample.editor.document().entities.front().brushes.back();
    if (face_hit.id != original_brush.id || face_hit.face_index >= original_brush.faces.size())
        throw std::runtime_error("Map paint picker returned invalid face reference");
    std::string paint_error;
    auto initial_revision = sample.editor.revision();
    if (!sample.editor.assign_face_material({face_hit.id, face_hit.face_index}, "tools/paint-test", initial_revision,
                                            paint_error))
        throw std::runtime_error("Map paint apply failed: " + paint_error);
    std::size_t painted = 0;
    for (const auto &face : sample.editor.document().entities.front().brushes.back().faces)
        painted += face.material == "tools/paint-test";
    if (painted != 1 || !sample.editor.undo())
        throw std::runtime_error("Map paint changed more than one face or lost undo");
    if (sample.editor.document().entities.front().brushes.back().faces[face_hit.face_index].material ==
        "tools/paint-test")
        throw std::runtime_error("Map paint undo failed");
    auto blocked = sample.geometry();
    blocked.triangles.push_back({{-128, -128, -128}, {128, -128, -128}, {0, -128, 128}, 999});
    auto blocker = pick_surface(blocked, sample.camera.eye, sample.camera.forward(), sample.camera.forward());
    if (blocker.id != 999 || blocker.brush_face())
        throw std::runtime_error("Map paint picker painted through nonbrush geometry");
    if (pick_surface(sample.geometry(), sample.camera.eye, {0, -1, 0}, sample.camera.forward()).id)
        throw std::runtime_error("Map paint picker returned a face behind the eye");
    // An oblique ray can travel more than one unit while still lying before
    // the near plane. It must choose the visible face behind that clipped face.
    Geometry near_clip;
    near_clip.triangles = {{{0, .75, -2}, {2, .75, -2}, {1, .75, 2}, 111, 0},
                           {{0, 2, -4}, {4, 2, -4}, {2, 2, 4}, 222, 0}};
    build_pick_index(near_clip);
    if (pick_surface(near_clip, {0, 0, 0}, normalized(Vec3{1, 1, 0}), {0, 1, 0}).id != 222)
        throw std::runtime_error("Map paint picker accepted near-clipped face");
    Geometry far_clip;
    {
        const double beyond = viewport_clip.far_depth + 1;
        far_clip.triangles = {{{-2, beyond, -2}, {2, beyond, -2}, {0, beyond, 2}, 333, 0}};
    }
    build_pick_index(far_clip);
    if (pick_surface(far_clip, {0, 0, 0}, {0, 1, 0}, {0, 1, 0}).id)
        throw std::runtime_error("Map paint picker accepted far-clipped face");
    // A prop picked by its box alone (model not loaded) has a surface only where the ray enters the box: with the eye
    // inside it, the face behind is the hit, never the near plane at the camera (placement holograms went there).
    {
        Geometry boxed;
        boxed.triangles = {{{-2, 32, -2}, {2, 32, -2}, {0, 32, 2}, 555, 0}};
        build_pick_index(boxed);
        PropInstance prop;
        prop.rows = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
        prop.sphere = {0, 0, 0, 111};
        prop.local_low = {-64, -64, -64};
        prop.local_high = {64, 64, 64};
        prop.id = 444;
        prop.model = 0; // no loaded model: box pick
        boxed.props.push_back(prop);
        if (const auto inside = pick_surface(boxed, {0, 0, 0}, {0, 1, 0}, {0, 1, 0}); inside.id != 555)
            throw std::runtime_error("Map picker hit an unloaded prop box from inside it");
        if (const auto outside = pick_surface(boxed, {0, -200, 0}, {0, 1, 0}, {0, 1, 0});
            outside.id != 444 || std::abs(outside.position.y + 64) > 1e-3)
            throw std::runtime_error("Map picker missed an unloaded prop box entered from outside");
    }
    // Spatial picking should inspect a small leaf of a broad separated scene,
    // with the exact same closest face as an independent uncached brute scan.
    Geometry pick_scene;
    for (unsigned i = 0; i < 4096; ++i)
    {
        double x = i * 8.;
        pick_scene.triangles.push_back({{x - 2, 32, -2}, {x + 2, 32, -2}, {x, 32, 2}, i + 1, 0});
    }
    build_pick_index(pick_scene);
    std::size_t tested{};
    auto indexed_hit = pick_surface(pick_scene, {0, 0, 0}, {0, 1, 0}, {0, 1, 0}, &tested);
    auto brute = pick_scene;
    brute.pick_nodes.clear();
    auto brute_hit = pick_surface(brute, {0, 0, 0}, {0, 1, 0}, {0, 1, 0});
    if (indexed_hit.id != 1 || indexed_hit.id != brute_hit.id || tested > 16)
        throw std::runtime_error("Map paint cached bounds failed closest-hit/pruning check");
    // Repeat-click cycling: every object along the ray, once each, front to back, with no hit limit.
    Geometry pick_stack;
    for (unsigned i = 0; i < 200; ++i)
        for (int twice = 0; twice < 2; ++twice)
        {
            const double y = 32. + i * 8.;
            pick_stack.triangles.push_back({{-2, y, -2}, {2, y, -2}, {0, y, 2}, i + 1, 0});
        }
    build_pick_index(pick_stack);
    std::vector<PickResult> stacked;
    const auto nearest = pick_surface(pick_stack, {0, 0, 0}, {0, 1, 0}, {0, 1, 0}, nullptr, true, nullptr, &stacked);
    distinct_picks(stacked, false);
    State::ClickCycle last;
    bool ordered = nearest.id == 1 && stacked.size() == 200;
    for (unsigned i = 0; ordered && i < 200; ++i)
    {
        last.id = i + 1;
        const auto at = find_pick(stacked, last, false);
        ordered = at == i && stacked[(at + 1) % stacked.size()].id == (i + 1) % 200 + 1;
    }
    last.id = 201;
    if (!ordered || find_pick(stacked, last, false) != stacked.size())
        throw std::runtime_error("Map click cycling failed to order or wrap the hits under the cursor");
    auto read = [&](const Geometry &geometry, Vec3 drag = Vec3{}, ID3D11ShaderResourceView *sky = nullptr) {
        ViewEffects test_effects;
        test_effects.bloom = false;
        auto *view = canvas.render(64, 64, sample.camera, geometry, drag, true, test_effects, nullptr, 1, nullptr, sky);
        ComPtr<ID3D11Resource> resource;
        view->GetResource(&resource);
        ComPtr<ID3D11Texture2D> texture;
        check(resource.As(&texture), "Read map test target");
        D3D11_TEXTURE2D_DESC desc{};
        texture->GetDesc(&desc);
        desc.Usage = D3D11_USAGE_STAGING;
        desc.BindFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> staging;
        check(device->CreateTexture2D(&desc, nullptr, &staging), "Create map test staging");
        context->CopyResource(staging.Get(), texture.Get());
        D3D11_MAPPED_SUBRESOURCE memory{};
        check(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &memory), "Read map test pixels");
        auto *pixel = static_cast<unsigned char *>(memory.pData) + 32 * memory.RowPitch + 32 * 4;
        std::array<unsigned char, 4> value{pixel[0], pixel[1], pixel[2], pixel[3]};
        context->Unmap(staging.Get(), 0);
        return value;
    };
    // Exercise the real viewport texture/UV shader path with an authored2x2
    // texture, not a fabricated game provider. The same geometry must respond
    // differently when its interpolated UV selects red versus blue columns.
    {
        const std::uint32_t pixels[] = {0xff0000ff, 0xffff0000, 0xff0000ff, 0xffff0000};
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = desc.Height = 2;
        desc.MipLevels = desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_IMMUTABLE;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA data{pixels, 8, 16};
        ComPtr<ID3D11Texture2D> texture;
        check(device->CreateTexture2D(&desc, &data, &texture), "Create authored viewport UV test texture");
        ComPtr<ID3D11ShaderResourceView> view;
        check(device->CreateShaderResourceView(texture.Get(), nullptr, &view), "Create authored viewport UV test view");
        const float parameters[] = {1, 1, 1, 1, 0, 0, 0, 0, 1, -1, 0, 1};
        D3D11_BUFFER_DESC cb{};
        cb.ByteWidth = sizeof(parameters);
        cb.Usage = D3D11_USAGE_IMMUTABLE;
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        data = {parameters, 0, 0};
        ComPtr<ID3D11Buffer> buffer;
        check(device->CreateBuffer(&cb, &data, &buffer), "Create authored viewport UV test parameters");
        D3D11_SAMPLER_DESC sampler_desc{};
        sampler_desc.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
        sampler_desc.AddressU = sampler_desc.AddressV = sampler_desc.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
        sampler_desc.MaxLOD = D3D11_FLOAT32_MAX;
        ComPtr<ID3D11SamplerState> sampler;
        check(device->CreateSamplerState(&sampler_desc, &sampler), "Create authored viewport UV test sampler");
        canvas.set_test_material(view.Get(), buffer.Get(), sampler.Get());
        auto textured = sample.geometry();
        for (auto &vertex : textured.solid)
        {
            vertex.u = .25f;
            vertex.v = .25f;
            vertex.selected = 0;
        }
        auto red = read(textured);
        for (auto &vertex : textured.solid)
            vertex.u = .75f;
        auto blue = read(textured);
        canvas.set_test_material();
        if (red[0] <= red[2] + 40 || blue[2] <= blue[0] + 40)
            throw std::runtime_error("Map viewport did not sample actual albedo texture using vertex UVs");
    }
    // Grid regression: a coplanar floor must have identical pixels whether
    // grid decoration is enabled or disabled, including far oblique views where
    // D24 precision used to produce dashed moire. Also prove grid remains visible
    // over empty background. Read back the entire image, not one lucky pixel.
    auto read_frame = [&](const Geometry &geometry, const Camera &camera, ViewEffects effects = ViewEffects{}) {
        effects.bloom = false;
        auto *view = canvas.render(128, 128, camera, geometry, {}, true, effects);
        ComPtr<ID3D11Resource> resource;
        view->GetResource(&resource);
        ComPtr<ID3D11Texture2D> texture;
        check(resource.As(&texture), "Read grid regression target");
        D3D11_TEXTURE2D_DESC desc{};
        texture->GetDesc(&desc);
        desc.Usage = D3D11_USAGE_STAGING;
        desc.BindFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> staging;
        check(device->CreateTexture2D(&desc, nullptr, &staging), "Create grid regression readback");
        context->CopyResource(staging.Get(), texture.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        check(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped), "Read grid regression pixels");
        std::vector<std::uint8_t> pixels(128 * 128 * 4);
        for (unsigned y = 0; y < 128; ++y)
            std::copy_n(static_cast<const std::uint8_t *>(mapped.pData) + y * mapped.RowPitch, 128 * 4,
                        pixels.data() + y * 128 * 4);
        context->Unmap(staging.Get(), 0);
        return pixels;
    };
    // Test the production receiver, not only the shadow depth texture. A pillar
    // must darken part of its surrounding floor; disabling shadows restores pixels.
    {
        State fixture;
        fixture.show_grid = false;
        fixture.editor.add_box({-256, -256, -16}, {256, 256, 0});
        fixture.editor.add_box({-24, -24, 0}, {24, 24, 96});
        build(fixture);
        Camera camera;
        camera.eye = {256, -384, 320};
        camera.yaw = 2.158798930342464;
        camera.pitch = -.61;
        ViewEffects plain;
        plain.antialias = false;
        ViewEffects shadows = plain;
        shadows.studio_shadows = true;
        shadows.shadow_extent = 512;
        auto before = read_frame(fixture.geometry(), camera, plain),
             after = read_frame(fixture.geometry(), camera, shadows);
        std::size_t darkened = 0, brightened = 0;
        for (std::size_t i = 0; i < before.size(); i += 4)
        {
            const int a = before[i] + before[i + 1] + before[i + 2], b = after[i] + after[i + 1] + after[i + 2];
            darkened += b + 8 < a;
            brightened += b > a + 3;
        }
        if (darkened < 8 || darkened > 8192 || brightened > 4 || !canvas.studio_shadow_error().empty())
            throw std::runtime_error("Production GPU studio shadow receiver failed localized floor contrast: " +
                                     std::to_string(darkened) + " pixels, " + canvas.studio_shadow_error());
        if (read_frame(fixture.geometry(), camera, plain) != before)
            throw std::runtime_error("Disabling studio shadows failed exact viewport restoration");
    }
    State grid_scene;
    grid_scene.editor.add_box({-32768, -32768, -64}, {32768, 32768, 0});
    grid_scene.show_grid = false;
    build(grid_scene);
    auto floor_only = grid_scene.geometry();
    grid_scene.show_grid = true;
    build(grid_scene);
    Geometry only_grid;
    only_grid.background_grid = grid_scene.geometry().background_grid;
    if (!(only_grid.background_grid > 0) || grid_scene.geometry().lines.size() != grid_scene.geometry().scene_line_vertices)
        throw std::runtime_error("Editor grid must be the procedural plane pass, not fixed line geometry");
    for (double distance : {512., 4096., 16384.})
    {
        Camera camera;
        camera.eye = {distance, -distance, distance * .75};
        camera.yaw = 2.356194490192345;
        camera.pitch = -.487616242715106;
        auto without = read_frame(floor_only, camera), with = read_frame(grid_scene.geometry(), camera);
        if (with != without)
            throw std::runtime_error("Editor grid leaked through an opaque floor at oblique distance");
    }
    Camera grid_camera;
    grid_camera.eye = {384, -512, 384};
    if (read_frame(only_grid, grid_camera) == read_frame(Geometry{}, grid_camera))
        throw std::runtime_error("Background editor grid disappeared after occlusion fix");
    // The plane is unbounded: far from the origin (well past any fixed line extent) it must still draw.
    Camera far_grid_camera = grid_camera;
    far_grid_camera.eye = {grid_camera.eye.x + 16384, grid_camera.eye.y - 16384, grid_camera.eye.z};
    if (read_frame(only_grid, far_grid_camera) == read_frame(Geometry{}, far_grid_camera))
        throw std::runtime_error("Editor grid ended at a fixed extent instead of following the view distance");
    // A diagonal silhouette must gain fractional coverage colors with real MSAA,
    // while disabling it must restore the exact single-sample result. Read the
    // production resolved/tonemapped texture, not an isolated synthetic shader.
    Geometry diagonal;
    for (Vec3 point : {Vec3{-48, 0, -40}, Vec3{52, 0, -33}, Vec3{-28, 0, 50}})
        diagonal.solid.push_back(vertex(point, {.8, .7, .6}));
    Camera aa_camera;
    aa_camera.eye = {0, -128, 0};
    aa_camera.yaw = 1.5707963267948966;
    aa_camera.pitch = 0;
    ViewEffects aliased;
    aliased.antialias = false;
    auto hard_edges = read_frame(diagonal, aa_camera, aliased);
    ViewEffects antialiased;
    auto smooth_edges = read_frame(diagonal, aa_camera, antialiased);
    auto active_samples = canvas.antialias_samples();
    auto distinct = [](const std::vector<std::uint8_t> &frame) {
        std::set<std::uint32_t> colors;
        for (std::size_t i = 0; i < frame.size(); i += 4)
            colors.insert(std::uint32_t(frame[i]) | (std::uint32_t(frame[i + 1]) << 8) |
                          (std::uint32_t(frame[i + 2]) << 16));
        return colors.size();
    };
    if (active_samples > 1 && (smooth_edges == hard_edges || distinct(smooth_edges) <= distinct(hard_edges)))
        throw std::runtime_error("GPU MSAA failed to resolve fractional diagonal silhouette coverage");
    if (read_frame(diagonal, aa_camera, aliased) != hard_edges || canvas.antialias_samples() != 1)
        throw std::runtime_error("Disabling viewport MSAA failed exact single-sample restoration");
    // Temporal AA on the production canvas: a static camera converges to fractional silhouette coverage and stays
    // stable; a panning camera leaves no trails (every strongly differing pixel lies within 2 px of the exact frame's
    // silhouette), also right after it stops; disabling it restores the exact single-sample image.
    {
        ViewEffects temporal;
        temporal.bloom = false;
        temporal.antialias = true;
        temporal.temporal_aa = true;
        auto read_view = [&](ID3D11ShaderResourceView *view) {
            ComPtr<ID3D11Resource> resource;
            view->GetResource(&resource);
            ComPtr<ID3D11Texture2D> texture;
            check(resource.As(&texture), "Read temporal AA target");
            D3D11_TEXTURE2D_DESC desc{};
            texture->GetDesc(&desc);
            desc.Usage = D3D11_USAGE_STAGING;
            desc.BindFlags = 0;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            desc.MiscFlags = 0;
            ComPtr<ID3D11Texture2D> staging;
            check(device->CreateTexture2D(&desc, nullptr, &staging), "Create temporal AA readback");
            context->CopyResource(staging.Get(), texture.Get());
            D3D11_MAPPED_SUBRESOURCE mapped{};
            check(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped), "Read temporal AA pixels");
            std::vector<std::uint8_t> pixels(128 * 128 * 4);
            for (unsigned y = 0; y < 128; ++y)
                std::copy_n(static_cast<const std::uint8_t *>(mapped.pData) + y * mapped.RowPitch, 128 * 4,
                            pixels.data() + y * 128 * 4);
            context->Unmap(staging.Get(), 0);
            return pixels;
        };
        auto temporal_frame = [&](const Camera &camera, bool upload) {
            return read_view(canvas.render(128, 128, camera, diagonal, {}, upload, temporal));
        };
        auto trails = [](const std::vector<std::uint8_t> &frame, const std::vector<std::uint8_t> &exact) {
            auto color = [&](int x, int y) {
                x = std::clamp(x, 0, 127);
                y = std::clamp(y, 0, 127);
                const auto *q = &exact[(std::size_t(y) * 128 + x) * 4];
                return std::uint32_t(q[0]) | (std::uint32_t(q[1]) << 8) | (std::uint32_t(q[2]) << 16);
            };
            std::size_t count = 0;
            for (int y = 0; y < 128; ++y)
                for (int x = 0; x < 128; ++x)
                {
                    const auto i = (std::size_t(y) * 128 + x) * 4;
                    int difference = 0;
                    for (int k = 0; k < 3; ++k)
                        difference = std::max(difference, std::abs(int(frame[i + k]) - int(exact[i + k])));
                    if (difference <= 40)
                        continue;
                    bool silhouette = false;
                    for (int dy = -2; dy <= 2 && !silhouette; ++dy)
                        for (int dx = -2; dx <= 2 && !silhouette; ++dx)
                            silhouette = color(x + dx, y + dy) != color(x, y);
                    if (!silhouette)
                        ++count;
                }
            return count;
        };
        auto drift = [](const std::vector<std::uint8_t> &a, const std::vector<std::uint8_t> &b) {
            int most = 0;
            for (std::size_t i = 0; i < a.size(); ++i)
                most = std::max(most, std::abs(int(a[i]) - int(b[i])));
            return most;
        };
        /* 80 frames: past one full 64-phase jitter cycle, so the static history reaches its 64-sample cap */ std::
            vector<std::uint8_t>
                previous, converged;
        for (unsigned i = 0; i < 80; ++i)
        {
            previous = std::move(converged);
            converged = temporal_frame(aa_camera, i == 0);
        }
        if (!canvas.temporal_active() || canvas.antialias_samples() != 1)
            throw std::runtime_error("Temporal AA did not activate in place of MSAA: " + canvas.temporal_error());
        if (converged == hard_edges || distinct(converged) <= distinct(hard_edges) + 4)
            throw std::runtime_error("Temporal AA failed to converge to fractional silhouette coverage");
        if (const int d = drift(converged, previous); d > 6)
            throw std::runtime_error("Temporal AA converged image is unstable (drift " + std::to_string(d) + ")");
        if (const auto t = trails(converged, hard_edges))
            throw std::runtime_error("Temporal AA static image deviates away from silhouettes (" + std::to_string(t) +
                                     " px)");
        Camera pan = aa_camera;
        std::vector<std::uint8_t> moving;
        for (unsigned i = 0; i < 24; ++i)
        {
            pan.eye.x = aa_camera.eye.x - 2. * i;
            moving = temporal_frame(pan, false);
        }
        std::vector<std::uint8_t> settled;
        for (unsigned i = 0; i < 4; ++i)
            settled = temporal_frame(pan, false);
        const auto pan_exact = read_frame(diagonal, pan, aliased);
        if (const auto t = trails(moving, pan_exact))
            throw std::runtime_error("Temporal AA left motion trails while panning (" + std::to_string(t) + " px)");
        if (const auto t = trails(settled, pan_exact))
            throw std::runtime_error("Temporal AA left motion trails after the camera stopped (" + std::to_string(t) +
                                     " px)");
        // Correct reprojection keeps the moving image as close to its exact frame as the static one (a wrong one
        // doubles it).
        {
            auto difference_sum = [](const std::vector<std::uint8_t> &a, const std::vector<std::uint8_t> &b) {
                double sum = 0;
                for (std::size_t i = 0; i < a.size(); ++i)
                    sum += std::abs(int(a[i]) - int(b[i]));
                return sum;
            };
            const double still = std::max(1., difference_sum(converged, hard_edges)),
                         panning = difference_sum(moving, pan_exact), stopped = difference_sum(settled, pan_exact);
            if (panning > still * 1.5 || stopped > still * 1.5)
                throw std::runtime_error("Temporal AA reprojection error too large (static " + std::to_string(still) +
                                         ", panning " + std::to_string(panning) + ", stopped " +
                                         std::to_string(stopped) + ")");
        }
        if (read_frame(diagonal, aa_camera, aliased) != hard_edges)
            throw std::runtime_error("Disabling temporal AA failed exact single-sample restoration");
    }
    ViewEffects markers;
    markers.surface_grid = true;
    markers.grid_spacing = 32;
    auto clean_floor = read_frame(floor_only, grid_camera), marked_floor = read_frame(floor_only, grid_camera, markers);
    if (clean_floor == marked_floor)
        throw std::runtime_error("Geometry grid toggle did not mark visible surfaces");
    if (read_frame(Geometry{}, grid_camera, markers) != read_frame(Geometry{}, grid_camera))
        throw std::runtime_error("Geometry grid modified empty background");
    auto background = read(Geometry{}), solid = read(sample.geometry());
    if (background == solid || solid[3] != 255)
        throw std::runtime_error("Map canvas failed center-pixel solid coverage");
    // A miniature sky needs the same screen-space silhouette as its full-size
    // counterpart, scaled camera parallax and near plane, then a depth-independent
    // HDR background pass. World geometry must always cover the projected sky.
    {
        State projected;
        projected.show_grid = false;
        SkyCameraDraft camera_draft;
        camera_draft.origin = {0, 1000, 0};
        ObjectId camera_id{};
        std::string error;
        if (!place_sky_camera(projected.editor, camera_draft, projected.editor.revision(), camera_id, error))
            throw std::runtime_error(error);
        const auto mini = projected.editor.add_box({-.064, 999.936, -.064}, {.064, 1000.064, .064});
        projected.editor.select(mini);
        if (!capture_sky_preview_selection(projected.editor, projected.editor.selection(),
                                           projected.skybox_panel.preview, error))
            throw std::runtime_error(error);
        projected.skybox_panel.preview_enabled = true;
        ++projected.skybox_panel.preview_serial;
        build(projected);
        bool upload = false;
        if (!prepare_projected_sky(projected, upload, error) || !upload ||
            projected.geometry().hidden_solid.size() != 1 || projected.sky_geometry.solid.size() != 36)
            throw std::runtime_error("Sky preview failed exact explicit solid extraction: " + error);
        for (const auto &v : projected.sky_geometry.solid)
            if (v.selected)
                throw std::runtime_error("Sky projection inherited authoring selection tint/translation");
        Camera sky_camera = sample.camera;
        if (!environment_sky_view(camera_draft, sample.camera, sky_camera, error))
            throw std::runtime_error(error);
        sky_camera.near_plane = .001f;
        for (auto &v : projected.sky_geometry.solid)
        {
            v.r = 1;
            v.g = .1f;
            v.b = .1f;
        }
        Canvas sky(device.Get());
        ViewEffects effects;
        effects.bloom = false;
        sky.render(64, 64, sky_camera, projected.sky_geometry, {}, true, effects);
        auto projected_pixel = read(Geometry{}, {}, sky.linear_image());
        if (projected_pixel == background || projected_pixel[0] <= projected_pixel[1] + 20)
            throw std::runtime_error(
                "GPU sky projection clipped subunit sky geometry or failed HDR background composition");
        if (read(sample.geometry(), {}, sky.linear_image()) != solid)
            throw std::runtime_error("Projected sky overwrote foreground world depth");
        auto sky_frame = read_frame(projected.sky_geometry, sky_camera, effects);
        auto full = sample.geometry();
        full.lines.clear();
        for (auto &v : full.solid)
        {
            v.selected = 0;
            v.r = 1;
            v.g = .1f;
            v.b = .1f;
        }
        auto world_frame = read_frame(full, sample.camera, effects);
        std::size_t changed = 0;
        for (std::size_t i = 0; i < sky_frame.size(); ++i)
            changed += sky_frame[i] != world_frame[i];
        if (changed > sky_frame.size() / 20)
            throw std::runtime_error("Sky camera scale changed the projected silhouette");
        projected.editor.add_point_entity(std::string(rb_class_of_kind_s3("target_point")), {0, 0, 0});
        upload = false;
        if (prepare_projected_sky(projected, upload, error) || !projected.geometry().hidden_solid.empty() || !upload)
            throw std::runtime_error("Stale sky membership did not restore ordinary world geometry");
    }

    // Identical CPU colors/positions with different raw normals prove the GPU
    // pixel shader applies normalization and lighting rather than prelit vertices.
    auto probe = [&](Vec3 normal) {
        Geometry geometry;
        for (Vec3 point : {Vec3{-64, -64, -64}, Vec3{64, -64, -64}, Vec3{64, -64, 64}, Vec3{-64, -64, -64},
                           Vec3{64, -64, 64}, Vec3{-64, -64, 64}})
            geometry.solid.push_back(vertex(point, {.4, .4, .4}, 0, normal));
        return geometry;
    };
    auto upward = read(probe({0, 0, 1})), downward = read(probe({0, 0, -1})), scaled_normal = read(probe({0, 0, 7}));
    if (upward != scaled_normal ||
        unsigned(upward[0]) + upward[1] + upward[2] <= unsigned(downward[0]) + downward[1] + downward[2] + 6)
        throw std::runtime_error("GPU viewport normal normalization/hemisphere lighting failed");
    // The actual texture-cube sampling path must change pixels independently of
    // geometry and CPU colors. Bright-pass/bilateral dimensions also run on GPU.
    MapCubemapService reflected_cube(device.Get());
    MapCubemapOptions cube_options;
    cube_options.resolution = 64;
    std::string cube_error;
    if (!reflected_cube.begin(cube_options, 1, cube_error))
        throw std::runtime_error(cube_error);
    for (int face = 0; face < 6; ++face)
        if (!reflected_cube.capture_next(
                1,
                [&](const MapCubemapFace &f) {
                    float c[] = {2, 0, 0, 1};
                    context->ClearRenderTargetView(f.target, c);
                },
                cube_error))
            throw std::runtime_error(cube_error);
    auto effects_pixel = [&](const Geometry &geometry, ViewEffects effects, ID3D11ShaderResourceView *cube) {
        auto *view = canvas.render(64, 64, sample.camera, geometry, {}, true, effects, cube, 7);
        ComPtr<ID3D11Resource> resource;
        view->GetResource(&resource);
        ComPtr<ID3D11Texture2D> texture;
        check(resource.As(&texture), "Read effects texture");
        D3D11_TEXTURE2D_DESC desc{};
        texture->GetDesc(&desc);
        desc.Usage = D3D11_USAGE_STAGING;
        desc.BindFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> staging;
        check(device->CreateTexture2D(&desc, nullptr, &staging), "Create effects readback");
        context->CopyResource(staging.Get(), texture.Get());
        D3D11_MAPPED_SUBRESOURCE memory{};
        check(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &memory), "Read effects pixels");
        auto *p = static_cast<unsigned char *>(memory.pData) + 32 * memory.RowPitch + 32 * 4;
        std::array<unsigned char, 3> value{p[0], p[1], p[2]};
        context->Unmap(staging.Get(), 0);
        return value;
    };
    MapCubemapService scene_cube(device.Get());
    MapCubemapOptions scene_cube_options;
    scene_cube_options.resolution = 64;
    scene_cube_options.position = {0, -128, 0};
    if (!scene_cube.begin(scene_cube_options, 2, cube_error))
        throw std::runtime_error(cube_error);
    auto capture_geometry = probe({0, -1, 0});
    capture_geometry.material_ranges.push_back(
        {0, capture_geometry.solid.size(), {"dev/cubemap_probe"}}); /* captures skip material-less editor helpers */
    for (int face = 0; face < 6; ++face)
        if (!scene_cube.capture_next(
                2,
                [&](const MapCubemapFace &f) {
                    Camera camera;
                    camera.eye = f.position;
                    camera.custom = true;
                    camera.custom_forward = f.forward;
                    camera.custom_right = f.right;
                    camera.custom_up = f.up;
                    camera.projection_scale = 1;
                    canvas.render(f.resolution, f.resolution, camera, capture_geometry, {}, true, {}, nullptr, 1, &f);
                },
                cube_error))
            throw std::runtime_error(cube_error);
    std::vector<std::uint8_t> captured_bytes;
    if (!scene_cube.dds_bytes(captured_bytes, cube_error))
        throw std::runtime_error(cube_error);
    std::size_t face_bytes = (captured_bytes.size() - 148) / 6, center = 148 + 2 * face_bytes + (32 * 64 + 32) * 8;
    if (captured_bytes[center] == captured_bytes[148] && captured_bytes[center + 1] == captured_bytes[149])
        throw std::runtime_error("Actual viewport scene cubemap capture missed geometry");
    // Construction grids and scene wire guides never enter reflection cubes.
    line(capture_geometry, {-128, -96, 0}, {128, -96, 0}, {1, 0, 1});
    line(capture_geometry, {0, -96, -128}, {0, -96, 128}, {1, 1, 0});
    capture_geometry.scene_line_vertices = 2;
    if (!scene_cube.begin(scene_cube_options, 3, cube_error))
        throw std::runtime_error(cube_error);
    for (int face = 0; face < 6; ++face)
        if (!scene_cube.capture_next(
                3,
                [&](const MapCubemapFace &f) {
                    Camera camera;
                    camera.eye = f.position;
                    camera.custom = true;
                    camera.custom_forward = f.forward;
                    camera.custom_right = f.right;
                    camera.custom_up = f.up;
                    camera.projection_scale = 1;
                    ViewEffects guides;
                    guides.surface_grid = true;
                    canvas.render(f.resolution, f.resolution, camera, capture_geometry, {}, true, guides, nullptr, 1,
                                  &f);
                },
                cube_error))
            throw std::runtime_error(cube_error);
    std::vector<std::uint8_t> guided_cube;
    if (!scene_cube.dds_bytes(guided_cube, cube_error) || guided_cube != captured_bytes)
        throw std::runtime_error("Editor construction/wire guides contaminated captured reflections");
    ViewEffects off_effects;
    off_effects.bloom = false;
    auto off_pixel = effects_pixel(probe({0, -1, 0}), off_effects, nullptr);
    auto reflected_pixel = effects_pixel(probe({0, -1, 0}), off_effects, reflected_cube.texture());
    if (reflected_pixel[0] <= off_pixel[0] + 2 || reflected_pixel[1] != off_pixel[1])
        throw std::runtime_error("GPU cubemap reflections did not affect the rendered surface");
    ViewEffects bloom_effects = off_effects;
    bloom_effects.bloom = true;
    bloom_effects.bloom_threshold = .01f;
    bloom_effects.bloom_strength = 1;
    auto bloomed_pixel = effects_pixel(probe({0, -1, 0}), bloom_effects, nullptr);
    if (bloomed_pixel[0] <= off_pixel[0] + 2)
        throw std::runtime_error("GPU bloom extract/blur/composite did not affect rendered HDR pixels");
    auto point_probe = probe({0, -1, 0});
    auto no_point = read(point_probe);
    point_probe.lights.push_back({{0, -128, 0}, {1, 0, 0}, 300, false});
    auto red_point = read(point_probe);
#include "map_environment_checks.inl"
    if (red_point[0] <= no_point[0] + 3 || std::abs(int(red_point[1]) - int(no_point[1])) > 1 ||
        std::abs(int(red_point[2]) - int(no_point[2])) > 1)
        throw std::runtime_error("GPU viewport point-light RGB/attenuation path failed");
    point_probe.lights[0].intensity = 1e9f;
    auto bright_point = read(point_probe);
    if (bright_point[0] < red_point[0] || bright_point[3] != 255)
        throw std::runtime_error("GPU viewport HDR light mapping failed");
    auto outside = probe({0, 0, 1});
    for (auto &vertex : outside.solid)
        vertex.x += 1000000;
    auto culled_image = read(outside);
    const auto hidden_stats = canvas.culling_stats();
    if (culled_image != background || !hidden_stats.ready || hidden_stats.total_chunks != 1 ||
        hidden_stats.visible_chunks || hidden_stats.submitted_triangles)
        throw std::runtime_error("GPU frustum did not reject an offscreen chunk");
    for (auto &vertex : outside.solid)
        vertex.selected = 1;
    auto dragged_image = read(outside, {-1000000, 0, 0});
    const auto dragged_stats = canvas.culling_stats();
    if (dragged_image == background || !dragged_stats.ready || dragged_stats.visible_chunks != 1 ||
        dragged_stats.submitted_triangles != 2)
        throw std::runtime_error("GPU frustum incorrectly culled translated selected geometry");
    State light_source;
    auto light_id = light_source.editor.add_point_entity(std::string(rb_class_of_kind_s3("point_light")), {8, 16, 24});
    light_source.editor.set_entity_property(light_id, "_light", "255 64 0 450");
    build(light_source);
    if (light_source.geometry().lights.size() != 1 || light_source.geometry().lights[0].intensity != 450 ||
        light_source.geometry().lights[0].color[1] != 64.f / 255.f)
        throw std::runtime_error("Viewport failed actual scene light ingestion");
    light_source.editor.set_entity_property(light_id, "_light", "invalid");
    build(light_source);
    if (!light_source.geometry().lights.empty() || light_source.geometry().invalid_lights != 1)
        throw std::runtime_error("Viewport admitted invalid scene point-light data");
    // A farther quad submitted last must not overwrite the nearer brush.
    auto with_behind = sample.geometry();
    Vec3 red{1, 0, 0};
    for (Vec3 p : {Vec3{-256, 100, -256}, Vec3{256, 100, -256}, Vec3{256, 100, 256}, Vec3{-256, 100, -256},
                   Vec3{256, 100, 256}, Vec3{-256, 100, 256}})
        with_behind.solid.push_back(vertex(p, red));
    if (read(with_behind) != solid)
        throw std::runtime_error("Map canvas failed depth occlusion");
    // Indexed terrain uses the same depth-tested pipeline, without brush conversion.
    auto brush_camera = sample.camera;
    sample.editor.reset();
    std::string terrain_error;
    auto terrain = make_flat_terrain_grid(4, 4, 32, "terrain/default");
    if (!sample.editor.add_terrain(std::move(terrain), terrain_error))
        throw std::runtime_error(terrain_error);
    sample.camera.eye = {64, -256, 192};
    sample.camera.pitch = -std::atan(.6);
    build(sample);
    if (read(sample.geometry()) == read(Geometry{}))
        throw std::runtime_error("Map canvas failed indexed terrain coverage");
    sample.camera = brush_camera;
    // Geometry entirely behind the eye is clipped and leaves the clear target.
    Geometry behind_eye;
    for (Vec3 p : {Vec3{-64, -300, -64}, Vec3{64, -300, -64}, Vec3{0, -300, 64}})
        behind_eye.solid.push_back(vertex(p, red));
    if (read(behind_eye) != background)
        throw std::runtime_error("Map canvas failed behind-eye clipping");
    // Headless ImGui frame generation exercises actual panel/tab balance and
    // narrow/wide layouts. It creates no OS window and runs no platform backend.
    struct RestoreUI
    {
        ImGuiContext *previous = ImGui::GetCurrentContext();
        ImGuiContext *created = ImGui::CreateContext();
        std::unique_ptr<State> previous_state = std::move(state);
        ~RestoreUI()
        {
            state = std::move(previous_state);
            ImGui::DestroyContext(created);
            ImGui::SetCurrentContext(previous);
        }
    } restore;
    ImGui::SetCurrentContext(restore.created);
    auto &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.DeltaTime = 1.f / 60;
    unsigned char *pixels{};
    int width{}, height{};
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    state = std::make_unique<State>();
    state->editor.add_box({-32, -32, 0}, {32, 32, 64});
    for (ImVec2 display : {ImVec2{1600, 900}, ImVec2{900, 650}})
        for (int tab = 0; tab < 5; ++tab)
        {
            io.DisplaySize = display;
            state->right_tab = tab;
            ImGui::NewFrame();
            ImGui::SetNextWindowPos({0, 0});
            ImGui::SetNextWindowSize(display);
            ImGui::Begin("Headless map layout", nullptr,
                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDecoration);
            draw_map_editor(device.Get());
            ImGui::End();
            ImGui::Render();
            if (!ImGui::GetDrawData() || ImGui::GetDrawData()->TotalVtxCount == 0)
                throw std::runtime_error("Map layout emitted no draw data");
        }
    // The actual authoring panels must also form valid headless UI frames,
    // including empty shared-asset catalogs and the editable fluid-volume UI.
    for (int mode = 1; mode < 6; ++mode)
    {
        io.DisplaySize = {1280, 720};
        state->authoring = static_cast<AuthoringMode>(mode);
        state->right_tab = 2;
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::Begin("Headless authoring layout", nullptr,
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDecoration);
        draw_map_editor(device.Get());
        ImGui::End();
        ImGui::Render();
        if (!ImGui::GetDrawData() || ImGui::GetDrawData()->TotalVtxCount == 0)
            throw std::runtime_error("Authoring tool panel emitted no draw data");
    }
    for (int page : {1, 2, 3})
    {
        state->authoring = AuthoringMode::None;
        state->authoring_page = page;
        state->right_tab = 2;
        io.DisplaySize = {1280, 720};
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::Begin("Headless gameplay environment tools", nullptr,
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove);
        auto revision = state->editor.revision();
        draw_map_editor(device.Get());
        ImGui::End();
        ImGui::Render();
        if (state->editor.revision() != revision)
            throw std::runtime_error("Inactive numeric authoring panel mutated the map");
    }
    // Route actual mouse input through the production Image, toolbars and child
    // panes: controller-only tests cannot detect viewport capture/layout defects.
    state = std::make_unique<State>();
    state->authoring = AuthoringMode::TerrainPaint;
    state->sculpt_mode = true;
    state->active_right_tab = 8;
    add_brush(*state);
    auto cube = state->editor.selection().front();
    if (state->authoring != AuthoringMode::None || state->sculpt_mode || state->paint_mode || !state->move_tool ||
        state->trigger_preview)
        throw std::runtime_error("Brush creation left a blocking terrain/draft tool active");
    state->editor.clear_selection();
    state->show_grid = false;
    state->move_objects = false;
    io.DisplaySize = {1600, 900};
    io.DeltaTime = .04f;
    auto frame = [&](bool down, ImVec2 mouse, bool select_tool = false) {
        io.AddMousePosEvent(mouse.x, mouse.y);
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::Begin("Production viewport input fixture", nullptr,
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove);
        if (select_tool)
        {
            ImGui::PushID("select");
            auto button = ImGui::GetID("##tool");
            ImGui::PopID();
            auto &g = *ImGui::GetCurrentContext();
            ImGui::ClearActiveID();
            g.NavInputSource = ImGuiInputSource_Keyboard;
            g.NavActivateId = button;
            g.NavActivateDownId = button;
        }
        draw_map_editor(device.Get());
        ImGui::End();
        ImGui::Render();
    };
    for (int i = 0; i < 4; ++i)
        frame(false, {-1000, -1000});
    // The viewport takes no clicks while the loading screen is up; it can come back until its fade has ended.
    for (const auto until = std::chrono::steady_clock::now() + std::chrono::minutes(2); loading_screen.armed;)
    {
        if (std::chrono::steady_clock::now() > until)
            throw std::runtime_error("The loading screen never let go of the production viewport");
        frame(false, {-1000, -1000});
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    state->move_tool = false;
    frame(false, {-1000, -1000}, true);
    if (!state->move_tool)
        throw std::runtime_error("Select toolbar disabled object dragging");
    ImGui::ClearActiveID();
    frame(false, {-1000, -1000});
    auto revision = state->editor.revision();
    ImVec2 start{}, end{};
    Vec3 grab{-24, -32, 20};
    if (!project(state->camera, grab, state->viewport_origin, state->viewport_size, start) ||
        !project(state->camera, grab + Vec3{256, 0, 0}, state->viewport_origin, state->viewport_size, end))
        throw std::runtime_error("Production cube drag fixture was not visible");
    auto pixel = [&](ImVec2 screen) {
        auto *image = state->canvas->current_image();
        ComPtr<ID3D11Resource> resource;
        image->GetResource(&resource);
        ComPtr<ID3D11Texture2D> texture;
        check(resource.As(&texture), "Read production drag image");
        D3D11_TEXTURE2D_DESC desc{};
        texture->GetDesc(&desc);
        desc.Usage = D3D11_USAGE_STAGING;
        desc.BindFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> staging;
        check(device->CreateTexture2D(&desc, nullptr, &staging), "Create production drag readback");
        context->CopyResource(staging.Get(), texture.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        check(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped), "Read production drag pixel");
        auto x = std::clamp(int(screen.x - state->viewport_origin.x), 0, int(desc.Width) - 1),
             y = std::clamp(int(screen.y - state->viewport_origin.y), 0, int(desc.Height) - 1);
        auto *p = static_cast<const unsigned char *>(mapped.pData) + y * mapped.RowPitch + x * 4;
        std::array<unsigned char, 4> value{p[0], p[1], p[2], p[3]};
        context->Unmap(staging.Get(), 0);
        return value;
    };
    ImVec2 old_center{};
    project(state->camera, {0, 0, 64}, state->viewport_origin, state->viewport_size, old_center);
    auto background_pixel = pixel(state->viewport_origin);
    auto original_solid = pixel(old_center);
    if (original_solid == background_pixel)
        throw std::runtime_error("Production drag fixture did not contain a solid cube");
    frame(false, start);
    frame(true, start);
    if (state->drag_axis < 0)
    {
        auto &g = *ImGui::GetCurrentContext();
        char why[1024];
        std::snprintf(
            why, sizeof why,
            " [hovered window %s, nav window %s, open popups %d, active id %08x, nav highlight %d, mouse %.0f,%.0f in "
            "viewport %.0f,%.0f %.0fx%.0f, selected %d, selection bounds %d, rebuild %d, build job %d, rendered "
            "revision current %d, last build %.3fs, click route %03x, flying %d face %d sculpt %d paint %d material %d "
            "authoring %d trigger axis %d placing %d modal %d]",
            g.HoveredWindow ? g.HoveredWindow->Name : "none", g.NavWindow ? g.NavWindow->Name : "none",
            g.OpenPopupStack.Size, unsigned(g.ActiveId), int(g.NavHighlightItemUnderNav), start.x, start.y,
            state->viewport_origin.x, state->viewport_origin.y, state->viewport_size.x, state->viewport_size.y,
            int(state->editor.selection().size()), int(state->geometry().selected), int(state->rebuild),
            int(bool(state->build_job)), int(state->rendered_revision == state->editor.revision()),
            state->last_build_seconds, state->viewport_click_route, int(state->flying), int(state->face_mode),
            int(state->sculpt_mode), int(state->paint_mode), int(state->material_paint_mode), int(state->authoring),
            state->trigger_drag_axis, int(!state->place.empty()), int(state->edit_ops.modal != ModalOp::None));
        throw std::runtime_error("Production viewport did not capture cube drag: " + state->status + why);
    }
    frame(true, end);
    frame(true, end);
    if (length(state->drag) < 1 || state->editor.revision() != revision)
        throw std::runtime_error("Production cube drag lost preview: " + state->status);
    ImVec2 moved_center{};
    if (!project(state->camera, Vec3{0, 0, 64} + state->drag, state->viewport_origin, state->viewport_size,
                 moved_center) ||
        pixel(old_center) != background_pixel || pixel(moved_center) == background_pixel ||
        state->uploaded_geometry_generation != state->geometry_generation)
        throw std::runtime_error("Drag moved only the outline: solid GPU geometry did not follow the selected cube");
    frame(false, end);
    if (state->editor.revision() != revision + 1 || !selected(*state, cube))
        throw std::runtime_error("Production cube drag did not commit: " + state->status);
    std::cerr << "[map-editor-self-test] canvas: tool keys with a selection" << std::endl;
    // Tool keys with a live selection: every tool action must fire while the pointer rests on the viewport, whatever
    // panels the selection opens (inspector fields, gizmo, quick tools).
    for (int f = 0; f < 3; ++f)
        frame(false, moved_center);
    struct ToolKey
    {
        ImGuiKey key;
        bool ctrl;
        MapGizmoMode mode;
    };
    for (auto [key, ctrl, mode] : {ToolKey{ImGuiKey_Q, false, MapGizmoMode::Move},
                                   ToolKey{ImGuiKey_S, false, MapGizmoMode::Scale},
                                   ToolKey{ImGuiKey_R, true, MapGizmoMode::Rotate},
                                   ToolKey{ImGuiKey_W, false, MapGizmoMode::Select}})
    {
        auto &io = ImGui::GetIO();
        if (ctrl)
        {
            io.AddKeyEvent(ImGuiMod_Ctrl, true);
            io.AddKeyEvent(ImGuiKey_LeftCtrl, true);
        }
        io.AddKeyEvent(key, true);
        frame(false, moved_center);
        auto &g = *ImGui::GetCurrentContext();
        char why[512];
        std::snprintf(why, sizeof why,
                      " [active id %08x in %s, want text %d, hovered window %s, nav window %s, click route %03x, "
                      "selected %d, gizmo %d]",
                      unsigned(g.ActiveId), g.ActiveIdWindow ? g.ActiveIdWindow->Name : "none",
                      int(io.WantTextInput), g.HoveredWindow ? g.HoveredWindow->Name : "none",
                      g.NavWindow ? g.NavWindow->Name : "none", state->viewport_click_route,
                      int(state->editor.selection().size()), int(state->gizmo_mode));
        io.AddKeyEvent(key, false);
        if (ctrl)
        {
            io.AddKeyEvent(ImGuiKey_LeftCtrl, false);
            io.AddKeyEvent(ImGuiMod_Ctrl, false);
        }
        frame(false, moved_center);
        if (state->gizmo_mode != mode)
            throw std::runtime_error(std::string("Tool key ignored with a selection") + why);
    }
#include "map_editor_editing_tests.inl"
    std::cerr << "[map-editor-self-test] canvas: scale mixed selection" << std::endl;
    // Scale really resizes a mixed selection (brush + model entity) on all axes about the pivot, refuses a
    // non-uniform model scale with the reason, reports size-less entities, and undoes in one step.
    {
        State t;
        t.show_grid = false;
        const auto box = t.editor.add_box({-32, -32, 0}, {32, 32, 64}, "common/caulk");
        const auto prop = t.editor.add_point_entity("prop_dynamic", {64, 0, 0});
        const auto mark = t.editor.add_point_entity("info_target", {0, 64, 0});
        t.editor.set_entity_property(prop, "model", "mdl/test/scale_fixture.rmdl");
        t.editor.select(box);
        t.editor.select(prop, true);
        t.editor.select(mark, true);
        GeometryTransformOptions uniform2;
        uniform2.pivot = {0, 0, 0};
        uniform2.scale = {2, 2, 2};
        GeometryTransformStats stats;
        std::string error;
        if (!transform_selected_geometry(t.editor, uniform2, stats, error))
            throw std::runtime_error("Uniform scale of a mixed selection failed: " + error);
        build(t);
        const auto *scaled_prop = find_entity(t, prop);
        const auto *scaled_mark = find_entity(t, mark);
        if (length(t.geometry().high - t.geometry().low) < 1 || !scaled_prop || !scaled_mark ||
            scaled_prop->property("modelscale") != "2" || scaled_prop->property("origin").rfind("128 0 0", 0) != 0 ||
            scaled_mark->property("origin").rfind("0 128 0", 0) != 0 || stats.changed_brushes != 1 ||
            stats.resized_entities != 1 || stats.position_only_entities != 1)
            throw std::runtime_error("Uniform scale did not resize brush and model or move the size-less entity: " +
                                     transform_summary(stats));
        GeometryTransformOptions stretch;
        stretch.scale = {2, 1, 1};
        if (transform_selected_geometry(t.editor, stretch, stats, error) || error.find("modelscale") == error.npos)
            throw std::runtime_error("Non-uniform model scale was not refused with its reason");
        if (!t.editor.undo() || find_entity(t, prop)->property("modelscale") != "" ||
            find_entity(t, mark)->property("origin").rfind("0 64 0", 0) != 0)
            throw std::runtime_error("Scale undo did not restore the selection in one step");
    }
}
void test_map_editor_handoffs()
{
    struct Restore
    {
        std::unique_ptr<State> previous;
        ~Restore() { state = std::move(previous); }
    } restore{std::move(state)};
    state = std::make_unique<State>();
    std::string error;
    auto terrain = make_flat_terrain_grid(2, 2, 16, "terrain/handoff-test");
    if (!state->editor.add_terrain(std::move(terrain), error))
        throw std::runtime_error(error);
    auto initial = state->editor.document();
    if (!state->editor.load_document(initial, error))
        throw std::runtime_error(error);
    state->path = L"bridge-handoff-test.rmap";
    auto original_path = state->path;
    auto before = state->editor.document();
    std::string before_text, after_text;
    if (!serialize_project(before, before_text, error))
        throw std::runtime_error(error);
    auto update = before;
    update.terrains[0].vertices[0].position.z = 12;
    if (!map_editor_apply_document(std::move(update), error))
        throw std::runtime_error(error);
    if (state->path != original_path || !state->editor.dirty() || !state->editor.undo() || state->editor.can_undo() ||
        state->editor.dirty())
        throw std::runtime_error("Editor bridge update lost path or single-step saved-state undo");
    if (!serialize_project(state->editor.document(), after_text, error) || before_text != after_text ||
        state->path != original_path)
        throw std::runtime_error("Editor bridge update undo did not restore exact native project");
    auto revision = state->editor.revision();
    auto object = state->editor.document().terrains[0].id;
    state->editor.clear_selection();
    build(*state);
    if (state->geometry().selected)
        throw std::runtime_error("Diagnostic fixture retained a stale geometry highlight");
    if (!map_editor_select_build_object(object, revision) ||
        state->editor.selection() != std::vector<ObjectId>{object} || !state->geometry().selected)
        throw std::runtime_error("Current build diagnostic did not select its terrain object");
    if (map_editor_select_build_object(max_object_id, revision) ||
        state->editor.selection() != std::vector<ObjectId>{object})
        throw std::runtime_error("Missing diagnostic object changed selection");
    if (!state->editor.translate_selection({0, 0, 1}))
        throw std::runtime_error("Diagnostic stale-revision fixture failed");
    state->editor.clear_selection();
    if (map_editor_select_build_object(object, revision) || !state->editor.selection().empty())
        throw std::runtime_error("Stale build diagnostic selected a newer source document");
    State placement;
    auto brush = placement.editor.add_box({-32, -32, -32}, {32, 32, 32}, "common/caulk");
    MapAssetSelection material{MapBrowserAssetKind::ToolMaterial, "tools/toolsclip", "tools/toolsclip"};
    PickResult face{brush, 0, {0, 0, 32}, {0, 0, 1}};
    auto before_drop = placement.editor.revision();
    use_browser_asset(placement, material, &face);
    if (placement.editor.revision() == before_drop ||
        placement.editor.document().entities[0].brushes[0].faces[0].material != "tools/toolsclip")
        throw std::runtime_error("Unified material drop did not paint the picked face");
    for (std::size_t n = 1; n < placement.editor.document().entities[0].brushes[0].faces.size(); ++n)
        if (placement.editor.document().entities[0].brushes[0].faces[n].material != "common/caulk")
            throw std::runtime_error("Unified material drop changed an unrelated face");
    if (!placement.editor.undo() ||
        placement.editor.document().entities[0].brushes[0].faces[0].material != "common/caulk")
        throw std::runtime_error("Unified material drop lost its undo boundary");
    auto revision_after_undo = placement.editor.revision();
    placement.authoring_drag = true;
    use_browser_asset(placement, material, &face);
    if (placement.editor.revision() != revision_after_undo)
        throw std::runtime_error("Asset drop interrupted an active stroke");
    placement.authoring_drag = false;
    PickResult no_surface;
    use_browser_asset(placement, material, &no_surface);
    if (placement.editor.revision() != revision_after_undo)
        throw std::runtime_error("Material drop without a brush face mutated the document");
    MapAssetSelection decal{MapBrowserAssetKind::Decal, "authored/decal", "authored/decal"};
    use_browser_asset(placement, decal);
    if (placement.authoring != AuthoringMode::Decal || placement.decal.material != "authored/decal" ||
        placement.editor.revision() != revision_after_undo)
        throw std::runtime_error("Choosing a decal failed to prepare the tool without mutation");
    // A viewport drop needs the current picking index, including brush receivers.
    build(placement);
    use_browser_asset(placement, decal, &face);
    if (placement.editor.document().terrains.size() != 1 ||
        placement.editor.document().terrains[0].kind != TerrainMeshKind::Decal)
        throw std::runtime_error("Unified decal drop did not produce noncollision decal geometry");
    placement.place_static_props = true;
    MapAssetSelection model{MapBrowserAssetKind::Model, "mdl/authored/static_fixture.rmdl",
                            "mdl/authored/static_fixture.rmdl"};
    use_browser_asset(placement, model, &face);
    const auto placement_keys = rb_class_placement_keys_s3(rb_class_of_kind_s3("static_prop"));
    const auto &prop = placement.editor.document().entities.back();
    if (!rb_class_is_s3("static_prop", prop.property("classname")) ||
        std::any_of(placement_keys.begin(), placement_keys.end(),
                    [&](const auto &kv) { return prop.property(kv.first) != kv.second; }) ||
        prop.property("model") != model.authoring_path)
        throw std::runtime_error("Static model placement did not preserve the explicit solid native entity route");
}
// The remembered starting map as the first frame opens it, and a switch that asks before replacing unsaved work.
void test_map_editor_start()
{
    struct Restore
    {
        std::unique_ptr<State> previous = std::move(state);
        ImGuiContext *context = ImGui::GetCurrentContext();
        ImGuiContext *fixture = ImGui::CreateContext();
        std::filesystem::path file = std::filesystem::temp_directory_path() /
                                     (L"starting-map-self-test-" + std::to_wstring(GetCurrentProcessId()) + L".rmap");
        ~Restore()
        {
            state = std::move(previous);
            ImGui::DestroyContext(fixture);
            ImGui::SetCurrentContext(context);
            std::error_code ec;
            std::filesystem::remove(file, ec);
        }
    } restore;
    ImGui::SetCurrentContext(restore.fixture);
    ImGui::GetIO().IniFilename = nullptr;
    initialize_starting_map();
    const auto require = [](bool pass, const char *why) {
        if (!pass)
            throw std::runtime_error(std::string("Starting map: ") + why);
    };
    const auto start = [&]() -> State & {
        state = std::make_unique<State>();
        open_starting_map(*state);
        return *state;
    };
    const auto brushes = [](const State &s) { return s.editor.document().entities.front().brushes.size(); };
    {
        auto &s = start();
        require(brushes(s) == 1 && s.editor.document().entities.size() == 2 && !s.editor.dirty(),
                "the default is not the empty map");
        require(!s.offer_reference_map, "a run without settings offers the reference map");
    }
    ImGui::GetIO().IniFilename = "starting-map-self-test.ini"; // no frame runs, so nothing is written
    require(start().offer_reference_map, "the first start does not offer the reference map");
    reference_map_offered();
    require(!start().offer_reference_map, "a later start offers the reference map again");
    ImGui::GetIO().IniFilename = nullptr;
    {
        Editor saved;
        for (double x : {0., 64., 128.})
            saved.add_box({x, 0, 0}, {x + 32, 32, 32});
        std::string text, error;
        require(serialize_project(saved.document(), text, error), "the fixture map was not written");
        std::ofstream(restore.file, std::ios::binary) << text;
    }
    {
        auto &s = start();
        choose_start(s, {StartMap::File, restore.file});
        require(s.path == restore.file && brushes(s) == 3 && starting_map().kind == StartMap::File,
                "a chosen file was not opened and remembered");
    }
    {
        auto &s = start();
        require(s.path == restore.file && brushes(s) == 3 && s.start_problem.empty(),
                "the remembered file did not open at the start");
        // Unsaved work: the switch waits for the answer, and until then neither the map nor the choice changes.
        s.editor.add_box({0, 64, 0}, {32, 96, 32});
        choose_start(s, {StartMap::Empty, {}});
        require(s.show_unsaved_popup && s.pending == 4 && brushes(s) == 4 && starting_map().kind == StartMap::File,
                "switching did not ask about unsaved changes");
        perform(s, s.pending);
        require(s.path.empty() && brushes(s) == 1 && !s.editor.dirty() && starting_map().kind == StartMap::Empty,
                "the confirmed switch did not open the empty map");
        choose_start(s, {StartMap::File, restore.file});
    }
    std::filesystem::remove(restore.file);
    {
        auto &s = start();
        require(s.path.empty() && brushes(s) == 1 && !s.editor.dirty(), "a missing file did not fall back to the empty map");
        require(!s.start_problem.empty() && s.status.find(filename(restore.file)) != std::string::npos,
                "a missing file is not named");
        require(starting_map().kind == StartMap::File && starting_map().file == restore.file.lexically_normal(),
                "a missing file lost the setting");
    }
    {
        auto &s = start();
        choose_start(s, {StartMap::Reference, {}});
        require(starting_map().kind == StartMap::Reference && s.start_problem.empty() &&
                    s.editor.document().entities.size() > 2,
                "the reference map was not opened and remembered");
        require(start().editor.document().entities.size() > 2, "the reference map did not open at the start");
    }
}
void test_map_editor_recovery()
{
    struct Restore
    {
        std::unique_ptr<State> previous = std::move(state);
        ImGuiContext *context = ImGui::GetCurrentContext();
        ImGuiContext *fixture = ImGui::CreateContext();
        std::filesystem::path directory;
        ~Restore()
        {
            state.reset();
            state = std::move(previous);
            ImGui::DestroyContext(fixture);
            editor_text_preferences.erase(fixture);
            ImGui::SetCurrentContext(context);
            if (!directory.empty())
            {
                const auto a = GetFileAttributesW(directory.c_str());
                if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) &&
                    !(a & FILE_ATTRIBUTE_REPARSE_POINT))
                {
                    std::error_code ec;
                    std::filesystem::remove_all(directory, ec);
                }
            }
        }
    } restore;
    ImGui::SetCurrentContext(restore.fixture);
    static std::atomic_uint64_t serial{};
    restore.directory = default_map_recovery_directory().parent_path() /
                        (L"recovery-ui-self-test-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                         std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(++serial));
    if (!std::filesystem::create_directory(restore.directory))
        throw std::runtime_error("Recovery UI fixture already exists");
    state = std::make_unique<State>();
    auto &s = *state;
    std::string error;
    s.editor.add_box({0, 0, 0}, {16, 16, 16});
    s.path = L"previous-project.rmap";
    s.recovery = std::make_unique<MapRecoveryService>(restore.directory / L"snapshots");
    Editor desired;
    auto id = desired.add_terrain(make_flat_terrain_grid(2, 2, 16, "terrain/recovered"), error);
    if (!id)
        throw std::runtime_error(error);
    const auto source = restore.directory / L"authored.rmap";
    {
        std::ofstream file(source, std::ios::binary);
        file << "source-is-not-overwritten";
    }
    if (!s.recovery->schedule(desired.document(), source, 99, error))
        throw std::runtime_error(error);
    auto wait = [&]() {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (s.recovery->busy())
        {
            poll_recovery(s);
            if (std::chrono::steady_clock::now() > deadline)
                throw std::runtime_error("Recovery UI worker timed out");
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    };
    // Initialize timing before waiting: the worker poll never schedules another
    // snapshot before the default60-second interval, including headless frames.
    poll_recovery(s);
    wait();
    if (!list_map_recovery(s.recovery->directory(), s.recovery_entries, error) || s.recovery_entries.size() != 1)
        throw std::runtime_error("Recovery UI fixture snapshot missing: " + error);
    s.pending_recovery = s.recovery_entries.front();
    std::string before, after, expected;
    if (!serialize_project(s.editor.document(), before, error))
        throw std::runtime_error(error);
    request(s, 3);
    if (!s.show_unsaved_popup || s.pending != 3 || s.path != std::filesystem::path(L"previous-project.rmap") ||
        !serialize_project(s.editor.document(), after, error) || after != before)
        throw std::runtime_error("Recovery bypassed current unsaved-map confirmation");
    perform(s, 3);
    if (s.pending_recovery || !s.path.empty() || !s.unsaved_import || !s.editor.dirty() ||
        !serialize_project(s.editor.document(), after, error) ||
        !serialize_project(desired.document(), expected, error) || after != expected)
        throw std::runtime_error("Confirmed recovery did not open a separate complete unsaved project");
    {
        std::ifstream file(source, std::ios::binary);
        std::string original{std::istreambuf_iterator<char>(file), {}};
        if (original != "source-is-not-overwritten")
            throw std::runtime_error("Recovery restore overwrote the authored source map");
    }
    // Controlled ImGui time verifies interval, quiet-time and unchanged-revision
    // gating without waiting a minute or serializing on every UI frame.
    auto &preferences = text_preferences();
    if (!preferences.recovery_enabled || preferences.recovery_seconds != 60)
        throw std::runtime_error("Recovery default interval/enabled state changed");
    restore.fixture->Time = 59;
    poll_recovery(s);
    if (s.recovery->busy())
        throw std::runtime_error("Recovery scheduled before its default interval");
    restore.fixture->Time = 60;
    poll_recovery(s);
    if (s.recovery->busy())
        throw std::runtime_error("Recovery ignored quiet time after a newly observed revision");
    restore.fixture->Time = 61;
    poll_recovery(s);
    if (!s.recovery->busy())
        throw std::runtime_error("Quiet dirty map did not schedule background recovery");
    wait();
    const auto saved = s.recovery_saved;
    restore.fixture->Time = 180;
    poll_recovery(s);
    if (s.recovery->busy() || s.recovery_saved != saved)
        throw std::runtime_error("Recovery repeatedly serialized an unchanged dirty revision");
    s.editor.add_point_entity(std::string(rb_class_of_kind_s3("player_start")), {0, 0, 64});
    preferences.recovery_enabled = false;
    restore.fixture->Time = 240;
    poll_recovery(s);
    restore.fixture->Time = 300;
    poll_recovery(s);
    if (s.recovery->busy())
        throw std::runtime_error("Disabled recovery scheduled a write");
    State trigger_scene;
    trigger_scene.show_grid = false;
    auto ground = trigger_scene.editor.add_box({-128, -128, -16}, {128, 128, 0}, "common/caulk");
    TriggerDraft trigger_draft;
    trigger_draft.minimum = {-32, -32, 0};
    trigger_draft.maximum = {32, 32, 64};
    ObjectId trigger_id{};
    if (!place_trigger_draft(trigger_scene.editor, trigger_draft, trigger_id, error))
        throw std::runtime_error(error);
    trigger_scene.editor.select(trigger_id);
    build(trigger_scene);
    {
        // Only the ground box is opaque world geometry; the trigger is a selectable guide bounded by its box.
        const auto &guide = trigger_scene.geometry();
        if (guide.solid.size() - guide.solid_spare != 36 || guide.faces.size() != 6 || guide.surface_ids.contains(trigger_id) ||
            !guide.selected || guide.high.z != 64)
            throw std::runtime_error(
                "Trigger authoring guide became opaque world geometry or lost selection bounds (solid " +
                std::to_string(guide.solid.size() - guide.solid_spare) + ", faces " + std::to_string(guide.faces.size()) +
                ", trigger surface " + std::to_string(guide.surface_ids.contains(trigger_id)) + ", selected " +
                std::to_string(guide.selected) + ", top " + std::to_string(guide.high.z) + ")");
    }
    auto surface = pick_surface(trigger_scene.geometry(), {0, 0, 128}, {0, 0, -1}, {0, 0, -1});
    auto volume = pick_surface(trigger_scene.geometry(), {0, 0, 128}, {0, 0, -1}, {0, 0, -1}, nullptr, false);
    if (surface.id != ground || !surface.brush_face() || volume.id != trigger_id || volume.brush_face())
        throw std::runtime_error("Trigger picking guide blocked terrain/material authoring or was not selectable");

    // Preview positioning is staged, snapped, and never edits the map until Add.
    {
        State preview;
        preview.camera.eye = {0, 0, 256};
        preview.camera.pitch = -1.57079632679;
        preview.editor.add_box({-512, -512, -16}, {512, 512, 0}, "common/caulk");
        build(preview);
        auto rev = preview.editor.revision();
        auto initial = preview.trigger_designer.draft;
        auto size = initial.maximum - initial.minimum;
        if (!position_trigger_preview(preview) || preview.trigger_designer.draft.minimum.z != 0 ||
            length((preview.trigger_designer.draft.maximum - preview.trigger_designer.draft.minimum) - size) > .0001 ||
            preview.editor.revision() != rev)
            throw std::runtime_error("Trigger preview did not use visible floor target or changed document before Add");
        std::string template_error;
        auto generation = preview.trigger_designer.template_generation;
        if (request_trigger_template(preview.trigger_designer, "missing-template", true, template_error) !=
                TriggerTemplateApplyResult::Failed ||
            preview.trigger_designer.template_generation != generation)
            throw std::runtime_error("Failed trigger template changed positioning generation");
        auto id = trigger_templates().front().id;
        if (request_trigger_template(preview.trigger_designer, id, true, template_error) !=
                TriggerTemplateApplyResult::Applied ||
            preview.trigger_designer.template_generation != generation + 1)
            throw std::runtime_error("Chosen trigger template did not request fresh positioning");
    }
    // Exercise the real draft X/Y/Z gesture controller without a graphics window.
    struct DraftContext
    {
        ImGuiContext *previous = ImGui::GetCurrentContext();
        ImGuiContext *context = ImGui::CreateContext();
        ~DraftContext()
        {
            ImGui::DestroyContext(context);
            ImGui::SetCurrentContext(previous);
        }
    } draft_context;
    auto &draft_io = ImGui::GetIO();
    draft_io.IniFilename = nullptr;
    draft_io.LogFilename = nullptr;
    draft_io.DisplaySize = {800, 640};
    draft_io.DeltaTime = .04f;
    unsigned char *pixels{};
    int atlas_x{}, atlas_y{};
    draft_io.Fonts->GetTexDataAsRGBA32(&pixels, &atlas_x, &atlas_y);
    {
        State hidden;
        hidden.active_right_tab = 8;
        hidden.trigger_drag_axis = 0;
        auto behind = hidden.camera.eye - hidden.camera.forward() * 256;
        hidden.trigger_designer.draft.minimum = behind - Vec3{32, 32, 32};
        hidden.trigger_designer.draft.maximum = behind + Vec3{32, 32, 32};
        ImGui::NewFrame();
        ImGui::Begin("Hidden trigger release fixture");
        trigger_draft_handles(hidden, ImGui::GetWindowDrawList(), {0, 0}, {800, 640}, false);
        ImGui::End();
        ImGui::Render();
        if (hidden.trigger_drag_axis != -1)
            throw std::runtime_error("Offscreen trigger preview kept mouse capture after release");
    }
    // Actual direct-move gestures: GPU-only preview, snapped displacement,
    // outside release, one history edit, cancellation, and point-entity movement.
    for (int scenario = 0; scenario < 4; scenario++)
    {
        State sample;
        sample.show_grid = false;
        double floor = scenario == 2 ? 40. : 0.;
        if (scenario != 0)
            sample.editor.add_box({-2048, -2048, floor - 32}, {2048, 2048, floor}, "common/caulk");
        double base = scenario == 3 ? -8. : floor;
        auto id = sample.editor.add_box({-64, -64, base}, {64, 64, base + 128}, "common/caulk");
        build(sample);
        Vec3 grab = scenario == 1 ? Vec3{0, -64, 64} : Vec3{0, 0, base + 128};
        ImVec2 click{300, 250};
        auto frame = [&](bool down, ImVec2 mouse, Vec3 target) {
            draft_io.AddMousePosEvent(mouse.x, mouse.y);
            draft_io.AddMouseButtonEvent(0, down);
            ImGui::NewFrame();
            ImGui::Begin("Drag");
            direct_move_viewport(sample, normalized(target - sample.camera.eye), ImGui::GetWindowDrawList(), {0, 0},
                                 {800, 640});
            ImGui::End();
            ImGui::Render();
        };
        frame(false, click, grab);
        if (!begin_direct_move(sample, {id, std::numeric_limits<std::size_t>::max(), grab, {0, 0, 1}}, click))
            throw std::runtime_error("Floor drag could not start");
        frame(true, click, grab);
        Vec3 target = grab + Vec3{96, 48, floor - base};
        frame(true, {360, 310}, target);
        auto delta = sample.drag;
        if (length(delta - Vec3{96, 48, floor - base}) > 1e-5 || sample.move_contact_valid != (scenario != 0))
            throw std::runtime_error("Auto drag lost floor contact or cursor offset");
        frame(false, {360, 310}, target);
        build(sample);
        if (std::abs(sample.geometry().low.z - floor) > 1e-6 || !sample.editor.undo())
            throw std::runtime_error("Floor drag committed at wrong height or failed undo");
    }
    for (bool point : {false, true})
    {
        State sample;
        sample.show_grid = false;
        sample.move_objects = false;
        sample.move_plane = 0;
        ObjectId id = point
                          ? sample.editor.add_point_entity(std::string(rb_class_of_kind_s3("player_start")), {0, 0, 32})
                          : sample.editor.add_box({-16, -16, 0}, {16, 16, 32}, "common/caulk");
        build(sample);
        auto revision = sample.editor.revision();
        Vec3 grab{0, 0, 32};
        ImVec2 click{300, 250};
        auto frame = [&](bool down, ImVec2 mouse, Vec3 target) {
            draft_io.AddMousePosEvent(mouse.x, mouse.y);
            draft_io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
            ImGui::NewFrame();
            ImGui::Begin("Direct move fixture");
            direct_move_viewport(sample, normalized(target - sample.camera.eye), ImGui::GetWindowDrawList(), {0, 0},
                                 {800, 640});
            ImGui::End();
            ImGui::Render();
        };
        frame(false, click, grab);
        if (!begin_direct_move(sample, {id, std::numeric_limits<std::size_t>::max(), grab, {0, 0, 1}}, click))
            throw std::runtime_error("Direct move could not begin on selected object");
        frame(true, click, grab);
        frame(true, {360, 310}, {35, 17, 32});
        auto delta = sample.drag;
        if (sample.editor.revision() != revision || length(delta) < 1 || std::abs(delta.z) > 1e-8 ||
            (!point && length(delta - Vec3{32, 16, 0}) > 1e-7))
            throw std::runtime_error("Direct move preview edited document or failed planar grid snapping");
        frame(false, {900, 700}, {35, 17, 32});
        if (sample.drag_axis >= 0 || sample.editor.revision() != revision + 1)
            throw std::runtime_error("Outside release did not commit exactly one move");
        if (point)
        {
            auto &entity = sample.editor.document().entities.back();
            if (length(entity.origin() - (grab + delta)) > 1e-7)
                throw std::runtime_error("Point entity did not follow direct drag");
        }
        if (!sample.editor.undo())
            throw std::runtime_error("Direct drag did not create an undo step");
        sample.editor.select(id);
        build(sample);
        revision = sample.editor.revision();
        frame(false, click, grab);
        if (!begin_direct_move(sample, {id, std::numeric_limits<std::size_t>::max(), grab, {0, 0, 1}}, click))
            throw std::runtime_error("Direct move restart failed");
        frame(true, click, grab);
        frame(true, {360, 310}, {35, 17, 32});
        draft_io.AddKeyEvent(ImGuiKey_Escape, true);
        frame(true, {360, 310}, {35, 17, 32});
        if (sample.drag_axis >= 0 || sample.editor.revision() != revision)
            throw std::runtime_error("Escape committed a canceled direct move");
        draft_io.AddKeyEvent(ImGuiKey_Escape, false);
        frame(false, click, grab);
        build(sample);
        sample.move_toggle_on_click = true;
        if (!begin_direct_move(sample, {id, std::numeric_limits<std::size_t>::max(), grab, {0, 0, 1}}, click))
            throw std::runtime_error("Pending click setup failed");
        frame(true, click, grab);
        frame(false, click, grab);
        if (selected(sample, id) || sample.editor.revision() != revision)
            throw std::runtime_error("Selected click did not toggle off without moving");
    }
    {
        State sample;
        sample.show_grid = false;
        auto id = sample.editor.add_box({-16, -16, 0}, {16, 16, 32}, "common/caulk");
        sample.editor.clear_selection();
        build(sample);
        auto revision = sample.editor.revision();
        auto frame = [&](bool down, ImVec2 mouse) {
            draft_io.AddMousePosEvent(mouse.x, mouse.y);
            draft_io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
            ImGui::NewFrame();
            ImGui::Begin("Marquee integration fixture");
            marquee_viewport(sample, ImGui::GetWindowDrawList(), {0, 0}, {800, 640});
            ImGui::End();
            ImGui::Render();
        };
        frame(false, {0, 0});
        if (!begin_marquee(sample, {0, 0}, {0, 0}, {800, 640}, false, false))
            throw std::runtime_error("Default marquee could not begin");
        frame(true, {0, 0});
        ImGui::GetCurrentContext()->Time += .13;
        frame(true, {799, 639});
        frame(false, {900, 700});
        if (sample.marquee_active || !selected(sample, id) || sample.editor.revision() != revision)
            throw std::runtime_error("Default marquee failed selection/outside release or mutated document");
        if (!begin_marquee(sample, {0, 0}, {0, 0}, {800, 640}, false, false))
            throw std::runtime_error("Marquee toggle restart failed");
        frame(true, {0, 0});
        ImGui::GetCurrentContext()->Time += .13;
        frame(true, {799, 639});
        frame(false, {799, 639});
        if (selected(sample, id) || sample.editor.revision() != revision)
            throw std::runtime_error("Already selected marquee hit did not toggle off");
        sample.editor.select(id);
        build(sample);
        if (!begin_marquee(sample, {0, 0}, {0, 0}, {800, 640}, true, false))
            throw std::runtime_error("Pending marquee restart failed");
        frame(true, {0, 0});
        frame(true, {20, 20});
        if (sample.marquee_started)
            throw std::runtime_error("Marquee ignored activation delay");
        frame(false, {20, 20});
        if (!selected(sample, id))
            throw std::runtime_error("Unarmed Ctrl marquee changed selection");
    }
    for (int axis = 0; axis < 3; ++axis)
    {
        State sample;
        sample.active_right_tab = 8;
        const auto revision = sample.editor.revision();
        const auto initial = sample.trigger_designer.draft;
        ImVec2 base, end;
        Vec3 center = (initial.minimum + initial.maximum) * .5;
        double extent = std::max(32., dot(center - sample.camera.eye, sample.camera.forward()) * gizmo_depth_share);
        const Vec3 axes[] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
        if (!project(sample.camera, center, {0, 0}, {800, 640}, base) ||
            !project(sample.camera, center + axes[axis] * extent, {0, 0}, {800, 640}, end))
            throw std::runtime_error("Draft gizmo test axis was not visible");
        ImVec2 click{base.x + (end.x - base.x) * .75f, base.y + (end.y - base.y) * .75f};
        auto frame = [&](bool down, ImVec2 mouse, bool hovered) {
            draft_io.AddMousePosEvent(mouse.x, mouse.y);
            draft_io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
            ImGui::NewFrame();
            ImGui::SetNextWindowPos({0, 0});
            ImGui::SetNextWindowSize({800, 640});
            ImGui::Begin("Trigger draft movement fixture");
            trigger_draft_handles(sample, ImGui::GetWindowDrawList(), {0, 0}, {800, 640}, hovered);
            ImGui::End();
            ImGui::Render();
        };
        frame(false, click, true);
        frame(true, click, true);
        if (sample.trigger_drag_axis != axis)
            throw std::runtime_error("Trigger draft arrow did not capture its axis");
        ImVec2 moved{click.x + float((end.x - base.x) * 64 / extent), click.y + float((end.y - base.y) * 64 / extent)};
        frame(true, moved, true);
        auto delta = axes[axis] * 64;
        const auto &moved_draft = sample.trigger_designer.draft;
        if (length(moved_draft.minimum - (initial.minimum + delta)) > 1e-8 ||
            length(moved_draft.maximum - (initial.maximum + delta)) > 1e-8 || !sample.trigger_designer.dirty ||
            sample.editor.revision() != revision)
            throw std::runtime_error("Draft axis drag failed grid snapping, altered size, or modified the map");
        frame(false, moved, false);
        if (sample.trigger_drag_axis >= 0)
            throw std::runtime_error("Releasing outside the viewport left a draft axis captured");
        sample.trigger_drag_axis = axis;
        sample.trigger_drag_min = initial.minimum;
        sample.trigger_drag_max = initial.maximum;
        sample.trigger_drag_dirty = false;
        draft_io.AddKeyEvent(ImGuiKey_Escape, true);
        frame(false, moved, true);
        if (sample.trigger_drag_axis >= 0 || sample.trigger_designer.dirty ||
            length(sample.trigger_designer.draft.minimum - initial.minimum) > 1e-8)
            throw std::runtime_error("Esc did not cancel the trigger draft move");
        draft_io.AddKeyEvent(ImGuiKey_Escape, false);
        frame(false, moved, true);
    }
}
void cancel_map_editor_build()
{
    if (state)
        state->build_job.reset();
} // deleter cancels and joins; asset mutex not held
bool universal_close_later(HWND owner, std::function<CloseAnswer()> poll); // app/universal.cpp
bool map_editor_confirm_close(HWND owner)
{
    if (!state)
        return true;
    auto &s = *state;
    poll_save(s); // a save that just finished counts
    // A window that is hidden or minimized draws no frames, so the wait looks at the save itself. What was changed
    // while the file was written is asked about by the next try.
    const auto after_save = [owner] {
        return universal_close_later(owner, [] {
            if (!state)
                return CloseAnswer::Done;
            poll_save(*state);
            return state->save_job ? CloseAnswer::Waiting : state->save_failed ? CloseAnswer::Stopped : CloseAnswer::Done;
        });
    };
    if (s.save_job)
        return after_save();
    if (!s.editor.dirty() && !s.unsaved_import)
        return true;
    const int answer = rsr::dialogs::ask_unsaved(owner, L"The map has unsaved changes. Save them first?", L"ReBuild");
    if (answer == IDNO)
        return true;
    return answer == IDYES && save(s, false) && after_save();
}
void shutdown_map_editor()
{
    remember_open_view();
    loading_worker.stop();
    state.reset();
    loading_screen = LoadingScreen{};
    loading_screen_generation = 0;
    editor_font = nullptr;
    editor_font_context = nullptr;
}
const std::string &map_viewport_shader_source()
{
    static const std::string source = std::string(MapViewportShadow::receiver_hlsl()) + R"(
cbuffer Camera:register(b0){float4 eye;float4 right;float4 up;float4 forward;float4 projection;float4 preview;};
cbuffer Gizmo:register(b6){float4 transformX,transformY,transformZ,normalX,normalY,normalZ,pivotActive;};
)" + map::environment_lights::shader + R"(
cbuffer Effects:register(b3){float4 reflectionOptions;float4 postOptions;float4 gridOptions;float4 sunDirection;
float4 sunColor;float4 ambientSky;float4 ambientGround;};
cbuffer Material:register(b4){float4 baseTint;float4 emissiveTint;float4 materialOptions;float4 bmLayer0;
float4 bmLayer1;float4 uvRow0;float4 uvRow1;float4 detailRow0;float4 detailRow1;float4 detailXf0;float4 detailXf1;};
Texture2D detailMap:register(t23);Texture2D albedo2Map:register(t20);Texture2D layerBlendMap:register(t21);
Texture2D bakedLightmap:register(t22);
Texture2D albedoMap:register(t0);Texture2D normalMap:register(t1);Texture2D emissionMap:register(t2);
Texture2D glossMap:register(t3);SamplerState materialSampler:register(s0);
// Opacity multiply (material flags 8192): coverage = albedo.a * r, base t29, layers 1-3 t30-t32.
Texture2D opacityMap:register(t29),layer1Opacity:register(t30),layer2Opacity:register(t31),layer3Opacity:register(t32);
cbuffer Layer1:register(b7){float4 layer1Tint,layer1Emissive,layer1Options;};
cbuffer Layer2:register(b8){float4 layer2Tint,layer2Emissive,layer2Options;};
cbuffer Layer3:register(b9){float4 layer3Tint,layer3Emissive,layer3Options;};
Texture2D layer1Albedo:register(t8),layer1Normal:register(t9),layer1Emission:register(t10),layer1Gloss:register(t11);
Texture2D layer2Albedo:register(t12),layer2Normal:register(t13),layer2Emission:register(t14),layer2Gloss:register(t15);
Texture2D layer3Albedo:register(t16),layer3Normal:register(t17),layer3Emission:register(t18),layer3Gloss:register(t19);
SamplerState layer1Sampler:register(s3),layer2Sampler:register(s4),layer3Sampler:register(s5);
TextureCube<float4> reflectionCube:register(t4);SamplerState linearClamp:register(s1);
struct In{float3 position:POSITION;float3 color:COLOR;float selected:TEXCOORD0;float3 normal:NORMAL;float2 uv:TEXCOORD2;
float4 weights:TEXCOORD3;};
struct Out{float4 position:SV_POSITION;float3 color:COLOR;float3 normal:NORMAL;float3 world:TEXCOORD0;
float selected:TEXCOORD1;float2 uv:TEXCOORD2;float4 weights:TEXCOORD3;};
// right.w/up.w: temporal AA sub-pixel jitter in NDC (zero otherwise); it moves only clip xy, so depth stays exact.
float4 editorProject(float3 w){float3 p=w-eye.xyz;float z=dot(p,forward.xyz);
return float4(dot(p,right.xyz)*projection.x+right.w*z,dot(p,up.xyz)*projection.y+up.w*z,z*projection.z+projection.w,z);}
Out vs(In v){Out o;float3 local=v.position-pivotActive.xyz;
o.world=(pivotActive.w>0&&v.selected>0?pivotActive.xyz+float3(dot(transformX.xyz,local),dot(transformY.xyz,local),dot(
  transformZ.xyz,local)):v.position)+preview.xyz*v.selected;
o.position=editorProject(o.world);o.color=v.color;
o.normal=pivotActive.w>0&&v.selected>0&&dot(v.normal,v.normal)>1e-12?normalize(float3(dot(normalX.xyz,v.normal),dot(
  normalY.xyz,v.normal),dot(normalZ.xyz,v.normal))):v.normal;
o.selected=v.selected;o.uv=v.uv;o.weights=v.weights;return o;}
struct InstIn{float3 position:POSITION;float3 color:COLOR;float selected:TEXCOORD0;float3 normal:NORMAL;
float2 uv:TEXCOORD2;float4 weights:TEXCOORD3;float4 row0:TEXCOORD4;float4 row1:TEXCOORD5;float4 row2:TEXCOORD6;
float4 extra:TEXCOORD7;};
Out vsinstanced(InstIn i){In v;float4 p=float4(i.position,1);
v.position=float3(dot(i.row0,p),dot(i.row1,p),dot(i.row2,p));
float3 n=float3(dot(i.row0.xyz,i.normal),dot(i.row1.xyz,i.normal),dot(i.row2.xyz,i.normal));
v.normal=dot(n,n)>1e-12?normalize(n):n;v.color=i.color;v.selected=i.extra.x;v.uv=i.uv;v.weights=i.weights;return vs(v);}
struct LayerSample {float4 albedo;float3 normal,glow;float unlit,roughness,cutoff;};
LayerSample terrainLayer(Texture2D albedo,Texture2D normalMap,Texture2D emission,Texture2D gloss,Texture2D opacity,
  SamplerState sampling,float4 tint,float4 emissive,float4 options,Out v){
 LayerSample result;uint flags=(uint)options.x;
 result.albedo=(flags&1)?albedo.Sample(sampling,v.uv)*tint:float4(pow(saturate(v.color),2.2),1);
 if((flags&1)&&(flags&8192))result.albedo.a*=opacity.Sample(sampling,v.uv).r;
 result.normal=normalize(v.normal);
 if(flags&2){float2 xy=normalMap.Sample(sampling,v.uv).rg;if(options.z<.5)xy=xy*2-1;xy*=options.w;
 float3 local=options.z>1.5?normalMap.Sample(sampling,v.uv).rgb*2-1:float3(xy,sqrt(saturate(1-dot(xy,xy))));
 float3 p1=ddx(v.world),p2=ddy(v.world);float2 uv1=ddx(v.uv),uv2=ddy(v.uv);
 float3 tangent=p1*uv2.y-p2*uv1.y,bitangent=-p1*uv2.x+p2*uv1.x;
 float scale=rsqrt(max(max(dot(tangent,tangent),dot(bitangent,bitangent)),1e-12));
 result.normal=normalize(tangent*scale*local.x+bitangent*scale*local.y+result.normal*local.z);}
 result.unlit=(flags&16)?1:0;result.roughness=(flags&8)?1-saturate(gloss.Sample(sampling,v.uv).a):reflectionOptions.z;
 result.glow=(flags&4)?emission.Sample(sampling,v.uv).rgb*emissive.rgb:0;if(flags&32){
 float mask=(flags&64)?emission.Sample(sampling,v.uv).r:result.albedo.a;
 result.glow+=result.albedo.rgb*emissive.rgb*saturate(mask);}result.cutoff=max(0,options.y);return result;
}
// Selection overlay for game-shaded geometry (the game PS cannot apply the editor selection tint).
float4 selecthighlight(Out v):SV_Target{float s=saturate(v.selected);if(s<=0)discard;
return float4(pow(float3(.95,.58,.21),2.2),s*.35);}
// See-through faces of a volume (Canvas::draw_volume_fills): weights.x is their opacity, stronger while selected.
float4 volumefill(Out v):SV_Target{return float4(pow(saturate(v.color),2.2),saturate(v.weights.x*(1+saturate(v.selected))));}
float4 ps(Out v):SV_Target{
 // Material c_uv1 transform. Sub-1/64 scales address world units (world-projected rock/terrain materials): project from
 // world position on the dominant axis; larger scales tile the mesh UV.
 const float2 rawUv=v.uv;bool worldUv=false;
 if(dot(uvRow0.xy,uvRow0.xy)+dot(uvRow1.xy,uvRow1.xy)>0){float2 src=v.uv;
 if(max(abs(uvRow0.x)+abs(uvRow0.y),abs(uvRow1.x)+abs(uvRow1.y))<1.0/64&&dot(v.normal,v.normal)>1e-12){
 float3 axis=abs(normalize(v.normal));src=axis.z>=max(axis.x,axis.y)?v.world.xy:(axis.x>=axis.y?v.world.yz:v.world.xz);
 worldUv=true;}
 // Flags 16384: the game PS scales c_uv1Translate by c_gameTime (scroll velocity); preview.w = viewport time.
 float uvTime=((uint)materialOptions.x&16384)?preview.w:1;
 v.uv=float2(dot(src,uvRow0.xy)+uvRow0.z*uvTime,dot(src,uvRow1.xy)+uvRow1.z*uvTime);}
 // Wire lines have zero normals and stay unlit. Surface lighting is
 // evaluated per pixel, including normalization of interpolated terrain data.
 if(dot(v.normal,v.normal)<1e-12)return float4(lerp(pow(saturate(v.color),2.2),pow(float3(1,.72,.3),2.2),saturate(
   v.selected)*(1-saturate(rawUv.x))),1); // uv.x 1: a guide that keeps its color while selected
 float3 vertexColor=v.color,vertexTint=1;if(v.color.r>1.5){vertexColor=v.color-2;
 if(sunColor.w>.5)vertexTint=pow(saturate(vertexColor),2.2);}
 float3 normal=normalize(v.normal);uint flags=(uint)materialOptions.x;
 // Painted layers with their own materials bound (a resolved game blend binds none). Weights below 0 carry a
 // lightmap position.
 bool layered=dot(max(v.weights.yzw,0),1)>.00001&&((uint)layer1Options.x|(uint)layer2Options.x|(uint)layer3Options.x);
 float4 materialColor=float4(pow(saturate(vertexColor),2.2),1);
 if(flags&1)materialColor=albedoMap.Sample(materialSampler,v.uv)*baseTint*float4(vertexTint,1);
 if((flags&1)&&(flags&8192))materialColor.a*=opacityMap.Sample(materialSampler,v.uv).r;
 // Apex two-layer (_bm) materials: vertex alpha (weights.x) plus the layer-blend mask pick layer 1.
 if((flags&1)&&bmLayer1.w>.5){float4 c0=albedoMap.Sample(materialSampler,v.uv)*float4(bmLayer0.rgb,1);float2 uv2=v.uv;
 if(detailRow0.w>.5){float2 p=float2(v.world.x,-v.world.y);
 uv2=float2(dot(p,detailRow0.xy)+detailRow0.z,dot(p,detailRow1.xy)+detailRow1.z);}
 float4 c1=albedo2Map.Sample(materialSampler,uv2)*float4(bmLayer1.rgb,1);
 float mask=layerBlendMap.Sample(materialSampler,rawUv).r;
 // The weight of the game's two-layer shaders (c_layerBlendRamp): ramp 0 is exactly the vertex alpha.
 float w=saturate(bmLayer0.w*(mask-1)+v.weights.x*(1+bmLayer0.w));
 materialColor=lerp(c0,c1,w)*baseTint*float4(vertexTint,1);materialColor.a=1;}
 // Material detail texture: raw mesh UV, or the world-projected uv1 coordinates; overlay, neutral at mid-grey.
 if((flags&1)&&detailXf1.w>.5){float2 wp=float2(v.world.x,-v.world.y);float2 dsrc=detailXf1.w>3.5?rawUv:wp;
 float2 duv=detailXf1.w<1.5?rawUv:detailXf1.w<2.5?v.uv:float2(dot(dsrc,detailXf0.xy)+detailXf0.z,dot(dsrc,
   detailXf1.xy)+detailXf1.z);
 float3 d=detailMap.Sample(materialSampler,duv).rgb;float3 a=sqrt(saturate(materialColor.rgb));
 float3 r=d<.5?2*d*a:1-2*(1-d)*(1-a);materialColor.rgb=r*r;}
 if(flags&512)materialColor.rgb*=pow(saturate(vertexColor),2.2);
 // Nonlayered model vertices retain source COLOR0 alpha in weights.x; the
 // other three weights stay zero, so this never changes terrain layer mixing.
 if(flags&256)materialColor.a*=v.weights.x;
 if((flags&1)&&materialOptions.y>=0&&!layered)clip(materialColor.a-materialOptions.y);
 if(flags&2){float2 xy=normalMap.Sample(materialSampler,v.uv).rg;if(materialOptions.z<.5)xy=xy*2-1;
 xy*=materialOptions.w;
 float3 local=materialOptions.z>1.5?normalMap.Sample(materialSampler,v.uv).rgb*2-1:float3(xy,sqrt(saturate(1-dot(xy,
   xy))));
 float3 p1=ddx(v.world),p2=ddy(v.world);float2 uv1=ddx(v.uv),uv2=ddy(v.uv);
 float3 tangent=p1*uv2.y-p2*uv1.y,bitangent=-p1*uv2.x+p2*uv1.x;
 float frameScale=rsqrt(max(max(dot(tangent,tangent),dot(bitangent,bitangent)),1e-12));
 normal=normalize(tangent*frameScale*local.x+bitangent*frameScale*local.y+normal*local.z);}
 float unlitWeight=(flags&16)?1:0;
 float layerRoughness=(flags&8)?1-saturate(glossMap.Sample(materialSampler,v.uv).a):reflectionOptions.z;
 float3 layeredGlow=0;
 if(layered){float4 weights=max(v.weights,0);weights/=max(dot(weights,1),.00001);
 LayerSample a=terrainLayer(albedoMap,normalMap,emissionMap,glossMap,opacityMap,materialSampler,baseTint,emissiveTint,
   materialOptions,v),b=terrainLayer(layer1Albedo,layer1Normal,layer1Emission,layer1Gloss,layer1Opacity,layer1Sampler,layer1Tint,
   layer1Emissive,layer1Options,v),c=terrainLayer(layer2Albedo,layer2Normal,layer2Emission,layer2Gloss,layer2Opacity,layer2Sampler,
   layer2Tint,layer2Emissive,layer2Options,v),d=terrainLayer(layer3Albedo,layer3Normal,layer3Emission,layer3Gloss,
   layer3Opacity,layer3Sampler,layer3Tint,layer3Emissive,layer3Options,v);
 materialColor=a.albedo*weights.x+b.albedo*weights.y+c.albedo*weights.z+d.albedo*weights.w;
 normal=normalize(a.normal*weights.x+b.normal*weights.y+c.normal*weights.z+d.normal*weights.w);
 unlitWeight=dot(weights,float4(a.unlit,b.unlit,c.unlit,d.unlit));
 layerRoughness=dot(weights,float4(a.roughness,b.roughness,c.roughness,d.roughness));
 layeredGlow=a.glow*weights.x+b.glow*weights.y+c.glow*weights.z+d.glow*weights.w;
 clip(materialColor.a-dot(weights,float4(a.cutoff,b.cutoff,c.cutoff,d.cutoff)));}
 float sky=saturate(normal.z*.5+.5);float3 illumination;
 // Imported map light_environment: hemisphere ambient plus a hard sun term.
 if(sunDirection.w>.5){
 illumination=lerp(ambientGround.rgb,ambientSky.rgb,sky)+saturate(dot(normal,
   sunDirection.xyz))*sunColor.rgb*viewport_shadow(v.world,normal);
 }else{
 illumination=lerp(float3(.16,.18,.21),float3(.36,.40,.46),sky);
 float key=saturate((dot(normal,normalize(float3(-.45,-.65,1)))+.2)/1.2);
 float fill=saturate((dot(normal,normalize(float3(.6,.4,.35)))+.35)/1.35);
 illumination+=key*float3(.66,.62,.56)*viewport_shadow(v.world,normal)+fill*float3(.12,.17,.24);}
 // Imported baked lightmap (UV packed negative in weights.zw): sky and bounce light. The view is sRGB, so the sample
 // is linear RGB; alpha is the game's intensity byte A, light = rgb * (A + 1) / 64. ambientGround.w is the viewport's
 // lightmap brightness, the light of a full-alpha texel (255 / 64 is the game's own scale).
 // Apex lights the sun in real time, so the live sun term (with viewport shadows) is added on top.
 bool lightmapped=v.weights.z<-.5&&ambientGround.w>0;
 if(lightmapped){float4 baked=bakedLightmap.Sample(linearClamp,float2(-1-v.weights.z,-1-v.weights.w));
 illumination=baked.rgb*((baked.a*255.0+1.0)/255.0)*ambientGround.w;
 if(sunDirection.w>.5)illumination+=saturate(dot(normal,sunDirection.xyz))*sunColor.rgb*viewport_shadow(v.world,normal);
 }
 [loop]for(uint index=0;index<(lightmapped?0u:min(lightCount.x,32u));++index){
  float3 delta=lightPositions[index].xyz+preview.xyz*lightColors[index].w-v.world;
  float squared=max(dot(delta,delta),1e-8);
  float energy=(lightPositions[index].w/300.0)*saturate(dot(normal,delta*rsqrt(squared)))*localLightWeight(index,delta,
    squared);
  illumination+=lightColors[index].rgb*energy;
 }
 // Authoring swatches are display colors. Shade in linear space and map HDR
 // point-light energy back into display range instead of clipping it white.
 float3 albedo=lerp(gridOptions.z>.5&&gridOptions.z<1.5?float3(.5,.5,.5):materialColor.rgb,pow(float3(.95,.58,.21),2.2),
   saturate(v.selected)*(postOptions.z<.5?1:0)*.35);
 float3 linear_color=albedo*lerp(max(illumination,0),float3(1,1,1),unlitWeight);
 if(reflectionOptions.x>0){float3 viewDir=normalize(v.world-eye.xyz);
 float fresnel=.08+.92*pow(1-saturate(dot(-viewDir,normal)),5);
 linear_color+=reflectionCube.SampleLevel(linearClamp,reflect(viewDir,normal),
   layerRoughness*reflectionOptions.w).rgb*reflectionOptions.y*fresnel;
 }
 // Surface markers are evaluated on the visible surface itself, never a
 // coplanar second draw. Derivatives filter subpixel lines and fade a grid
 // that becomes too dense, without changing depth or captured reflections.
 if(gridOptions.x>.5){float3 axis=abs(normalize(v.normal));
 float2 plane=axis.z>=max(axis.x,axis.y)?v.world.xy:(axis.x>=axis.y?v.world.yz:v.world.xz);
 float2 uv=plane/max(gridOptions.y,.001);float2 footprint=max(fwidth(uv),1e-5);
 float2 distanceToLine=abs(frac(uv+.5)-.5);float2 coverage=1-smoothstep(float2(0,0),footprint,distanceToLine);
 float filtered=max(coverage.x,coverage.y)*(1-smoothstep(.15,.65,max(footprint.x,footprint.y)))*(1-smoothstep(
   gridOptions.y*128,gridOptions.y*512,length(v.world-eye.xyz)));
 linear_color=lerp(linear_color,linear_color*.35,filtered*.65);}
 if(layered)linear_color+=layeredGlow;else{if(flags&32){
 float mask=(flags&64)?emissionMap.Sample(materialSampler,v.uv).r:materialColor.a;
 linear_color=lerp(linear_color,materialColor.rgb*emissiveTint.rgb,saturate(mask));}
 if(flags&4)linear_color+=emissionMap.Sample(materialSampler,v.uv).rgb*emissiveTint.rgb;}
 if(flags&128)linear_color*=materialColor.a;if(gridOptions.z>1.5)linear_color=albedo;if(gridOptions.z>3.5){
 float s=abs(uvRow0.x)+abs(uvRow0.y);
 linear_color=s==0?float3(0,0,0):s<1.0/64?float3(0,1,0):s>1.01?float3(1,0,0):s<.99?float3(1,1,0):float3(0,0,1);
 linear_color*=(flags&1)?1:.25;}else if(gridOptions.z>2.5){float2 f=frac(v.uv);
 linear_color=float3(f,((uint(floor(v.uv.x*8))+uint(floor(v.uv.y*8)))&1)*.5);}
 return float4(linear_color,materialColor.a);
}
)" // a second literal: MSVC limits the length of one
                                      R"(
// Blend painting (map_blend_paint.inl), drawn over terrain at equal depth: the brush material inside the brush, and the
// layer amounts as colours.
cbuffer BlendOverlay:register(b13){float4 brushCentre,brushNormal,brushTangent,brushBitangent,brushOptions;
float4 amountColours[4];};
// Same distance and falloff as the brush itself (terrain_brush_reach, terrain_material_influence).
float brushInfluence(float3 world){float3 d=world-brushCentre.xyz;float3 a=float3(dot(d,brushTangent.xyz),
dot(d,brushBitangent.xyz),brushOptions.z>.5?0:dot(d,brushNormal.xyz));
float x=(brushBitangent.w>.5?max(max(abs(a.x),abs(a.y)),abs(a.z)):length(a))/brushCentre.w;
if(x>=1)return 0;uint falloff=(uint)brushTangent.w;if(x<=brushNormal.w||falloff==4)return 1;
float v=1-saturate((x-brushNormal.w)/(1-brushNormal.w));
return falloff==0?v*v*(3-2*v):falloff==2?v*v:falloff==3?sqrt(v):v;}
float4 blendghost(Out v):SV_Target{float cover=brushInfluence(v.world);if(cover<=0)discard;
v.weights=float4(1,0,0,0);v.selected=0;
// Later materials of a blend draw over this one: its alpha makes up for the share they take.
float share=saturate(brushOptions.x*cover/max(1-brushOptions.y*cover,1e-4));return float4(ps(v).rgb,share);}
float4 blendamounts(Out v):SV_Target{float4 w=max(v.weights,0);float sum=dot(w,1);w=sum>0?w/sum:float4(1,0,0,0);
float3 c=0;[unroll]for(uint i=0;i<4;++i)c+=pow(saturate(amountColours[i].rgb),2.2)*w[i];
float2 low=min(w.xz,w.yw),high=max(w.xz,w.yw);
float third=min(max(low.x,low.y),min(high.x,high.y));
if(third>1.0/255&&frac((v.position.x+v.position.y)/12)<.5)c*=.35;
float3 n=dot(v.normal,v.normal)>1e-12?normalize(v.normal):float3(0,0,1);return float4(c*(.55+.45*saturate(n.z)),.8);}
// Editor lines drawn after the temporal resolve are unjittered; they test against the jittered scene depth copy using
// the farthest depth of the 3x3 footprint (covers the <=0.5 px jitter), so they neither flicker nor ghost.
Texture2D<float> overlaySceneDepth:register(t24);
void overlayDepthClip(float4 position){uint w,h;overlaySceneDepth.GetDimensions(w,h);const int2 p=int2(position.xy);
const int2 last=int2(w,h)-1;float farthest=1;
[unroll]for(int y=-1;y<=1;++y)[unroll]for(int x=-1;x<=1;++x)farthest=min(farthest,overlaySceneDepth.Load(int3(clamp(
  p+int2(x,y),0,last),0)));
clip(position.z-farthest*(1-2e-4));}
float4 psoverlay(Out v):SV_Target{overlayDepthClip(v.position);return ps(v);}
)";
    return source;
}
std::span<const D3D11_INPUT_ELEMENT_DESC> map_viewport_vertex_layout()
{
    static_assert(sizeof(Vertex) == kMapViewportVertexFloats * 4);
    static const D3D11_INPUT_ELEMENT_DESC elements[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 28, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 2, DXGI_FORMAT_R32G32_FLOAT, 0, 40, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 3, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 48, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TANGENT", 0, DXGI_FORMAT_R16G16B16A16_SNORM, map::kNativeTangentSlot, 0, D3D11_INPUT_PER_VERTEX_DATA, 0}};
    return elements;
}
} // namespace rsr
