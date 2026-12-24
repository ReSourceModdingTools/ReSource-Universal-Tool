// ReBuild tool registry. The viewport tool strip, the keymap dispatch and the command palette all read this
// one table: keymap action (bindings in engine/keybindings.cpp), icon, name, 1-line description, HUD usage line
// and handler. Also the tools that had no working viewport behaviour: face select, material paint, clip.
// Included inside map_editor.cpp's anonymous namespace after map_editor_edit_ops.inl.
struct ToolDef
{
    std::string action; // keymap action without "rebuild."; also the palette id
    StudioIcon icon = StudioIcon::None;
    ui::Icon palette_icon = ui::Icon::Wrench;
    std::string name, description;
    std::function<std::string(State &)> usage; // HUD line while the tool is active
    std::function<bool(const State &)> active; // empty: one-shot action
    std::function<void(State &)> run;
    PropTab panel = PropTab::Tool; // palette: where the tool's settings live
    enum Strip
    {
        World,
        Terrain,
        Both,
        Hidden
    } strip = World;
    // Glyph colour on the tool strip: Neutral uses the text colour, Axes draws its parts in the gizmo's axis
    // colours, the rest use their group colour (tool_role_ink in map_editor_studio.inl).
    enum Role
    {
        Neutral,
        Axes,
        Create,
        Edit,
        Measure
    } role = Neutral;
    bool group_start{};                // gap above the button on the strip
    std::optional<MapGizmoMode> gizmo; // set for the Select/Move/Rotate/Scale tools
};
bool plain_tool_state(const State &s)
{
    return !s.paint_mode && !s.sculpt_mode && !s.face_mode && !s.material_paint_mode &&
           s.authoring == AuthoringMode::None && !layout_rt.auxiliary_tool && !s.edit_ops.clip &&
           s.edit_ops.mode == ElementMode::Object;
}
void reset_element_mode(State &s)
{
    auto &e = s.edit_ops;
    e.mode = ElementMode::Object;
    e.elements.clear();
    ++e.elements_serial;
}
void gizmo_tool(State &s, MapGizmoMode mode)
{
    activate_authoring(s, AuthoringMode::None);
    reset_element_mode(s);
    s.gizmo_mode = mode;
    s.move_tool = mode == MapGizmoMode::Move || mode == MapGizmoMode::Select;
}
void clip_tool(State &s, bool enable)
{
    activate_authoring(s, AuthoringMode::None);
    reset_element_mode(s);
    s.edit_ops.clip = enable;
    s.edit_ops.clip_points.clear();
    s.status = enable ? "Clip tool" : "Select mode";
}
std::string annotation_tool_usage(State &s); // map_editor_annotations.inl
const std::vector<ToolDef> &tool_registry()
{
    static const std::vector<ToolDef> tools = [] {
        std::vector<ToolDef> t;
        using SI = StudioIcon;
        using Icon = ui::Icon;
        // Strip colour group of the tools registered next; every helper copies it into its ToolDef.
        auto role = ToolDef::Neutral;
        auto gizmo = [&](const char *action, SI icon, Icon pal, const char *name, const char *description,
                         MapGizmoMode mode, ToolDef::Strip strip, std::function<std::string(State &)> usage) {
            ToolDef d;
            d.action = action;
            d.icon = icon;
            d.palette_icon = pal;
            d.name = name;
            d.description = description;
            d.usage = std::move(usage);
            d.strip = strip;
            d.active = [mode](const State &s) {
                return s.gizmo_mode == mode && plain_tool_state(s);
            };
            d.run = [mode](State &s) {
                gizmo_tool(s, mode);
            };
            d.gizmo = mode;
            d.role = role;
            t.push_back(std::move(d));
        };
        gizmo("tool.select", SI::Select, Icon::Target, "Select", "Pick objects and drag them to move.",
              MapGizmoMode::Select, ToolDef::Both, [](State &) {
                  return "Click to select, " + shortcut_label("select.toggle") +
                         " adds, " + shortcut_label("select.range") +
                         " selects the objects in between. Drag a selected object to move it.";
              });
        role = ToolDef::Axes;
        gizmo("tool.move", SI::Move, Icon::Maximize, "Move", "Move the selection with the axis gizmo.",
              MapGizmoMode::Move, ToolDef::Both, [](State &) {
                  return "Drag a gizmo arrow or plane. " + shortcut_label("modal.move") + " moves freely.";
              });
        gizmo("tool.rotate", SI::Rotate, Icon::Refresh, "Rotate", "Rotate the selection with the ring gizmo.",
              MapGizmoMode::Rotate, ToolDef::World,
              [](State &) { return "Drag a ring to rotate. Hold " + shortcut_label("gizmo.snap") + " to snap."; });
        gizmo("tool.scale", SI::Scale, Icon::Cube, "Scale", "Scale the selection with the box gizmo.",
              MapGizmoMode::Scale, ToolDef::World, [](State &) {
                  return "Drag the centre square to scale on all axes (" + shortcut_label("modal.axis_x") + ", " +
                         shortcut_label("modal.axis_y") + ", " + shortcut_label("modal.axis_z") +
                         " lock one). An axis handle scales that axis; hold " + shortcut_label("gizmo.uniform") +
                         " on it to scale all.";
              });
        auto action = [&](const char *id, SI icon, Icon pal, const char *name, const char *description,
                          std::function<void(State &)> run, PropTab panel, bool group_start = false) {
            ToolDef d;
            d.action = id;
            d.icon = icon;
            d.palette_icon = pal;
            d.name = name;
            d.description = description;
            d.run = std::move(run);
            d.panel = panel;
            d.group_start = group_start;
            d.role = role;
            t.push_back(std::move(d));
        };
        role = ToolDef::Create;
        action(
            "create.block", SI::Geometry, Icon::Cube, "Block brush", "Add a block brush in front of the camera.",
            [](State &s) { add_brush(s); }, PropTab::Object, true);
        action(
            "create.entity", SI::Entity, Icon::Pin, "Entity", "Open the entity list to place an entity.",
            [](State &s) {
                layout_rt.place_category = 1;
                focus_panel(s, MapPanel::Place);
            },
            PropTab::Tool);
        action(
            "create.prop", SI::Prop, Icon::Cube, "Prop", "Open the model browser to place a prop.",
            [](State &s) { focus_prop_tab(s, PropTab::Models); }, PropTab::Models);
        auto mode = [&](const char *id, SI icon, Icon pal, const char *name, const char *description,
                        std::function<bool(const State &)> active, std::function<void(State &)> run,
                        std::function<std::string(State &)> usage, PropTab panel, ToolDef::Strip strip = ToolDef::World,
                        bool group_start = false) {
            ToolDef d;
            d.action = id;
            d.icon = icon;
            d.palette_icon = pal;
            d.name = name;
            d.description = description;
            d.active = std::move(active);
            d.run = std::move(run);
            d.usage = std::move(usage);
            d.panel = panel;
            d.strip = strip;
            d.group_start = group_start;
            d.role = role;
            t.push_back(std::move(d));
        };
        mode(
            "tool.decal", SI::Decal, Icon::Image, "Decal", "Place decals on surfaces.",
            [](const State &s) { return s.authoring == AuthoringMode::Decal; },
            [](State &s) { activate_authoring(s, AuthoringMode::Decal); },
            [](State &) {
                return std::string("Click a surface to place a decal, or drag on it to size one. Select a placed decal to "
                                   "resize or turn it with its handles.");
            },
            PropTab::Authoring);
        role = ToolDef::Edit;
        mode(
            "tool.faces", SI::Face, Icon::Layers, "Face select",
            "Select brush and mesh faces to edit in the Surface pane.", [](const State &s) { return s.face_mode; },
            [](State &s) {
                set_element_mode(s, ElementMode::Face);
                focus_prop_tab(s, PropTab::Material);
            },
            [](State &) {
                return "Click a face to select it, " + shortcut_label("select.toggle") + " adds. " +
                       shortcut_label("modal.move") + " moves brush faces, " + shortcut_label("modal.extrude") +
                       " extrudes, " + shortcut_label("modal.inset") + " insets.";
            },
            PropTab::Material, ToolDef::World, true);
        mode(
            "tool.paint", SI::Paint, Icon::Material, "Material paint", "Paint the browser material onto faces.",
            [](const State &s) { return s.paint_mode; },
            [](State &s) {
                reset_element_mode(s);
                paint_mode(s, true);
            },
            [](State &s) {
                return "Click or drag over faces to apply " + s.material + ". Hold " + shortcut_label("paint.sample") +
                       " and click to pick up a face's material.";
            },
            PropTab::Material);
        mode(
            "tool.clip", SI::Clip, Icon::Edit, "Clip", "Cut the selected brushes along a plane.",
            [](const State &s) { return s.edit_ops.clip; }, [](State &s) { clip_tool(s, true); },
            [](State &s) {
                const auto &e = s.edit_ops;
                if (s.editor.selection().empty())
                    return std::string("Select the brushes to clip, then click 2 points (3 for a tilted plane).");
                if (e.clip_points.size() < 2)
                    return "Click " + std::to_string(2 - e.clip_points.size()) + " more point" +
                           (e.clip_points.size() == 1 ? "" : "s") + " for the clip plane, a 3rd tilts it.";
                const char *keep[] = {"front", "back", "both halves"};
                return std::string("Keeping ") + keep[e.clip_keep] + ". " + shortcut_label("clip.cycle") +
                       " switches, " + shortcut_label("clip.apply") + " applies, " + shortcut_label("edit.cancel") +
                       " clears the points.";
            },
            PropTab::Object);
        mode(
            "select_mode.vertex", SI::Vertex, Icon::Target, "Vertex edit",
            "Move brush corners; the brush is rebuilt around them.",
            [](const State &s) { return s.edit_ops.mode == ElementMode::Vertex; },
            [](State &s) { set_element_mode(s, ElementMode::Vertex); },
            [](State &) {
                return "Click a brush, then its corners (" + shortcut_label("select.toggle") + " adds). " +
                       shortcut_label("modal.move") + " moves, " + shortcut_label("modal.rotate") + " rotates, " +
                       shortcut_label("modal.bevel") + " bevels.";
            },
            PropTab::Object);
        mode(
            "select_mode.edge", SI::Vertex, Icon::Target, "Edge edit",
            "Move brush edges; the brush is rebuilt around them.",
            [](const State &s) { return s.edit_ops.mode == ElementMode::Edge; },
            [](State &s) { set_element_mode(s, ElementMode::Edge); },
            [](State &) {
                return "Click a brush, then its edges (" + shortcut_label("select.toggle") + " adds). " +
                       shortcut_label("modal.move") + " moves, " + shortcut_label("modal.rotate") + " rotates, " +
                       shortcut_label("modal.bevel") + " bevels.";
            },
            PropTab::Object, ToolDef::Hidden);
        // Start the modal edit on the selected elements, or open the element mode they need.
        action(
            "modal.extrude", SI::Extrude, Icon::Maximize, "Extrude", "Pull the selected brush faces out or push them in.",
            [](State &s) { request_shape(s, ModalOp::Extrude); }, PropTab::Material);
        action(
            "modal.inset", SI::Inset, Icon::Layers, "Inset", "Make a smaller face inside each selected brush face.",
            [](State &s) { request_shape(s, ModalOp::Inset); }, PropTab::Material);
        action(
            "modal.bevel", SI::Bevel, Icon::Edit, "Bevel", "Cut the selected brush edges or corners off.",
            [](State &s) { request_shape(s, ModalOp::Bevel); }, PropTab::Object);
        // Terrain workspace tools.
        int index = 0;
        for (const auto &entry : terrain_brushes)
        {
            const auto brush = entry.mode;
            const auto glyph = [&] {
                switch (brush)
                {
                case TerrainBrushMode::Smooth:
                    return SI::Smooth;
                case TerrainBrushMode::Flatten:
                    return SI::Flatten;
                case TerrainBrushMode::Erode:
                    return SI::Erode;
                case TerrainBrushMode::Noise:
                    return SI::Noise;
                case TerrainBrushMode::Terrace:
                    return SI::Terrace;
                case TerrainBrushMode::Build:
                    return SI::BuildUp;
                default:
                    return SI::Sculpt;
                }
            }();
            mode(
                "", glyph, Icon::Wave, entry.label, entry.tip,
                [brush](const State &s) { return s.sculpt_mode && s.terrain_brush_mode == brush; },
                [brush](State &s) {
                    activate_authoring(s, AuthoringMode::None);
                    s.sculpt_mode = true;
                    s.terrain_brush_mode = brush;
                },
                [](State &) {
                    return "Drag on the terrain. Hold " + shortcut_label("brush.invert") + " to invert, " +
                           shortcut_label("terrain.smaller") + " / " + shortcut_label("terrain.larger") +
                           " resize the brush.";
                },
                PropTab::Terrain, ToolDef::Terrain, index == 0);
            t.back().action = entry.action;
            ++index;
        }
        mode(
            "terrain_tool.paint_layer", SI::Layer, Icon::Texture, "Paint layer", "Paint terrain material layers.",
            [](const State &s) { return s.material_paint_mode; },
            [](State &s) {
                activate_authoring(s, AuthoringMode::None);
                s.material_paint_mode = true;
                layout_rt.place_category = paint_category;
                focus_prop_tab(s, PropTab::Authoring);
            },
            [](State &) {
                return "Drag on the terrain to paint the chosen layer. Hold " + shortcut_label("brush.invert") +
                       " to erase.";
            },
            PropTab::Authoring, ToolDef::Terrain, true);
        role = ToolDef::Create;
        action(
            "terrain_tool.add_tile", SI::Compile, Icon::Grid, "Add tile", "Add a terrain tile.",
            [](State &s) { add_terrain(s); }, PropTab::Terrain);
        t.back().strip = ToolDef::Terrain;
        mode(
            "tool.terrain", SI::None, Icon::Wave, "Terrain paint", "Paint terrain with the authoring brush.",
            [](const State &s) { return s.authoring == AuthoringMode::TerrainPaint; },
            [](State &s) { activate_authoring(s, AuthoringMode::TerrainPaint); },
            [](State &) { return std::string("Drag on the terrain. Settings are in the Tools panel."); },
            PropTab::Terrain, ToolDef::Hidden);
        // Viewport aids.
        role = ToolDef::Measure;
        mode(
            "tool.measure", SI::Measure, Icon::Locate, "Measure", "Measure the distance between 2 points.",
            [](const State &) { return layout_rt.auxiliary_tool == 1; },
            [](State &s) {
                activate_authoring(s, AuthoringMode::None);
                reset_element_mode(s);
                layout_rt.auxiliary_tool = 1;
            },
            [](State &) { return std::string("Drag from one point to another to measure."); }, PropTab::Tool,
            ToolDef::Both, true);
        mode(
            "tool.angle", SI::Angle, Icon::Locate, "Angle", "Measure the angle between 2 directions.",
            [](const State &) { return layout_rt.auxiliary_tool == 4; },
            [](State &s) {
                activate_authoring(s, AuthoringMode::None);
                reset_element_mode(s);
                layout_rt.auxiliary_tool = 4;
            },
            [](State &) { return std::string("Click a point on one side, then the corner, then the other side."); },
            PropTab::Tool, ToolDef::Both);
        mode(
            "tool.sketch", SI::Annotate, Icon::Edit, "Sketch", "Sketch a temporary line over the view.",
            [](const State &) { return layout_rt.auxiliary_tool == 2; },
            [](State &s) {
                activate_authoring(s, AuthoringMode::None);
                reset_element_mode(s);
                layout_rt.auxiliary_tool = 2;
            },
            [](State &) { return std::string("Drag to sketch. The next stroke replaces it."); }, PropTab::Tool);
        mode(
            "tool.annotate", SI::Comment, Icon::Pin, "Annotate",
            "Pin developer notes to objects, points or areas. Notes stay in the editor and never ship in the map.",
            [](const State &) { return layout_rt.auxiliary_tool == 3; },
            [](State &s) {
                activate_authoring(s, AuthoringMode::None);
                reset_element_mode(s);
                layout_rt.auxiliary_tool = 3;
                focus_prop_tab(s, PropTab::Notes);
            },
            [](State &s) { return annotation_tool_usage(s); }, PropTab::Notes, ToolDef::Both);
        for (auto &d : t)
        {
            if (d.palette_icon == Icon::Wrench)
                d.palette_icon = Icon::Target;
            if (d.strip == ToolDef::Terrain && d.panel == PropTab::Tool)
                d.panel = PropTab::Terrain;
        }
        return t;
    }();
    return tools;
}
// Activating the active tool switches back to Select, as clicking an active strip button.
void invoke_tool(State &s, const ToolDef &tool)
{
    if (tool.active && tool.active(s) && tool.action != "tool.select")
        gizmo_tool(s, MapGizmoMode::Select);
    else
        tool.run(s);
}
const ToolDef *active_tool(const State &s)
{
    for (const auto &t : tool_registry())
        if (t.active && t.active(s))
            return &t;
    return nullptr;
}
// Tool strip ink per colour group. Group colours are the dark-theme values; on a light button surface every ink,
// the gizmo axis colours included, is darkened to 0.62 (the brand's dark-face ratio) so it keeps its contrast.
ImU32 tool_strip_ink(ImU32 color)
{
    const ImVec4 surface = ImGui::ColorConvertU32ToFloat4(ui::tok().raised);
    if (surface.x * .2126f + surface.y * .7152f + surface.z * .0722f <= .5f)
        return color;
    ImVec4 c = ImGui::ColorConvertU32ToFloat4(color);
    return ImGui::ColorConvertFloat4ToU32({c.x * .62f, c.y * .62f, c.z * .62f, c.w});
}
StudioGlyph tool_role_glyph(ToolDef::Role role, std::array<ImU32, 3> &axes)
{
    for (int i = 0; i < 3; ++i)
        axes[i] = tool_strip_ink(axis_colors[i]);
    switch (role)
    {
    case ToolDef::Axes:
        return {0, axes.data()};
    case ToolDef::Create:
        return {tool_strip_ink(IM_COL32(232, 139, 58, 255))};
    case ToolDef::Edit:
        return {tool_strip_ink(IM_COL32(90, 162, 240, 255))};
    case ToolDef::Measure:
        return {tool_strip_ink(IM_COL32(232, 196, 74, 255))};
    default:
        return {};
    }
}
// Viewport pointer of the active tool. A tool that works at the pointer (any active tool that is not a gizmo
// tool and has a strip glyph: placing, measuring, sketching, element and terrain editing) replaces the
// generic arrow or hand with a crosshair, whose centre is the hotspot, and its own strip glyph in its strip colour
// beside it. A specific cursor a frame already chose (resize, axis drags) is kept; the caller passes false over
// UI, handles and during camera navigation.
// Tools that paint at the pointer: the tip of a brush marks the spot instead of a crosshair.
bool brush_pointer(const State &s)
{
    return s.paint_mode || s.material_paint_mode || s.sculpt_mode || s.authoring == AuthoringMode::TerrainPaint ||
           s.authoring == AuthoringMode::Vegetation;
}
void draw_brush_pointer(ImDrawList *d, ImVec2 tip, ImU32 paint)
{
    const auto &t = ui::tok();
    const float u = studio_px(1);
    const ImU32 halo = ui::with_alpha(t.bg, .85f);
    // Along the brush (up right, 45 degrees) and across it, in design pixels from the tip.
    const auto at = [&](float along, float across) {
        constexpr float k = .70710678f;
        return ImVec2{tip.x + (along + across) * k * u, tip.y + (across - along) * k * u};
    };
    const std::array<ImVec2, 5> hair{at(0, 0), at(5, -4), at(11, -3), at(11, 3), at(5, 4)};
    const std::array<ImVec2, 4> ferrule{at(11, -3), at(15, -2.5f), at(15, 2.5f), at(11, 3)};
    const std::array<ImVec2, 4> handle{at(15, -2), at(30, -1.5f), at(30, 1.5f), at(15, 2)};
    for (const auto &[points, count] : {std::pair{hair.data(), 5}, std::pair{ferrule.data(), 4}, std::pair{handle.data(), 4}})
        d->AddPolyline(points, count, halo, ImDrawFlags_Closed, 3 * u);
    d->AddConvexPolyFilled(hair.data(), 5, paint);
    d->AddConvexPolyFilled(ferrule.data(), 4, t.dim);
    d->AddConvexPolyFilled(handle.data(), 4, t.text);
}
void tool_pointer(const State &s, bool over_viewport)
{
    if (!over_viewport)
        return;
    if (const auto requested = ImGui::GetMouseCursor();
        requested != ImGuiMouseCursor_Arrow && requested != ImGuiMouseCursor_Hand)
        return;
    if (brush_pointer(s))
    {
        ImGui::SetMouseCursor(ImGuiMouseCursor_None);
        draw_brush_pointer(ImGui::GetForegroundDrawList(), ImGui::GetIO().MousePos, ui::tok().accent);
        return;
    }
    const auto *tool = active_tool(s);
    if (!tool || tool->gizmo || tool->icon == StudioIcon::None)
        return;
    ImGui::SetMouseCursor(ImGuiMouseCursor_None);
    const auto &t = ui::tok();
    auto *d = ImGui::GetForegroundDrawList();
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    // Pixel centres keep the 1 px ink crisp; the halo (background colour) keeps it readable over any scene.
    const ImVec2 at{std::floor(mouse.x) + .5f, std::floor(mouse.y) + .5f};
    const float reach = studio_px(8), gap = studio_px(3), ink_w = std::max(1.f, studio_px(1));
    const ImU32 halo = ui::with_alpha(t.bg, .85f);
    for (const float width : {ink_w * 3, ink_w})
    {
        const ImU32 c = width > ink_w ? halo : t.text;
        for (const ImVec2 dir : {ImVec2{1, 0}, ImVec2{-1, 0}, ImVec2{0, 1}, ImVec2{0, -1}})
            d->AddLine({at.x + dir.x * gap, at.y + dir.y * gap}, {at.x + dir.x * reach, at.y + dir.y * reach}, c,
                       width);
    }
    // Tool glyph on a strip-button plate below right of the crosshair, clear of the hotspot.
    const float plate = studio_px(24);
    const ImVec2 lo{at.x + reach + studio_px(4), at.y + reach + studio_px(4)};
    const ImVec2 hi{lo.x + plate, lo.y + plate};
    d->AddRectFilled(lo, hi, ui::with_alpha(t.raised, .92f), ui::met().radius_s);
    d->AddRect(lo, hi, halo, ui::met().radius_s);
    std::array<ImU32, 3> axes{};
    const auto glyph = tool_role_glyph(tool->role, axes);
    studio_icon_on(d, tool->icon, {(lo.x + hi.x) / 2, (lo.y + hi.y) / 2}, plate * 2 / 3,
                   glyph.color ? glyph.color : t.text, glyph.axes);
}
std::string tool_tooltip(const ToolDef &t)
{
    const auto key = t.action.empty() ? std::string{} : shortcut_label(t.action);
    return t.name + (key.empty() ? "" : "   " + key) + "\n" + t.description;
}
// Keymap dispatch for every registry tool. Number keys belong to world tools in the world workspace and
// to terrain brushes in the terrain workspace ("rebuild.viewport.world" / ".terrain" scopes).
void tool_shortcuts(State &s)
{
    if (modal_active(s)) // digits are the typed amount, not tools
        return;
    const bool terrain = terrain_key_context(s);
    map_shortcuts_set_scope("viewport.world", !terrain);
    map_shortcuts_set_scope("viewport.terrain", terrain);
    for (const auto &t : tool_registry())
        if (!t.action.empty() && shortcut_pressed(t.action))
        {
            // Vertex, edge and face editing keep their elements; the transform keys only choose which gizmo they show.
            if (t.gizmo && s.edit_ops.mode != ElementMode::Object)
            {
                s.gizmo_mode = *t.gizmo;
                s.move_tool = *t.gizmo == MapGizmoMode::Move || *t.gizmo == MapGizmoMode::Select;
            }
            else
                invoke_tool(s, t);
            break;
        }
}

