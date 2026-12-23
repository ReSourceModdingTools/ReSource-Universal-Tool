// Included at the end of map_editor_annotations.inl. What the create and build tutorials (tutorials/tut_rebuild_create.cpp)
// observe and ask for. tutorial_create_frame runs from toolbar() every frame, only while a tutorial is live.
// Document edits run on the tutorial's own example map only; nothing here writes a file or starts a build.
void end_placement(State &s);
namespace brush_presets
{
void open(State &s, int kind);
bool active(const State &s);
}
namespace skybox_wf
{
void create_camera(State &s);
}
// Place category the panel opens on its next draw, the same as its rail button (arms the category's own tool).
std::string tutorial_place_category;
std::string tutorial_place_shown;
bool tutorial_wants_category(const char *name)
{
    if (tutorial_place_category != name)
        return false;
    tutorial_place_category.clear();
    return true;
}
void tutorial_shows_category(const char *name)
{
    if (tutorial_place_shown != name)
        tutorial_place_shown = name;
}

struct TutorialCreate
{
    bool layout_saved{}, build_saved{}, busy{}, had_result{};
    std::string pending_tool; // Place tool armed once its category is open
    std::uint64_t generation{}, revision{};
    std::size_t brushes{}, entities{}, terrains{}, notes{}, scripts{};
};
TutorialCreate tutorial_create;

