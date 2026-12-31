// Both rails scroll independently of their panel bodies.
// Each caller passes 1 glyph per tab.
void studio_rail(const char *id, const ui::PropTab *tabs, const SI *glyphs, int count, int &active,
                 const char *const *hints /* = nullptr */)
{
    const auto &m = ui::met();
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ui::tok().bg);
    const float width = studio_px(46);
    if (ImGui::BeginChild(id, {width, 0}, 0, ImGuiWindowFlags_NoScrollbar))
    {
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, studio_px(2)});
        ImGui::Dummy({0, m.space_xs});
        for (int i = 0; i < count; ++i)
        {
            ImGui::SetCursorPosX((width - m.button_h) * .5f);
            const std::string tip = hints ? std::string(tabs[i].tooltip) + "\n" + hints[i] : tabs[i].tooltip;
            if (studio_button(tabs[i].tooltip, "", glyphs[i], SS::Rail, i == active, m.button_h, tip.c_str(),
                              m.button_h))
                active = i;
            if (std::string_view(id) == "categories")
                RSR_TUT_CONTROL_N("rebuild.create.category.", tabs[i].tooltip);
            if (std::string_view(id) == "properties")
                RSR_TUT_CONTROL_N("rebuild.editor.properties.page.", tabs[i].tooltip);
            if (glyphs[i] == SI::None)
            {
                const auto a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
                ui::draw_icon(
                    ImGui::GetWindowDrawList(), tabs[i].icon, {(a.x + b.x) * .5f, (a.y + b.y) * .5f}, (b.y - a.y) * .5f,
                    ImGui::GetColorU32(i == active || ImGui::IsItemHovered() ? ImGuiCol_Text : ImGuiCol_TextDisabled));
            }
        }
        ImGui::PopStyleVar();
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::SameLine(0, m.space_s);
}
// Default size of a new shape (box, wedge, stairs, every primitive): a quarter of the view height where the camera
// looks (the surface at the view centre, else the ground plane), as the power-of-2 count of grid cells nearest to it,
// never under 1 cell. A new shape always reads at the current zoom and lands on the grid; it never takes the shape's
// own maximum.
double place_default_size(const State &s)
{
    const double grid = s.grid > 0 ? double(s.grid) : 1.;
    const Vec3 eye = s.camera.eye, forward = s.camera.forward();
    double distance = 0;
    if (const auto hit = pick_surface(s.geometry(), eye, forward, forward); hit.id)
        distance = length(hit.position - eye);
    else if (std::abs(forward.z) > 1e-8 && -eye.z / forward.z > 0)
        distance = -eye.z / forward.z;
    if (!(distance > 0) || !std::isfinite(distance))
        return s.cube; // nothing in view to measure against: the editor's new-brush size
    const double view_height = 2 * distance / std::max(double(s.camera.projection_scale), 1e-6),
                 cells = std::max(1., view_height * .25 / grid);
    return grid * std::exp2(std::round(std::log2(cells)));
}
// The primitives panel's shape as a placement payload: local to its pivot, grouped into its entity when asked.
bool primitive_payload(BrushPrimitiveOptions o, std::vector<Brush> &brushes, std::vector<Entity> &entities,
                       std::string &error)
{
    o.pivot = {};
    o.snap_pivot = false;
    BrushPrimitiveGeometry g;
    if (!make_brush_primitive(o, g, error))
        return false;
    brushes.clear();
    entities.clear();
    if (o.group_as_entity)
    {
        Entity e;
        e.set_property("classname", o.group_classname);
        e.brushes = std::move(g.brushes);
        entities.push_back(std::move(e));
    }
    else
        brushes = std::move(g.brushes);
    return true;
}
// Starts or refreshes the primitive hologram; refresh keeps its turn. Also rebuilds the last placed primitive.
void primitive_placement(State &s, bool start)
{
    std::vector<Brush> brushes;
    std::vector<Entity> entities;
    std::string error;
    if (!primitive_payload(s.primitives.options, brushes, entities, error))
    {
        s.status = error;
        return;
    }
    if (!start)
        place_rebuild_live(s, brushes, entities);
    if (start)
        begin_placement(s, std::move(brushes), std::move(entities), PlaceHologram::Primitive);
    else if (s.place.source == PlaceHologram::Primitive)
        update_placement(s, std::move(brushes), std::move(entities));
}
// Same footprint and height as a new box at this zoom; ring walls a quarter of the radius thick.
BrushPrimitiveOptions new_primitive(BrushPrimitiveKind kind, double unit)
{
    BrushPrimitiveOptions o;
    o.kind = kind;
    o.radius = unit * .5;
    o.height = unit;
    o.thickness = o.radius * .25;
    o.axis = kind == BrushPrimitiveKind::Arch ? BrushPrimitiveAxis::Y : BrushPrimitiveAxis::Z;
    o.end_angle = kind == BrushPrimitiveKind::Arch ? 180 : 90;
    return o;
}
void place_primitive(State &s, BrushPrimitiveOptions options)
{
    auto &o = s.primitives.options;
    o = std::move(options);
    o.material = s.material;
    o.pivot = s.camera.eye + s.camera.forward() * 256;
    o.grid = s.grid;
    s.primitives.dirty = true;
    primitive_placement(s, true);
}
// Settings of the curved shape on the cursor; the hologram follows every change.
void primitive_settings(State &s)
{
    namespace tk = tool_kit;
    auto &o = s.primitives.options;
    const double step = std::max(double(s.grid), 1.) / 8, any = (std::numeric_limits<float>::max)();
    const bool ring = o.kind == BrushPrimitiveKind::CurvedWall || o.kind == BrushPrimitiveKind::Arch;
    ImGui::SeparatorText("Dimensions");
    bool edited = tk::value("Radius", "##radius", o.radius, step, .01, any, "%.1f");
    if (o.kind == BrushPrimitiveKind::Cone)
        edited |= tk::value("Top radius", "##top", o.top_radius, step, 0, any, "%.1f", "0 ends in a point");
    edited |= tk::value(ring && o.axis != BrushPrimitiveAxis::Z ? "Depth" : "Height", "##height", o.height, step, .01,
                        any, "%.1f");
    if (ring)
    {
        edited |= tk::value("Thickness", "##thickness", o.thickness, step, .01, any, "%.1f");
        edited |= tk::value("Start angle", "##start", o.start_angle, 1, -any, any, "%.0f");
        edited |= tk::value("End angle", "##end", o.end_angle, 1, -any, any, "%.0f");
    }
    edited |= tk::count(ring ? "Segments" : "Sides", "##sides", o.segments, .2f, ring ? 1 : 3,
                        (std::numeric_limits<std::uint32_t>::max)(), "More of them make the curve smoother");
    static const char *const axes[] = {"X", "Y", "Z"};
    int axis = int(o.axis);
    rsr::ui::section_title("Points along");
    if (rsr::ui::segmented("##axis", &axis, axes, int(std::size(axes))))
    {
        o.axis = BrushPrimitiveAxis(axis);
        edited = true;
    }
    ImGui::SeparatorText("Material");
    tk::material_picker("shape-material", "Choose a material", s.material, tk::MaterialRole::World);
    if (o.material != s.material)
    {
        o.material = s.material;
        edited = true;
    }
    edited |= tk::toggle("One brush entity", o.group_as_entity, "Groups the brushes in 1 entity, so they stay together");
    if (o.group_as_entity)
    {
        ImGui::SetNextItemWidth(-1);
        edited |= ImGui::InputTextWithHint("##group", "Class name", &o.group_classname);
    }
    if (edited)
    {
        s.primitives.dirty = true;
        primitive_placement(s, false);
    }
}
constexpr int traversal_page = 8;
void place_page(State &s, int page)
{
    activate_authoring(s, AuthoringMode::None);
    s.authoring_page = page;
    focus_prop_tab(s, PropTab::Authoring);
}
void place_traversal(State &s)
{
    place_page(s, traversal_page);
}
// Place category that hosts the Models pane (index into draw_place_panel's categories).
constexpr int props_category = 2;
// Defined in map_editor_tutorial_create.inl (another translation unit of this namespace).
bool tutorial_wants_category(const char *name);
void tutorial_shows_category(const char *name);
void draw_place_panel(State &s, ID3D11Device *device)
{
    using I = ui::Icon;
    static constexpr ui::PropTab categories[] = {{I::Cube, "Geometry"}, {I::Target, "Entities"}, {I::Layers, "Props"},
                                                 {I::Sun, "Lighting"},  {I::Flag, "Spawns"},     {I::Cube, "Triggers"},
                                                 {I::Rope, "Ziplines"}, {I::Water, "Water"},     {I::Person, "NPCs"},
                                                 {I::Graph, "NavMesh"}, {I::Camera, "Sky"},      {I::Image, "Decals"},
                                                 {I::Graph, "Terrain"}, {I::File, "Scripts"},
                                                 {I::Layers, "Script props"}, {I::Rope, "Physics and movers"},
                                                 {I::Brush, "Paint"}};
    // primary: the tool its category switches to the moment the category is opened.
    struct Action
    {
        int group;
        const char *label;
        const char *about;
        void (*run)(State &);
        SI icon = SI::None;
        bool primary = false;
    };
    static const Action actions[] = {
        // One shared Presets browser (map_editor_presets_browser.inl) for brushes, models or both, shapes and buildings.
        {0, "Presets", "Saved and ready made presets of brushes, models or both",
         [](State &st) {
             brush_presets::open(st);
         },
         SI::Presets},
        {11, "Decal", "Sticks images onto surfaces. Pick a material, then click a surface",
         [](State &st) {
             activate_authoring(st, AuthoringMode::Decal);
             focus_prop_tab(st, PropTab::Authoring);
         },
         SI::None, true},
        {5, "Trigger volume", "Invisible volume that reacts to what touches it\nPick the trigger type in the panel",
         [](State &st) {
             activate_authoring(st, AuthoringMode::None);
             focus_prop_tab(st, PropTab::Triggers);
         },
         SI::None, true},
        {6, "Zipline", "Cable to ride. Click its start, then its end", [](State &st) { place_page(st, 1); }, SI::None, true},
        {2, "Presets", "Saved and ready made presets of models, brushes or both",
         [](State &st) {
             brush_presets::open(st);
         }},
        {2, "Jump pads and doors", "Presets for jump pads, doors, loot bins and loot vaults\nZiplines are on this page too",
         [](State &st) {
             place_page(st, traversal_page);
         }},
        {12, "Terrain brush", "Shapes and paints terrain where you drag",
         [](State &st) {
             activate_authoring(st, AuthoringMode::TerrainPaint);
             focus_prop_tab(st, PropTab::Authoring);
         },
         SI::Sculpt, true},
        {12, "Terrain tile", "Adds a ground sheet you can then sculpt", [](State &st) { add_terrain(st); }, SI::Layer},
        {7, "Water volume", "Box of water. Pick a water material, then drag on the ground\nThe build adds no water reflections",
         [](State &st) {
             activate_authoring(st, AuthoringMode::Water);
             focus_prop_tab(st, PropTab::Authoring);
         },
         SI::None, true},
        {1, "Audio entities", "Points that play sound. Set the sound in Properties",
         [](State &st) {
             place_page(st, 4);
         }},
        {1, "Particles", "Effects such as smoke or sparks\nPick one, then click where it plays. Its EFCT must be loaded when you build",
         [](State &st) {
             activate_authoring(st, AuthoringMode::Particles);
             focus_prop_tab(st, PropTab::Authoring);
         }},
        {2, "Bind brushes to func_brush", "Turns selected brushes into one func_brush entity\nScripts can move, hide and show it in game",
         [](State &st) {
             bind_prop_brushes(st);
         }},
        {2, "Vegetation", "Paints the models you pick as static props where you drag",
         [](State &st) {
             activate_authoring(st, AuthoringMode::Vegetation);
             focus_prop_tab(st, PropTab::Authoring);
         }},
        {8, "NPCs", "NPCs, spawn points, AI points and cover\nNPCs move on the NavMesh, so build with NavMesh on", [](State &st) { place_page(st, 3); }, SI::None, true},
        {9, "Generation", "Builds the NavMesh that NPCs walk on", [](State &st) { focus_prop_tab(st, PropTab::NavMesh); }, SI::None, true},
        {10, "Skybox", "Sets the sky around the map", [](State &st) { place_page(st, 2); }, SI::None, true},
        {movers_category, "Paths", "Routes that movers and NPCs follow",
         [](State &st) {
             place_page(st, path_tools::page);
         },
         SI::Path},
        {paint_category, "Paint materials", "Paints and blends materials on the selected terrain where you drag",
         [](State &st) {
             activate_authoring(st, AuthoringMode::None);
             st.material_paint_mode = true;
             focus_prop_tab(st, PropTab::Authoring);
         },
         SI::Paint, true},
    };
    auto &rt = layout_rt;
    int before = rt.place_category;
    // A tool rail click ends the tool in use and opens its own category and card.
    const auto ask = std::exchange(rt.place_request, {});
    if (ask.category)
    {
        for (int i = 0; i < int(std::size(categories)); ++i)
            if (std::string_view(categories[i].tooltip) == ask.category)
                rt.place_category = i;
        activate_authoring(s, AuthoringMode::None);
        rt.tool_tab = PropTab::Authoring;
    }
    if (rsr::ui::tutorial::g_live)
    {
        for (int i = 0; i < int(std::size(categories)); ++i)
            if (tutorial_wants_category(categories[i].tooltip))
                rt.place_category = i;
        tutorial_shows_category(categories[rt.place_category].tooltip);
    }
    static constexpr SI glyphs[] = {SI::Geometry, SI::Entity, SI::Prop, SI::Light, SI::None,  SI::Box,   SI::Zipline,
                                    SI::None,     SI::None,   SI::Nav,  SI::Sky,   SI::Decal, SI::Sculpt, SI::Comment, SI::Objects,
                                    SI::Move, SI::Paint};
    static_assert(std::size(glyphs) == std::size(categories));
    static_assert(paint_category + 1 == int(std::size(categories)));
    static constexpr const char *hints[] = {"Solid blocks and shapes that make up the world",
                                            "Things with behaviour, placed as points or volumes",
                                            "Models that decorate the map",
                                            "Lights, sun and probes",
                                            "Where players and others are meant to appear",
                                            "Invisible volumes that react to touch",
                                            "Cables to ride",
                                            "Water volumes",
                                            "Computer controlled characters",
                                            "Walkable paths for NPCs",
                                            "The sky around the map",
                                            "Images stuck onto surfaces",
                                            "Sculpted ground",
                                            "The map's own scripts, and entities that scripts use",
                                            "Models that scripts and players can move, open or use",
                                            "Things that move, turn or fall",
                                            "Paint and blend materials on terrain"};
    static_assert(std::size(hints) == std::size(categories));
    if (!tool_rail_shown())
        studio_rail("categories", categories, glyphs, int(std::size(categories)), rt.place_category, hints);
    // --ui-capture ReBuild: RUT_CAPTURE_PLACE=<category name> opens that Place category once, the same as its rail
    // button (case-insensitive match on the category names above).
    static bool capture_checked = false;
    if (!capture_checked)
    {
        capture_checked = true;
        if (wchar_t wanted[64]{}; rsr::env_setting_w(L"RUT_CAPTURE_PLACE", wanted, DWORD(std::size(wanted))))
            for (int i = 0; i < int(std::size(categories)); ++i)
                if (const std::string_view name = categories[i].tooltip;
                    std::equal(name.begin(), name.end(), wanted, wanted + wcslen(wanted),
                               [](char a, wchar_t b) { return towlower(wchar_t(a)) == towlower(b); }))
                    rt.place_category = i;
    }
    auto only_action = [&](int category) {
        int found = -1;
        for (std::size_t i = 0; i < std::size(actions); ++i)
            if (actions[i].group == category)
            {
                if (found >= 0)
                    return -1;
                found = int(i);
            }
        return found;
    };
    // The tool that was active before a Place tool took over; leaving the category gives it back.
    struct Prior
    {
        bool held = false;
        AuthoringMode mode{};
        int page = 0;
        bool paint = false;
        PropTab tab{};
        bool sculpt = false;
    };
    static Prior prior;
    // The tool the open card shows. The toolbar, menus, shortcuts and the viewport can arm another one at any time.
    auto armed_tool = [&] {
        return std::tuple(s.authoring, s.authoring_page, s.material_paint_mode, rt.tool_tab, s.sculpt_mode);
    };
    static decltype(armed_tool()) shown_tool;
    auto snapshot = [&] {
        return Prior{true, s.authoring, s.authoring_page, s.material_paint_mode, rt.tool_tab, s.sculpt_mode};
    };
    auto restore = [&] {
        if (!prior.held)
            return;
        activate_authoring(s, prior.mode);
        s.authoring_page = prior.page;
        s.material_paint_mode = prior.paint;
        rt.tool_tab = prior.tab;
        s.sculpt_mode = prior.sculpt;
        prior.held = false;
        rt.place_open = -1;
    };
    auto use = [&](std::size_t index) {
        const Prior before_use = snapshot();
        rt.tool_request = false;
        actions[index].run(s);
        if (rt.tool_request)
        {
            if (!prior.held)
                prior = before_use;
            rt.place_open = int(index);
            shown_tool = armed_tool();
        }
    };
    // A card never shows another card's tool: a tool armed elsewhere takes the top of the pane under its own title.
    if (rt.place_open >= 0 && armed_tool() != shown_tool)
    {
        prior.held = false;
        const bool armed = s.authoring != AuthoringMode::None || s.sculpt_mode || s.material_paint_mode ||
                           rt.tool_tab == PropTab::Triggers || rt.tool_tab == PropTab::NavMesh ||
                           (rt.tool_tab == PropTab::Tool && s.show_displacements && !s.show_primitives) ||
                           (rt.tool_tab == PropTab::Authoring && s.authoring_page);
        rt.place_open = armed ? -2 : -1;
    }
    if (before != rt.place_category || ask.category)
    {
        rt.place_filter[0] = 0;
        if (ask.category)
            prior.held = false; // already ended above
        restore();
        rt.place_open = -1;
        for (std::size_t i = 0; i < std::size(actions); ++i)
            if (actions[i].group == rt.place_category &&
                (ask.tool ? actions[i].label == std::string_view(ask.tool) : actions[i].primary))
            {
                use(i);
                break;
            }
    }
    // A tool armed elsewhere moves the pane to its own category and card, so no other category's list stays under it.
    const RailTool *home = tool_rail_armed(s);
    if (rt.place_open == -2 && home)
    {
        if (!prior.held)
        {
            prior = {};
            prior.held = true; // leaving the pane returns to Select
            prior.tab = PropTab::Authoring;
        }
        if (home->category && home->tool)
            for (std::size_t i = 0; i < std::size(actions); ++i)
                if (actions[i].label == std::string_view(home->tool) &&
                    categories[actions[i].group].tooltip == std::string_view(home->category))
                {
                    rt.place_category = actions[i].group;
                    rt.place_filter[0] = 0;
                    rt.place_open = int(i);
                    shown_tool = armed_tool();
                    break;
                }
    }
    rt.place_category_name = categories[rt.place_category].tooltip;
    // A rail row that is 1 tool of a larger category (Vegetation, Sound) or has no category (Paths) fills the pane.
    const bool alone = tool_rail_shown() && home && !home->main &&
                       (rt.place_open == -2 ? !home->category
                                            : rt.place_open >= 0 && home->tool &&
                                                  actions[rt.place_open].label == std::string_view(home->tool));
    // Settings come first (search, the open tool, the Models pane's placement settings), then what is picked from, all
    // in 1 scrolling region (scroll_pane): the pane has exactly 1 vertical scrollbar at any height.
    auto head = [&] {
        if (!rt.together && (rt.card || !shared_tools(map_layout::active_preset())))
        {
            studio_button("place-tab", "Place", SI::None, SS::Tab, true);
            if (ImGui::GetWindowContentRegionMax().x > studio_px(105))
                ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - ui::met().icon_button);
            studio_pin(MapPanel::Place, rt.card);
        }
        // Search stays inside the open category: a category never lists another one's items.
        ui::search_field("##search", rt.place_filter, sizeof(rt.place_filter),
                         place_ui::search_hint(s, categories[rt.place_category].tooltip));
        RSR_TUT_TEXT("rebuild.create.place.search", rt.place_filter, sizeof(rt.place_filter));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, studio_px(3)});
        // One line about what is armed, from the data of the entity classes it places.
        if (placing(s))
            for (const auto &e : s.place.entities)
                if (const auto about = rb_entity_description_s3(e.property("classname")); !about.empty())
                {
                    std::string line(about);
                    std::replace(line.begin(), line.end(), '\n', ' ');
                    ImGui::PushTextWrapPos(0);
                    ImGui::TextDisabled("%s", line.c_str());
                    ImGui::PopTextWrapPos();
                    break;
                }
        ImGui::PopStyleVar();
    };
    // The card lists are drawn tight; what opens inside them keeps the pane's own spacing.
    const ImVec2 spacing = ImGui::GetStyle().ItemSpacing;
    auto settings = [&] {
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, spacing);
        ImGui::Indent(studio_px(8));
        tool_body(s, device);
        // Controls inside the open card switch its tool themselves.
        shown_tool = armed_tool();
        ImGui::Unindent(studio_px(8));
        ImGui::PopStyleVar();
        if (!alone)
            ImGui::Separator();
    };
    auto pinned = [&] {
        if (alone)
        {
            settings();
            return;
        }
        head();
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, spacing);
        if (!place_ui::details_shown(s) && !place_ui::shape_settings(s))
            placement_entity_keys(s, device);
        ImGui::PopStyleVar();
        if (rt.place_open == -2)
        {
            bool close = false;
            // Blend painting has its own title row.
            if (s.material_paint_mode)
                blend_paint::offer_close();
            else
            {
                rsr::ui::section_title(tool_title(s));
                ImGui::SameLine(ImGui::GetContentRegionMax().x - ui::met().icon_button);
                close = ui::icon_button("##close-tool", ui::Icon::Close, "Close");
            }
            if (close)
            {
                restore();
                rt.place_open = -1;
            }
            settings();
            if (blend_paint::close_asked())
            {
                restore();
                rt.place_open = -1;
            }
        }
        if (rt.place_category == props_category)
        {
            // The Models pane's source, type, size and model settings; its grid is the pick list below.
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, spacing);
            model_browser_settings(s, device);
            ImGui::PopStyleVar();
        }
        if (rt.place_category == scripts_category)
        {
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, spacing);
            place_map_scripts(s);
            ImGui::PopStyleVar();
        }
    };
    auto picks = [&] {
        if (alone)
            return;
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, studio_px(3)});
        int group = -1;
        // Props: the model grid is the point of the pane, so its other tools fold away above it. A search or an open
        // tool shows them.
        bool tools = true;
        if (rt.place_category == props_category)
        {
            const bool in_use = rt.place_open >= 0 && actions[rt.place_open].group == props_category;
            tools = ui::section_header("Prop tools and presets", -1, false) || *rt.place_filter || in_use;
        }
        bool tiles = false;
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, spacing);
        const bool lists = place_ui::pane(s, categories[rt.place_category].tooltip, rt.place_filter,
                                          device, tiles);
        ImGui::PopStyleVar();
        if (!lists)
        {
            ImGui::PopStyleVar();
            return;
        }
        std::vector<std::size_t> cards;
        for (std::size_t index = 0; tools && index < std::size(actions); ++index)
            if (actions[index].group == rt.place_category &&
                (!*rt.place_filter || ImStristr(actions[index].label, nullptr, rt.place_filter, nullptr)))
                cards.push_back(index);
        if (!cards.empty())
        {
            group = rt.place_category;
            if (before != rt.place_category)
                ImGui::SetScrollY(0);
            if (group != props_category && (rt.card || !tool_rail_shown())) // the pane header names it
            {
                ui::push_font_title();
                ImGui::TextUnformatted(categories[group].tooltip);
                ui::pop_font();
            }
        }
        const auto glyph_of = [&](std::size_t index) {
            const auto &item = actions[index];
            return item.icon != SI::None                       ? item.icon
                   : item.label == std::string_view("Zipline") ? SI::Zipline
                                                               : glyphs[item.group];
        };
        const auto card_clicked = [&](std::size_t index) {
            const bool open = rt.place_open == int(index);
            if (open)
                restore();
            rt.place_open = -1;
            if (!open)
                use(index);
        };
        const auto card_drag = [&](std::size_t index) {
            RSR_TUT_CONTROL_N("rebuild.create.card.", actions[index].label);
            place_drag_source(s, actions[index].label, [&, index] {
                rt.place_open = -1;
                use(index);
            });
        };
        const bool sole = cards.size() == 1 && rt.place_open == int(cards.front()) && !*rt.place_filter &&
                          only_action(rt.place_category) == rt.place_open;
        if (rt.place_category == props_category)
            // Its other tools are compact so the Models pane below keeps the room.
            for (const auto index : cards)
            {
                if (studio_button(actions[index].label, actions[index].label, glyph_of(index), SS::Card,
                                  rt.place_open == int(index), ImGui::GetContentRegionAvail().x, actions[index].about,
                                  ImGui::GetFrameHeight()))
                    card_clicked(index);
                card_drag(index);
                if (rt.place_open == int(index))
                    settings();
            }
        else if (sole)
            settings();
        else if (!cards.empty())
        {
            int clicked_card = -1;
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, spacing);
            place_ui::grid(
                "cards", 2, cards.size(),
                [&](std::size_t i) { return place_ui::GridCell{actions[cards[i]].label, actions[cards[i]].about}; },
                [&](std::size_t i) { return rt.place_open == int(cards[i]); },
                [&](std::size_t i, ImVec2 lo, ImVec2 hi) {
                    studio_icon(glyph_of(cards[i]), {(lo.x + hi.x) * .5f, (lo.y + hi.y) * .5f},
                                std::min(hi.x - lo.x, hi.y - lo.y) * .5f, ui::tok().text);
                },
                [&](std::size_t i, bool clicked) {
                    if (clicked)
                        clicked_card = int(cards[i]);
                    card_drag(cards[i]);
                });
            ImGui::PopStyleVar();
            if (clicked_card >= 0)
                card_clicked(std::size_t(clicked_card));
            if (rt.place_open >= 0 && actions[rt.place_open].group == rt.place_category)
                settings();
        }
        const bool quick =
            tools && quick_presets_ui::draw(s, std::string_view(categories[rt.place_category].tooltip),
                                            rt.place_filter, device);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, spacing);
        const bool palette = place_ui::class_tiles(s, rt.place_category, rt.place_filter, device);
        if ((rt.place_category == 1 || rt.place_category == scripts_category) && !*rt.place_filter)
            place_class_by_name(s);
        ImGui::PopStyleVar();
        if (rt.place_category == props_category)
        {
            // The model grid (or the map RPak pool): the same list as Content > Models.
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, spacing);
            model_browser_list(s, device);
            ImGui::PopStyleVar();
        }
        else if (!palette && group < 0 && !quick && !tiles)
            ImGui::TextDisabled("No matches");
        ImGui::PopStyleVar();
        if (rt.place_category == 4)
            draw_spawn_markers(s, device);
    };
    scroll_pane("place-list", pinned, picks);
}