// ---------------------------------------------------------------- faces: brush planes and mesh triangle sets
const Brush *find_brush(const State &s, ObjectId id)
{
    for (const auto &e : s.editor.document().entities)
        for (const auto &b : e.brushes)
            if (b.id == id)
                return &b;
    return nullptr;
}
// Source brushes of the open edit brushes (same order, nullptr when gone) in one document pass instead of a
// document scan per brush.
std::vector<const Brush *> find_brushes(const State &s, const std::vector<EditOps::EditBrush> &open)
{
    std::vector<const Brush *> out(open.size());
    std::unordered_map<ObjectId, std::size_t> wanted;
    wanted.reserve(open.size());
    for (std::size_t i = 0; i < open.size(); ++i)
        wanted.emplace(open[i].id, i);
    std::size_t left = wanted.size();
    for (const auto &e : s.editor.document().entities)
    {
        for (const auto &b : e.brushes)
            if (const auto it = wanted.find(b.id); it != wanted.end() && !out[it->second])
            {
                out[it->second] = &b;
                --left;
            }
        if (!left)
            break;
    }
    for (std::size_t i = 0; i < open.size(); ++i) // duplicate ids resolve to the same brush as find_brush
        if (!out[i])
            if (const auto it = wanted.find(open[i].id); it != wanted.end())
                out[i] = out[it->second];
    return out;
}
const TerrainMesh *find_mesh(const State &s, ObjectId id)
{
    for (const auto &t : s.editor.document().terrains)
        if (t.id == id)
            return &t;
    return nullptr;
}
Vec3 mesh_point(const TerrainMesh &m, std::uint32_t v)
{
    const auto &p = m.vertices[v].position;
    return {p.x, p.y, p.z};
}
std::uint64_t edge_key(std::uint32_t a, std::uint32_t b)
{
    if (a > b)
        std::swap(a, b);
    return std::uint64_t(a) << 32 | b;
}
// Edge adjacency over welded vertices (identical positions), rebuilt only when positions or indices change.
void mesh_topology(EditOps &e, const TerrainMesh &m)
{
    std::uint64_t h = 1469598103934665603ull;
    auto mix = [&](std::uint64_t w) {
        h = (h ^ w) * 1099511628211ull;
        h ^= h >> 31;
    };
    auto bits = [](double d) {
        std::uint64_t w;
        std::memcpy(&w, &d, sizeof w);
        return w;
    };
    mix(m.vertices.size());
    mix(m.triangles.size());
    for (const auto &v : m.vertices)
    {
        mix(bits(v.position.x));
        mix(bits(v.position.y));
        mix(bits(v.position.z));
    }
    for (const auto &t : m.triangles)
    {
        mix(std::uint64_t(t.indices[0]) << 32 | t.indices[1]);
        mix(t.indices[2]);
    }
    auto &topo = e.topology;
    if (topo.id == m.id && topo.key == h)
        return;
    topo = {};
    topo.id = m.id;
    topo.key = h;
    topo.weld.resize(m.vertices.size());
    struct Key
    {
        std::uint64_t x, y, z;
        bool operator==(const Key &) const = default;
    };
    struct KeyHash
    {
        std::size_t operator()(const Key &k) const
        {
            return std::size_t(k.x * 0x9E3779B97F4A7C15ull ^ k.y * 0xC2B2AE3D27D4EB4Full ^ k.z * 0x165667B19E3779F9ull);
        }
    };
    std::unordered_map<Key, std::uint32_t, KeyHash> welded;
    welded.reserve(m.vertices.size());
    for (std::uint32_t i = 0; i < m.vertices.size(); ++i)
    {
        const auto &p = m.vertices[i].position;
        topo.weld[i] = welded.emplace(Key{bits(p.x), bits(p.y), bits(p.z)}, i).first->second;
    }
    topo.edges.reserve(m.triangles.size() * 2);
    for (std::uint32_t t = 0; t < m.triangles.size(); ++t)
    {
        const auto &i = m.triangles[t].indices;
        for (int k = 0; k < 3; ++k)
            topo.edges[edge_key(topo.weld[i[std::size_t(k)]], topo.weld[i[std::size_t((k + 1) % 3)]])].push_back(t);
    }
}
// The mesh face of a triangle: connected triangles with its material on its plane. Tolerances follow
// float precision at the face's coordinates (imported meshes are float data).
std::vector<std::uint32_t> mesh_face(EditOps &e, const TerrainMesh &m, std::uint32_t seed)
{
    if (seed >= m.triangles.size())
        return {};
    mesh_topology(e, m);
    const auto &topo = e.topology;
    auto corners = [&](std::uint32_t t, Vec3(&p)[3]) {
        for (int k = 0; k < 3; ++k)
            p[k] = mesh_point(m, m.triangles[t].indices[std::size_t(k)]);
    };
    Vec3 p[3];
    corners(seed, p);
    Vec3 n = cross(p[1] - p[0], p[2] - p[0]);
    const double l = length(n);
    if (!(l > 0))
        return {seed};
    n = n * (1. / l);
    double scale = 1;
    for (const auto &q : p)
        scale = std::max({scale, std::abs(q.x), std::abs(q.y), std::abs(q.z)});
    const double eps = std::numeric_limits<float>::epsilon(), distance_tolerance = scale * eps * 16,
                 normal_tolerance = eps * 64, plane = dot(n, p[0]);
    const auto material = m.triangles[seed].material;
    std::vector<std::uint32_t> out{seed}, stack{seed};
    std::unordered_set<std::uint32_t> seen{seed};
    while (!stack.empty())
    {
        const auto t = stack.back();
        stack.pop_back();
        const auto &i = m.triangles[t].indices;
        for (int k = 0; k < 3; ++k)
        {
            const auto it =
                topo.edges.find(edge_key(topo.weld[i[std::size_t(k)]], topo.weld[i[std::size_t((k + 1) % 3)]]));
            if (it == topo.edges.end())
                continue;
            for (auto other : it->second)
            {
                if (seen.contains(other) || m.triangles[other].material != material)
                    continue;
                Vec3 q[3];
                corners(other, q);
                Vec3 m2 = cross(q[1] - q[0], q[2] - q[0]);
                const double l2 = length(m2);
                if (!(l2 > 0))
                    continue;
                if (dot(m2 * (1. / l2), n) < 1 - normal_tolerance)
                    continue;
                if (std::any_of(std::begin(q), std::end(q),
                                [&](Vec3 v) { return std::abs(dot(n, v) - plane) > distance_tolerance; }))
                    continue;
                seen.insert(other);
                out.push_back(other);
                stack.push_back(other);
            }
        }
    }
    return out;
}
// Hovered mesh face, recomputed only when the hovered triangle or the document changes.
const std::vector<std::uint32_t> &hovered_mesh_face(State &s, const PickResult &hit)
{
    auto &h = s.edit_ops.hover;
    if (h.mesh != hit.id || h.triangle != hit.face_index || h.revision != s.editor.revision())
    {
        h.mesh = hit.id;
        h.triangle = hit.face_index;
        h.revision = s.editor.revision();
        h.triangles.clear();
        if (const auto *m = find_mesh(s, hit.id))
            h.triangles = mesh_face(s.edit_ops, *m, std::uint32_t(hit.face_index));
    }
    return h.triangles;
}
void draw_mesh_face(const State &s, ImDrawList *draw, ImVec2 origin, ImVec2 size, ObjectId mesh,
                    const std::vector<std::uint32_t> &triangles, ImU32 fill, ImU32 outline)
{
    const auto *m = find_mesh(s, mesh);
    if (!m)
        return;
    std::unordered_map<std::uint64_t, int> edges;
    for (auto t : triangles)
    {
        if (t >= m->triangles.size())
            continue;
        const auto &i = m->triangles[t].indices;
        ImVec2 q[3];
        bool ok = true;
        for (int k = 0; k < 3; ++k)
            ok = ok && project(s.camera, mesh_point(*m, i[std::size_t(k)]), origin, size, q[k]);
        if (ok)
            draw->AddTriangleFilled(q[0], q[1], q[2], fill);
        for (int k = 0; k < 3; ++k)
            ++edges[edge_key(i[std::size_t(k)], i[std::size_t((k + 1) % 3)])];
    }
    for (auto [key, count] : edges)
        if (count == 1)
            draw_world_line(s, draw, origin, size, mesh_point(*m, std::uint32_t(key >> 32)),
                            mesh_point(*m, std::uint32_t(key & 0xffffffffu)), outline, studio_px(2));
}
std::string face_material(const State &s, const PickResult &hit)
{
    if (hit.brush_face())
    {
        if (const auto *b = find_brush(s, hit.id); b && hit.face_index < b->faces.size())
            return b->faces[hit.face_index].material;
    }
    else if (hit.mesh_face())
        if (const auto *m = find_mesh(s, hit.id);
            m && hit.face_index < m->triangles.size() && m->triangles[hit.face_index].material < m->materials.size())
            return m->materials[m->triangles[hit.face_index].material];
    return {};
}
void select_face(State &s, const PickResult &target, bool additive);
// Face select: click picks a face, the select.toggle modifier adds or removes. Brush faces also become
// edit elements (modal move/rotate) and the primary face drives the Surface pane (selected_face).
void face_tool_frame(State &s, const PickResult &target, bool hovered, ImDrawList *draw, ImVec2 origin, ImVec2 size)
{
    auto &e = s.edit_ops;
    const auto &t = ui::tok();
    for (const auto &f : e.faces)
        paint_hover(s, {f.brush_id, f.face_index}, draw, origin, size);
    for (const auto &f : e.mesh_faces)
        draw_mesh_face(s, draw, origin, size, f.mesh, f.triangles, ui::with_alpha(t.accent, .3f), t.accent);
    if (!hovered)
        return;
    if (target.brush_face())
        paint_hover(s, target, draw, origin, size);
    else if (target.mesh_face())
        draw_mesh_face(s, draw, origin, size, target.id, hovered_mesh_face(s, target), ui::with_alpha(t.accent, .18f),
                       ui::with_alpha(t.accent, .8f));
    if (!ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        return;
    select_face(s, target, select_additive());
}
void select_face(State &s, const PickResult &target, bool additive)
{
    auto &e = s.edit_ops;
    if (!additive)
    {
        e.faces.clear();
        e.mesh_faces.clear();
        if (!e.elements.empty())
        {
            e.elements.clear();
            ++e.elements_serial;
        }
    }
    if (target.brush_face())
    {
        const FaceRef face{target.id, target.face_index};
        auto it = std::find_if(e.faces.begin(), e.faces.end(), [&](const FaceRef &f) {
            return f.brush_id == face.brush_id && f.face_index == face.face_index;
        });
        const bool remove = it != e.faces.end();
        if (remove)
            e.faces.erase(it);
        else
            e.faces.push_back(face);
        if (const auto *b = find_brush(s, target.id))
        {
            std::vector<FacePolygon> polygons_out;
            std::string error;
            if (polygons(*b, polygons_out, error))
                for (const auto &p : polygons_out)
                    if (p.face_index == target.face_index)
                        toggle_element(e, {b->id, p.vertices}, true);
            if (!remove && target.face_index < b->faces.size())
            {
                s.face_uv = b->faces[target.face_index].uv;
                s.material = b->faces[target.face_index].material;
            }
        }
        s.editor.select(target.id, additive);
        s.face_status = remove ? "Face removed from the selection."
                               : "Face selected. Push/pull and UV controls are in the Surface pane.";
    }
    else if (target.mesh_face())
    {
        auto tris = hovered_mesh_face(s, target);
        auto it = std::find_if(e.mesh_faces.begin(), e.mesh_faces.end(), [&](const EditOps::MeshFace &f) {
            return f.mesh == target.id && std::find(f.triangles.begin(), f.triangles.end(),
                                                    std::uint32_t(target.face_index)) != f.triangles.end();
        });
        if (it != e.mesh_faces.end())
            e.mesh_faces.erase(it);
        else
            e.mesh_faces.push_back({target.id, std::move(tris)});
        s.material = face_material(s, target).empty() ? s.material : face_material(s, target);
        s.editor.select(target.id, additive);
        s.face_status = "Mesh face selected (" +
                        std::to_string(e.mesh_faces.empty() ? 0 : e.mesh_faces.back().triangles.size()) +
                        " triangles).";
    }
    else if (!additive)
    {
        s.editor.clear_selection();
        s.face_status = "Click a face to select it.";
    }
    s.selected_face = e.faces.empty() ? std::nullopt : std::optional<FaceRef>(e.faces.back());
    s.face_revision = s.editor.revision();
    selection_changed(s);
    s.status = s.face_status;
}
// Material paint: click or drag applies the browser material (1 undo step per stroke); the sample modifier
// picks up the clicked face's material instead.
void paint_tool_frame(State &s, const PickResult &target, bool hovered, ImDrawList *draw, ImVec2 origin, ImVec2 size)
{
    auto &e = s.edit_ops;
    const auto &t = ui::tok();
    if (!hovered)
        return;
    if (target.brush_face())
        paint_hover(s, target, draw, origin, size);
    else if (target.mesh_face())
        draw_mesh_face(s, draw, origin, size, target.id, hovered_mesh_face(s, target), ui::with_alpha(t.accent, .22f),
                       t.accent);
    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if (shortcut_held("paint.sample"))
    {
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            const auto material = face_material(s, target);
            if (material.empty())
                s.status = "No face under the cursor.";
            else
            {
                s.material = material;
                s.status = "Picked up " + material + ".";
            }
        }
        return;
    }
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !e.paint_stroke)
    {
        s.editor.begin_transaction();
        e.paint_stroke = true;
        e.painted.clear();
        if (!target.id)
            s.status = "No face under the cursor.";
    }
    if (!e.paint_stroke || !ImGui::IsMouseDown(ImGuiMouseButton_Left) || !target.id)
        return;
    std::string error;
    bool painted = false;
    if (target.brush_face())
    {
        if (!e.painted.insert({target.id, target.face_index}).second)
            return;
        painted = s.editor.assign_face_material({target.id, target.face_index}, s.material, s.editor.revision(), error);
    }
    else if (target.mesh_face())
    {
        const auto tris = hovered_mesh_face(s, target);
        if (tris.empty())
            return;
        if (!e.painted.insert({target.id, *std::min_element(tris.begin(), tris.end())}).second)
            return;
        painted = s.editor.assign_mesh_triangle_materials(target.id, tris, s.material, error);
    }
    else
    {
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            s.status = "Entities and props have no paintable faces.";
        return;
    }
    if (painted)
    {
        changed(s);
        s.status = "Painted " + s.material + ".";
    }
    else if (!error.empty())
        s.status = error;
}
void end_paint_stroke(State &s)
{
    auto &e = s.edit_ops;
    if (!e.paint_stroke)
        return;
    if (s.paint_mode && ImGui::IsMouseDown(ImGuiMouseButton_Left))
        return;
    s.editor.end_transaction();
    e.paint_stroke = false;
    e.painted.clear();
}