void tutorial_keep_layout()
{
    auto &c = tutorial_create;
    if (c.layout_saved)
        return;
    c.layout_saved = true;
    auto &rt = layout_rt;
    const auto &build = map_build_settings();
    // 1 closure for layout and build settings: the engine keeps only the first one of a request.
    ui::tutorial::on_exit([arrangement = rt.arrangement, hidden = rt.slot_hidden, hide_all = rt.hide_all,
                           expanded = rt.expanded, prop = rt.prop_tab, content = rt.content_tab, drawer = rt.drawer,
                           pane = build_tools::pane_tab, name = build.name, output = build.output,
                           make_mod = build.make_mod, lit = build.bake_lighting] {
        auto &now = layout_rt;
        if (tutorial_create.build_saved)
        {
            auto &set = map_build_settings();
            set.name = name;
            set.output = output;
            set.make_mod = make_mod;
            set.bake_lighting = lit;
            build_tools::pane_tab = pane;
        }
        tutorial_create.build_saved = false;
        tutorial_create.layout_saved = false;
        tutorial_create.pending_tool.clear();
        tutorial_place_category.clear();
        if (now.arrangement != arrangement || now.expanded != expanded)
            now.rebuild_dock = true;
        now.arrangement = arrangement;
        now.slot_hidden = hidden;
        now.hide_all = hide_all;
        now.expanded = expanded;
        now.prop_tab = prop;
        now.content_tab = now.content_request = content;
        now.drawer = drawer;
        now.place_filter[0] = 0;
    });
}
// Free point in front of the camera, on the surface it looks at.
Vec3 tutorial_point(const State &s)
{
    const Vec3 eye = s.camera.eye, forward = s.camera.forward();
    if (const auto hit = pick_surface(s.geometry(), eye, forward, forward); hit.id)
        return hit.position;
    return eye + forward * double(s.cube) * 2.;
}
ObjectId tutorial_last_brush(const State &s)
{
    const auto &entities = s.editor.document().entities;
    return entities.empty() || entities.front().brushes.empty() ? ObjectId{} : entities.front().brushes.back().id;
}
void tutorial_select(State &s, ObjectId id)
{
    if (id)
        s.editor.select(id);
    else
        s.editor.clear_selection();
    selection_changed(s);
}
const Brush *tutorial_brush(State &s)
{
    const auto &ids = s.editor.selection();
    if (const Brush *b = ids.size() == 1 ? find_brush(s, ids.front()) : nullptr)
        return b;
    tutorial_select(s, tutorial_last_brush(s));
    return s.editor.selection().empty() ? nullptr : find_brush(s, s.editor.selection().front());
}
void tutorial_select_face(State &s)
{
    const Brush *b = tutorial_brush(s);
    if (!b || b->faces.empty())
        return;
    const FaceRef face{b->id, 0};
    s.edit_ops.faces.assign(1, face);
    s.face_uv = b->faces.front().uv;
    s.selected_face = face;
    s.face_revision = s.editor.revision();
}
void tutorial_add(State &s, std::string_view what)
{
    std::string error;
    ObjectId id{};
    const Vec3 at = tutorial_point(s);
    const double half = double(s.cube) * .5;
    if (what == "note")
    {
        annotation_pin(s, at, at, {});
        return;
    }
    if (what == "script")
    {
        namespace ms = rsr::map::map_scripts;
        auto next = s.editor.document().scripts;
        for (auto realm : ms::realms)
            if (std::none_of(next.begin(), next.end(), [&](const auto &m) { return m.level && m.realm == realm; }))
            {
                next.push_back(ms::level_template(realm));
                if (!s.editor.set_scripts(std::move(next), error) && !error.empty())
                    s.status = error;
                return;
            }
        return;
    }
    if (what == "sky")
    {
        skybox_wf::create_camera(s);
        return;
    }
    end_placement(s);
    if (what == "box")
        id = s.editor.add_box({at.x - half, at.y - half, at.z}, {at.x + half, at.y + half, at.z + half * 2}, s.material);
    else if (what == "cylinder")
    {
        BrushPrimitiveOptions o;
        o.kind = BrushPrimitiveKind::Cylinder;
        o.pivot = at;
        o.radius = half;
        o.height = half * 2;
        o.grid = s.grid;
        o.material = s.material;
        std::vector<ObjectId> created;
        if (apply_brush_primitive(s.editor, o, created, error) && !created.empty())
            id = created.front();
    }
    else if (what == "terrain")
    {
        auto mesh =
            make_flat_terrain_grid(unsigned(s.terrain_cells), unsigned(s.terrain_cells), s.terrain_spacing, s.material);
        mesh.uv_projection.emplace();
        for (auto &v : mesh.vertices)
            v.position = {v.position.x + at.x, v.position.y + at.y, v.position.z + at.z};
        id = s.editor.add_terrain(std::move(mesh), error);
    }
    else if (what == "trigger")
    {
        TriggerDraft d;
        d.minimum = {at.x - half, at.y - half, at.z};
        d.maximum = {at.x + half, at.y + half, at.z + half * 2};
        place_trigger_draft(s.editor, d, id, error);
    }
    else if (what == "zipline")
    {
        ZiplineDraft d;
        d.start = {at.x - half * 2, at.y, at.z + half};
        d.end = {at.x + half * 2, at.y, at.z + half};
        ObjectId end{};
        place_zipline(s.editor, d, id, end, error);
    }
    else if (what == "npc_point")
    {
        const auto &groups = gameplay_tools::npc_tiles();
        if (!groups.empty() && !groups.back().entries.empty())
            id = s.editor.add_point_entity(std::string(groups.back().entries.front().classname), at);
    }
    else
        id = s.editor.add_point_entity(std::string(what), at);
    if (!error.empty())
        s.status = error;
    if (!id)
        return;
    s.editor.select(id);
    changed(s);
}
void tutorial_change(State &s, std::string_view what)
{
    std::string error;
    const auto &doc = s.editor.document();
    if (what == "size")
    {
        Vec3 low{}, high{};
        if (tutorial_brush(s) && selection_extent(s.editor, s.editor.selection(), low, high))
        {
            Vec3 top = high;
            top.z += s.grid > 0 ? double(s.grid) : 1.;
            resize_selection(s.editor, low, high, low, top, error);
        }
    }
    else if (what == "material")
    {
        if (tutorial_brush(s))
        {
            s.editor.assign_material(s.material);
            RSR_TUT_EVENT("rebuild.create.material_applied");
        }
    }
    else if (what == "uv" || what == "push")
    {
        if (!s.selected_face)
            tutorial_select_face(s);
        if (!s.selected_face)
            return;
        const FaceRef face = *s.selected_face;
        if (what == "push")
            offset_brush_face(s.editor, face, s.editor.revision(), s.grid > 0 ? double(s.grid) : 1., error);
        else
            edit_faces_uv(s.editor, {face}, s.editor.revision(), [](UVProjection &uv) { uv.rotation += 45; }, error);
        s.face_revision = s.editor.revision();
    }
    else if (what == "key")
    {
        const auto &ids = s.editor.selection();
        ObjectId id{};
        for (std::size_t i = 1; i < doc.entities.size(); ++i)
            if (!id || (ids.size() == 1 && ids.front() == doc.entities[i].id))
                id = doc.entities[i].id;
        if (id)
            s.editor.set_entity_property(id, "targetname", "tutorial_example");
    }
    else if (what == "terrain")
    {
        if (doc.terrains.empty() || doc.terrains.back().vertices.empty())
            return;
        const auto &mesh = doc.terrains.back();
        TerrainPoint low = mesh.vertices.front().position, high = low;
        for (const auto &v : mesh.vertices)
        {
            low = {std::min(low.x, v.position.x), std::min(low.y, v.position.y), std::min(low.z, v.position.z)};
            high = {std::max(high.x, v.position.x), std::max(high.y, v.position.y), std::max(high.z, v.position.z)};
        }
        TerrainBrushOptions o;
        o.center = {(low.x + high.x) * .5, (low.y + high.y) * .5, (low.z + high.z) * .5};
        o.radius = std::max(high.x - low.x, high.y - low.y) * .25;
        o.strength = o.radius;
        o.seconds = 1;
        s.editor.terrain_brush(mesh.id, o, error);
    }
    else if (what == "note")
    {
        auto notes = doc.annotations;
        if (notes.empty())
            return;
        notes.back().text = "Check this corner";
        annotation_commit(s, std::move(notes), nullptr);
        return;
    }
    if (!error.empty())
        s.status = error;
    changed(s);
}
void tutorial_tool(State &s, std::string_view action)
{
    for (const auto &t : tool_registry())
        if (action == "sculpt" ? t.strip == ToolDef::Terrain && t.active : t.action == action)
        {
            if (!t.active || !t.active(s))
                invoke_tool(s, t);
            return;
        }
}
void tutorial_place_tool(State &s, std::string_view tool)
{
    if (tool == "presets" || tool == "shape")
    {
        const bool shape = tool == "shape";
        if (!brush_presets::active(s) || (shape && !s.presets.editing))
            brush_presets::open(s, shape ? int(brush_presets::Room) : -1);
        return;
    }
    if (tool == "game_assets")
    {
        activate_authoring(s, AuthoringMode::None);
        s.authoring_page = preset_pool::page;
    }
    else if (const auto mode = tool == "vegetation" ? AuthoringMode::Vegetation : AuthoringMode::Particles;
             s.authoring != mode)
        activate_authoring(s, mode);
    focus_prop_tab(s, PropTab::Authoring);
}
void tutorial_example_output(bool mod)
{
    auto &c = tutorial_create;
    auto &set = map_build_settings();
    c.build_saved = true;
    std::error_code ec;
    const auto folder = ui::tutorial::workspace() / "rebuild" / "out";
    std::filesystem::create_directories(folder, ec);
    set.output = folder;
    set.name = "mp_tutorial_room";
    set.make_mod = mod;
}