// ---------------------------------------------------------------- clip
bool clip_plane(const State &s, const std::vector<Vec3> &p, Vec3 &normal, double &distance)
{
    if (p.size() < 2)
        return false;
    const Vec3 raw = p.size() >= 3 ? cross(p[1] - p[0], p[2] - p[0]) : cross(p[1] - p[0], s.camera.forward());
    const double l = length(raw);
    if (!(l > 0) || !std::isfinite(l))
        return false;
    normal = raw * (1. / l);
    distance = dot(normal, p[0]);
    return true;
}
std::string dominant_material(const Brush &b)
{
    std::unordered_map<std::string_view, int> count;
    std::string_view best;
    int most = 0;
    for (const auto &f : b.faces)
        if (int n = ++count[f.material]; n > most)
        {
            most = n;
            best = f.material;
        }
    return std::string(best);
}
// Both halves of each selected brush; false when the plane misses it.
bool clip_halves(const Brush &b, Vec3 normal, double distance, Brush &front, Brush &back)
{
    BrushClipOptions o;
    o.normal = normal;
    o.distance = distance;
    o.cap_material = dominant_material(b);
    std::string error;
    o.keep_negative = false;
    if (!clip_brush(b, o, front, error))
        return false;
    o.keep_negative = true;
    return clip_brush(b, o, back, error);
}
const EditOps::ClipPreview &clip_preview(State &s)
{
    auto &e = s.edit_ops;
    auto &c = e.clip_preview;
    const bool view_plane = e.clip_points.size() == 2;
    const Vec3 forward = s.camera.forward();
    if (c.points.size() == e.clip_points.size() &&
        std::equal(c.points.begin(), c.points.end(), e.clip_points.begin(), same_position) && c.keep == e.clip_keep &&
        c.revision == s.editor.revision() && c.selection == s.editor.selection_revision() &&
        (!view_plane || same_position(c.forward, forward)))
        return c;
    c = EditOps::ClipPreview{};
    c.points = e.clip_points;
    c.keep = e.clip_keep;
    c.revision = s.editor.revision();
    c.selection = s.editor.selection_revision();
    c.forward = forward;
    Vec3 n;
    double d;
    if (!clip_plane(s, e.clip_points, n, d))
        return c;
    std::vector<FacePolygon> faces;
    std::string error;
    auto outline = [&](const Brush &b, std::vector<std::vector<Vec3>> &out) {
        if (polygons(b, faces, error))
            for (auto &f : faces)
                out.push_back(std::move(f.vertices));
    };
    for (const auto *b : find_brushes(s, edit_brushes(s)))
    {
        if (!b)
            continue;
        Brush front, back;
        if (!clip_halves(*b, n, d, front, back))
            continue;
        ++c.clipped;
        outline(front, e.clip_keep == 1 ? c.removed : c.kept);
        outline(back, e.clip_keep == 0 ? c.removed : c.kept);
    }
    return c;
}
// Cuts the selected brushes with the plane dot(n, p) = d, keeping the front (0), back (1) or both halves (2). False
// with an empty error when the plane crosses none of them.
bool clip_with_plane(State &s, Vec3 n, double d, int keep, std::size_t &count, std::string &error)
{
    std::vector<Brush> replaced, added;
    for (const auto *b : find_brushes(s, edit_brushes(s)))
    {
        if (!b)
            continue;
        Brush front, back;
        if (!clip_halves(*b, n, d, front, back))
            continue;
        if (keep == 0)
            replaced.push_back(std::move(front));
        else if (keep == 1)
            replaced.push_back(std::move(back));
        else
        {
            replaced.push_back(std::move(back));
            added.push_back(std::move(front));
        }
    }
    count = replaced.size();
    error.clear();
    if (replaced.empty())
        return false;
    std::vector<ObjectId> new_ids;
    if (!s.editor.replace_brushes(std::move(replaced), error, std::move(added), &new_ids))
    {
        if (error.empty())
            error = "Nothing to clip.";
        return false;
    }
    for (auto id : new_ids)
        s.editor.select(id, true);
    return true;
}
void apply_clip(State &s)
{
    auto &e = s.edit_ops;
    Vec3 n;
    double d;
    if (!clip_plane(s, e.clip_points, n, d))
    {
        s.status = "Place 2 or 3 points for the clip plane first.";
        return;
    }
    // The box shows the plane the points made and what is kept; editing them cuts again from the start.
    const auto clipped = std::make_shared<std::size_t>();
    std::string error;
    using redo_box::number;
    if (!redo_box::act(s, "Clip",
                       {number("Normal X", n.x, {}, .01), number("Y", n.y, {}, .01), number("Z", n.z, {}, .01),
                        number("Distance", d, "u", (s.grid > 0 ? s.grid : 1) / 8),
                        redo_box::choice("Keep", {"Front", "Back", "Both halves"}, e.clip_keep)},
                       [clipped](State &st, const std::vector<redo_box::Field> &f, std::string &err) {
                           const Vec3 normal{f[0].value, f[1].value, f[2].value};
                           if (length(normal) <= 1e-12)
                           {
                               err = "The clip plane needs a direction.";
                               return false;
                           }
                           // Same plane scaled to a unit normal, as clip_plane makes it.
                           const double size = length(normal);
                           return clip_with_plane(st, normal * (1 / size), f[3].value / size, f[4].choice, *clipped, err);
                       },
                       error))
    {
        s.status = !error.empty() ? error : "The clip plane does not cross the selected brushes.";
        return;
    }
    const auto count = *clipped;
    changed(s);
    selection_changed(s);
    e.clip_points.clear();
    s.status = "Clipped " + std::to_string(count) + (count == 1 ? " brush. " : " brushes. ") +
               shortcut_hint("Undo", "edit.undo") + ".";
}
Vec3 clip_point_under(const State &s, ImVec2 mouse, ImVec2 origin, ImVec2 size)
{
    const Vec3 ray = cursor_ray_at(s, mouse, origin, size);
    const auto hit = pick_surface(s.geometry(), s.camera.eye, ray, s.camera.forward());
    Vec3 p;
    if (hit.id)
        p = hit.position;
    else
    {
        const Vec3 center = s.geometry().selected ? (s.geometry().low + s.geometry().high) * .5
                                                  : s.camera.eye + s.camera.forward() * 256.;
        const Vec3 f = s.camera.forward();
        const double rate = dot(ray, f);
        p = rate > 0 ? s.camera.eye + ray * (dot(center - s.camera.eye, f) / rate) : center;
    }
    const auto options = drag_snap_options(s);
    if (options.grid && options.grid_size > 0)
    {
        const double g = options.grid_size;
        p = {std::round(p.x / g) * g, std::round(p.y / g) * g, std::round(p.z / g) * g};
    }
    return p;
}
void clip_input(State &s, bool &hovered, ImVec2 origin, ImVec2 size)
{
    auto &e = s.edit_ops;
    if (shortcut_pressed("edit.cancel"))
    {
        if (!e.clip_points.empty())
            e.clip_points.clear();
        else
            clip_tool(s, false);
        return;
    }
    if (shortcut_pressed("clip.cycle"))
        e.clip_keep = (e.clip_keep + 1) % 3;
    if (shortcut_pressed("clip.apply"))
        apply_clip(s);
    if (!hovered || s.flying || edit_brushes(s).empty() || !ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        return;
    if (e.clip_points.size() >= 3)
        e.clip_points.clear();
    e.clip_points.push_back(clip_point_under(s, ImGui::GetIO().MousePos, origin, size));
    hovered = false;
}
void draw_clip_preview(State &s, ImDrawList *draw, ImVec2 origin, ImVec2 size)
{
    const auto &e = s.edit_ops;
    if (!e.clip)
        return;
    const auto &t = ui::tok();
    const auto &c = clip_preview(s);
    auto outline = [&](const std::vector<std::vector<Vec3>> &polys, ImU32 color, float width) {
        for (const auto &p : polys)
            for (std::size_t i = 0; i < p.size(); ++i)
                draw_world_line(s, draw, origin, size, p[i], p[(i + 1) % p.size()], color, width);
    };
    outline(c.removed, ui::with_alpha(t.text, .3f), studio_px(1));
    outline(c.kept, t.accent, studio_px(2));
    for (std::size_t i = 0; i < e.clip_points.size(); ++i)
    {
        ImVec2 q;
        if (!project(s.camera, e.clip_points[i], origin, size, q))
            continue;
        const float r = studio_px(4);
        draw->AddRectFilled({q.x - r, q.y - r}, {q.x + r, q.y + r}, t.warn);
        if (i)
            draw_world_line(s, draw, origin, size, e.clip_points[i - 1], e.clip_points[i], t.warn, studio_px(1.5f));
    }
}