void tutorial_create_frame(State &s)
{
    auto &c = tutorial_create;
    auto &rt = layout_rt;
    const bool example = ui::tutorial::in_workspace(s.path);

    // ---- requests: views and selections
    if (const char *panel = RSR_TUT_REQUEST("rebuild.create.show"))
    {
        tutorial_keep_layout();
        const std::string_view name = panel;
        focus_panel(s, name == "place"     ? MapPanel::Place
                       : name == "content" ? MapPanel::Content
                       : name == "build"   ? MapPanel::Build
                                           : MapPanel::Properties);
    }
    if (const char *tab = RSR_TUT_REQUEST("rebuild.create.show_properties"))
    {
        tutorial_keep_layout();
        const std::string_view name = tab;
        focus_prop_tab(s, name == "Surface"    ? PropTab::Surface
                          : name == "Lighting" ? PropTab::Lighting
                          : name == "Notes"    ? PropTab::Notes
                                               : PropTab::Object);
    }
    if (const char *tab = RSR_TUT_REQUEST("rebuild.create.show_content"))
    {
        tutorial_keep_layout();
        const std::string_view name = tab;
        focus_prop_tab(s, name == "Materials" ? PropTab::Material
                          : name == "Models"  ? PropTab::Models
                                              : PropTab::Assets);
    }
    auto open_category = [&](const char *name) {
        tutorial_keep_layout();
        focus_panel(s, MapPanel::Place);
        if (tutorial_place_shown != name)
            tutorial_place_category = name;
    };
    if (const char *name = RSR_TUT_REQUEST("rebuild.create.show_category"))
        open_category(name);
    if (const char *kind = RSR_TUT_REQUEST("rebuild.create.show_presets"))
    {
        open_category("Geometry");
        c.pending_tool = *kind ? kind : "presets";
    }
    if (const char *tool = RSR_TUT_REQUEST("rebuild.create.show_tool"))
    {
        open_category(std::string_view(tool) == "particles" ? "Entities" : "Props");
        c.pending_tool = tool;
    }
    if (!c.pending_tool.empty() && tutorial_place_category.empty())
        tutorial_place_tool(s, std::exchange(c.pending_tool, {}));
    if (RSR_TUT_DO("rebuild.create.clear_search"))
        rt.place_filter[0] = 0;
    if (const char *action = RSR_TUT_REQUEST("rebuild.create.use_tool"))
        tutorial_tool(s, action);
    if (const char *what = RSR_TUT_REQUEST("rebuild.create.select"))
    {
        const std::string_view name = what;
        if (name == "face")
            tutorial_select_face(s);
        else
            tutorial_select(s, name == "brush" ? tutorial_last_brush(s) : ObjectId{});
    }

    // ---- requests: edits, on the example map only
    if (const char *what = RSR_TUT_REQUEST("rebuild.create.add"); what && example)
        tutorial_add(s, what);
    if (const char *what = RSR_TUT_REQUEST("rebuild.create.change"); what && example)
        tutorial_change(s, what);

    // ---- requests: build settings, in memory and restored on exit
    if (const char *target = RSR_TUT_REQUEST("rebuild.build.use_example_output"))
    {
        tutorial_keep_layout();
        tutorial_example_output(std::string_view(target) == "mod");
        build_tools::pane_tab = 0;
        focus_panel(s, MapPanel::Build);
    }
    if (const char *value = RSR_TUT_REQUEST("rebuild.build.set"); value && c.build_saved)
    {
        const std::string_view name = value;
        if (name == "unlit")
            map_build_settings().bake_lighting = false;
        else
            map_build_settings().make_mod = name == "mod";
    }
    if (const char *tab = RSR_TUT_REQUEST("rebuild.build.show_tab"))
    {
        tutorial_keep_layout();
        build_tools::pane_tab = std::string_view(tab) == "Test" ? 1 : 0;
        focus_panel(s, MapPanel::Build);
    }

    // ---- state
    const auto &doc = s.editor.document();
    const auto &selection = s.editor.selection();
    RSR_TUT_STATE("rebuild.create.example_open", example);
    RSR_TUT_STATE("rebuild.create.placing", placing(s));
    RSR_TUT_STATE("rebuild.create.nothing_selected", selection.empty());
    RSR_TUT_STATE("rebuild.create.brush_selected", selection.size() == 1 && find_brush(s, selection.front()));
    RSR_TUT_STATE("rebuild.create.face_selected", s.selected_face.has_value());
    RSR_TUT_STATE("rebuild.create.has_sky", std::any_of(doc.entities.begin(), doc.entities.end(), [](const Entity &e) {
                      return e.property("classname") == "sky_camera";
                  }));
    const ToolDef *tool = active_tool(s);
    const std::string_view action = tool ? std::string_view(tool->action) : std::string_view{};
    RSR_TUT_STATE("rebuild.create.tool_select", action == "tool.select");
    RSR_TUT_STATE("rebuild.create.tool_move", action == "tool.move");
    RSR_TUT_STATE("rebuild.create.tool_rotate", action == "tool.rotate");
    RSR_TUT_STATE("rebuild.create.tool_scale", action == "tool.scale");
    RSR_TUT_STATE("rebuild.create.tool_measure", action == "tool.measure");
    RSR_TUT_STATE("rebuild.create.tool_annotate", action == "tool.annotate");
    RSR_TUT_STATE("rebuild.create.tool_clip", action == "tool.clip");
    RSR_TUT_STATE("rebuild.create.tool_faces", action == "tool.faces");
    RSR_TUT_STATE("rebuild.create.tool_paint", action == "tool.paint");
    RSR_TUT_STATE("rebuild.create.tool_sculpt", s.sculpt_mode);
    const std::string_view shown = tutorial_place_shown;
    RSR_TUT_STATE("rebuild.create.category_geometry", shown == "Geometry");
    RSR_TUT_STATE("rebuild.create.category_entities", shown == "Entities");
    RSR_TUT_STATE("rebuild.create.category_props", shown == "Props");
    RSR_TUT_STATE("rebuild.create.category_lighting", shown == "Lighting");
    RSR_TUT_STATE("rebuild.create.category_spawns", shown == "Spawns");
    RSR_TUT_STATE("rebuild.create.category_triggers", shown == "Triggers");
    RSR_TUT_STATE("rebuild.create.category_ziplines", shown == "Ziplines");
    RSR_TUT_STATE("rebuild.create.category_water", shown == "Water");
    RSR_TUT_STATE("rebuild.create.category_npcs", shown == "NPCs");
    RSR_TUT_STATE("rebuild.create.category_navmesh", shown == "NavMesh");
    RSR_TUT_STATE("rebuild.create.category_sky", shown == "Sky");
    RSR_TUT_STATE("rebuild.create.category_decals", shown == "Decals");
    RSR_TUT_STATE("rebuild.create.category_terrain", shown == "Terrain");
    RSR_TUT_STATE("rebuild.create.category_paint", shown == "Paint");
    RSR_TUT_STATE("rebuild.create.presets_open", brush_presets::active(s));
    RSR_TUT_STATE("rebuild.create.shape_open", brush_presets::active(s) && s.presets.editing);
    RSR_TUT_STATE("rebuild.create.searching_start", std::string_view(rt.place_filter) == "info_player_start");
    RSR_TUT_STATE("rebuild.create.search_empty", !rt.place_filter[0]);
    RSR_TUT_STATE("rebuild.create.properties_material", rt.prop_tab == PropTab::Material);
    RSR_TUT_STATE("rebuild.create.properties_notes", rt.prop_tab == PropTab::Notes);

    // ---- what changed in the document. A drag counts once, when the mouse is released.
    std::size_t brushes = 0;
    for (const auto &e : doc.entities)
        brushes += e.brushes.size();
    const bool reloaded = c.generation != s.editor.load_generation();
    if (reloaded || !ImGui::IsMouseDown(ImGuiMouseButton_Left))
    {
        if (!reloaded)
        {
            if (brushes > c.brushes)
                RSR_TUT_EVENT("rebuild.create.brush_added");
            if (doc.entities.size() > c.entities)
                RSR_TUT_EVENT("rebuild.create.entity_added");
            if (doc.terrains.size() > c.terrains)
                RSR_TUT_EVENT("rebuild.create.terrain_added");
            if (doc.annotations.size() > c.notes)
                RSR_TUT_EVENT("rebuild.create.note_added");
            if (doc.scripts.size() > c.scripts)
                RSR_TUT_EVENT("rebuild.create.script_added");
            if (s.editor.revision() != c.revision)
                RSR_TUT_EVENT("rebuild.create.map_edited");
        }
        c.generation = s.editor.load_generation();
        c.revision = s.editor.revision();
        c.brushes = brushes;
        c.entities = doc.entities.size();
        c.terrains = doc.terrains.size();
        c.notes = doc.annotations.size();
        c.scripts = doc.scripts.size();
    }

    // ---- building
    const auto &set = map_build_settings();
    const auto build = map_build_status();
    const auto nav = map_navmesh_preview();
    // A build that stops on its first check may never be seen running: a new result counts as started too.
    if ((build.busy && !c.busy) || (!build.busy && build.has_result && !c.had_result))
        RSR_TUT_EVENT("rebuild.build.started");
    c.busy = build.busy;
    c.had_result = build.has_result;
    RSR_TUT_STATE("rebuild.build.idle", !build.busy);
    RSR_TUT_STATE("rebuild.build.target_map", !set.make_mod);
    RSR_TUT_STATE("rebuild.build.target_mod", set.make_mod);
    RSR_TUT_STATE("rebuild.build.lighting_unlit", !set.bake_lighting);
    RSR_TUT_STATE("rebuild.build.tab_test", build_tools::pane_tab == 1);
    RSR_TUT_STATE("rebuild.build.navmesh_ready",
                  !nav.busy && nav.succeeded && nav.source_revision == s.editor.revision());
}
