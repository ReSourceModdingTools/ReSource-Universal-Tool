// Right-click menus of the 3D view: objects, faces, terrain brushes and empty space. Included by
// map_editor_viewport.cpp. A short tap of the fly binding opens them; holding it or moving the camera flies.
// Holds longer than this are flights.
constexpr double context_tap_seconds = .4;
struct ContextMenuState
{
    enum Kind
    {
        Object,
        Faces,
        Terrain,
        Empty
    } kind = Empty;
    ImVec2 at{};       // where the tap was: "Add here" starts there
    PickResult target; // what was under it
};
ContextMenuState &context_menu_state()
{
    static ContextMenuState state;
    return state;
}
// True on the frame the fly binding is released after a tap that neither turned nor moved the camera.
bool context_menu_tap(const State &s, bool was_flying)
{
    static struct
    {
        double time = 0, yaw = 0, pitch = 0;
        Vec3 eye{};
        ImVec2 mouse{};
    } press;
    if (s.flying && !was_flying)
        press = {ImGui::GetTime(), s.camera.yaw, s.camera.pitch, s.camera.eye, ImGui::GetMousePos()};
    if (s.flying || !was_flying)
        return false;
    // The look speed of free roam (radians per pixel) times the drag threshold of a click.
    const double turn = std::max(std::abs(s.camera.yaw - press.yaw), std::abs(s.camera.pitch - press.pitch));
    const bool still = turn <= ImGui::GetIO().MouseDragThreshold * .004 && length(s.camera.eye - press.eye) < 1e-6;
    if (!still || ImGui::GetTime() - press.time > context_tap_seconds)
        return false;
    context_menu_state().at = press.mouse;
    return true;
}
// A brush inside a group stands for the whole group, unless the inside-group modifier is held.
void pick_group(const State &s, PickResult &p)
{
    if (!p.id || shortcut_held("select.inside_group"))
        return;
    for (const auto &group : s.editor.document().entities)
        if (is_editor_brush_group(group) && std::any_of(group.brushes.begin(), group.brushes.end(),
                                                        [&](const auto &brush) { return brush.id == p.id; }))
        {
            p.id = group.id;
            p.face_index = std::numeric_limits<std::size_t>::max();
            return;
        }
}
void group_selection(State &s)
{
    finish_material_stroke(s);
    std::string error;
    if (group_selected_brushes(s.editor, "Brush group", error))
    {
        adopt_group_edit(s);
        RSR_TUT_EVENT("rebuild.editor.grouped");
    }
    else
        s.status = error;
}
void ungroup_selection(State &s)
{
    finish_material_stroke(s);
    std::string error;
    if (ungroup_selected_brushes(s.editor, error))
    {
        adopt_group_edit(s);
        RSR_TUT_EVENT("rebuild.editor.ungrouped");
    }
    else
        s.status = error;
}
// World brushes one by one, every other entity and terrain as a whole; hidden objects stay unselected.
void select_everything(State &s)
{
    const auto &doc = s.editor.document();
    std::vector<ObjectId> ids;
    const auto add = [&](ObjectId id) {
        if (id && !s.hidden_objects.contains(id))
            ids.push_back(id);
    };
    for (const auto &entity : doc.entities)
        if (rb_is_world_class_s3(entity.property("classname")))
            for (const auto &brush : entity.brushes)
                add(brush.id);
        else
            add(entity.id);
    for (const auto &terrain : doc.terrains)
        add(terrain.id);
    if (ids.empty())
    {
        s.status = "Nothing to select.";
        return;
    }
    std::string error;
    if (s.editor.select_many(ids, error))
    {
        selection_changed(s);
        s.status = std::to_string(ids.size()) + " selected.";
    }
    else
        s.status = error;
}
// The browser material on every selected face, one undo step.
void paint_selected_faces(State &s)
{
    finish_material_stroke(s);
    const auto &e = s.edit_ops;
    std::string error;
    bool painted = false;
    s.editor.begin_transaction();
    if (!e.faces.empty())
        painted = s.editor.assign_face_materials(e.faces, s.material, s.editor.revision(), error);
    for (const auto &f : e.mesh_faces)
        if (error.empty())
            painted |= s.editor.assign_mesh_triangle_materials(f.mesh, f.triangles, s.material, error);
    s.editor.end_transaction();
    if (painted)
        changed(s);
    if (!error.empty())
        s.status = error;
    else
        s.status = painted ? "Painted " + s.material + "." : "The faces already use " + s.material + ".";
}
// ---------------------------------------------------------------- rows
struct ContextGlyph
{
    SI studio = SI::None;
    ui::Icon kit = ui::Icon::None;
    ContextGlyph(SI icon) : studio(icon) {}
    ContextGlyph(ui::Icon icon) : kit(icon) {}
    void draw(ImDrawList *d, ImVec2 center, float size, ImU32 color) const
    {
        if (studio != SI::None)
            studio_icon_on(d, studio, center, size, color);
        else
            ui::draw_icon(d, kit, center, size, color);
    }
};
// Room for the glyph in front of a row's text, in the row's own font.
std::string context_indent()
{
    const float space = ImGui::CalcTextSize(" ").x, room = ImGui::GetTextLineHeight() + ui::met().space_s;
    return std::string(std::size_t(std::ceil(room / std::max(space, 1.f))), ' ');
}
void context_row_glyph(ImVec2 p, const ContextGlyph &glyph, bool enabled)
{
    const float line = ImGui::GetTextLineHeight();
    glyph.draw(ImGui::GetWindowDrawList(), {p.x + line * .5f, p.y + line * .5f}, line,
               enabled ? ui::tok().text : ui::tok().faint);
}
bool context_row(const ContextGlyph &glyph, const char *label, const char *shortcut = nullptr, bool enabled = true,
                 bool checked = false)
{
    const auto p = ImGui::GetCursorScreenPos();
    const auto keys = shortcut ? shortcut_label(shortcut) : std::string{};
    const bool picked =
        ImGui::MenuItem((context_indent() + label).c_str(), keys.empty() ? nullptr : keys.c_str(), checked, enabled);
    context_row_glyph(p, glyph, enabled);
    return picked;
}
bool context_submenu(const ContextGlyph &glyph, const char *label)
{
    const auto p = ImGui::GetCursorScreenPos();
    const bool open = ImGui::BeginMenu((context_indent() + label).c_str());
    // The row's glyph belongs to the parent window, not to the submenu that BeginMenu made current.
    if (!open)
        context_row_glyph(p, glyph, true);
    else
    {
        const float line = ImGui::GetTextLineHeight();
        auto *parent = ImGui::GetCurrentWindow()->ParentWindow;
        glyph.draw(parent ? parent->DrawList : ImGui::GetWindowDrawList(), {p.x + line * .5f, p.y + line * .5f}, line,
                   ui::tok().text);
    }
    return open;
}
void context_header(const std::string &text)
{
    ui::push_font_semibold();
    ImGui::PushStyleColor(ImGuiCol_Text, ui::tok().accent);
    ImGui::TextUnformatted(text.c_str());
    ImGui::PopStyleColor();
    ui::pop_font();
}
// Picture above its label. The menu closes when one is clicked, as after a row.
bool context_tile(const char *label, float width, bool enabled,
                  const std::function<void(ImDrawList *, ImVec2, float, ImU32)> &picture)
{
    const auto &t = ui::tok();
    const auto &m = ui::met();
    const float line = ImGui::GetTextLineHeight(), side = line * 1.25f, height = side + line + m.space_s * 2;
    const auto p = ImGui::GetCursorScreenPos();
    ImGui::BeginDisabled(!enabled);
    const bool picked = ImGui::InvisibleButton(label, {width, height});
    const bool hover = ImGui::IsItemHovered();
    ImGui::EndDisabled();
    auto *d = ImGui::GetWindowDrawList();
    const ImU32 ink = enabled ? t.text : t.faint;
    d->AddRectFilled(p, {p.x + width, p.y + height}, hover ? t.hover : t.raised, m.radius_s);
    picture(d, {p.x + width * .5f, p.y + m.space_s + side * .5f}, side, ink);
    d->AddText({p.x + (width - ImGui::CalcTextSize(label).x) * .5f, p.y + height - line - m.space_xs}, ink, label);
    if (picked)
        ImGui::CloseCurrentPopup();
    return picked;
}
float context_tile_width(std::initializer_list<const char *> labels)
{
    float width = 0;
    for (const auto *label : labels)
        width = std::max(width, ImGui::CalcTextSize(label).x);
    return width + ui::met().space_s * 2;
}
// ---------------------------------------------------------------- shapes
// Line drawing of a shape in a 24 unit box: strokes of x, y pairs.
struct ContextShape
{
    const char *label;
    std::vector<std::vector<ImVec2>> strokes;
    void (*place)(State &);
};
const std::vector<ContextShape> &context_shapes()
{
    using K = BrushPrimitiveKind;
    static const std::vector<ContextShape> shapes = [] {
        // Part of an ellipse, in degrees; y grows downwards.
        const auto arc = [](float x, float y, float rx, float ry, float from, float to) {
            std::vector<ImVec2> points;
            for (int i = 0; i <= 16; ++i)
            {
                const float a = (from + (to - from) * float(i) / 16.f) * 3.14159265f / 180.f;
                points.push_back({x + std::cos(a) * rx, y + std::sin(a) * ry});
            }
            return points;
        };
        // Two concentric arcs joined at their ends.
        const auto band = [&](float x, float y, float rx, float ry, float inner, float from, float to) {
            auto outline = arc(x, y, rx, ry, from, to);
            const auto inside = arc(x, y, rx * inner, ry * inner, to, from);
            outline.insert(outline.end(), inside.begin(), inside.end());
            outline.push_back(outline.front());
            return outline;
        };
        return std::vector<ContextShape>{
            {"Box",
             {{{12, 3}, {20, 7.5f}, {20, 16.5f}, {12, 21}, {4, 16.5f}, {4, 7.5f}, {12, 3}},
              {{4, 7.5f}, {12, 12}, {20, 7.5f}},
              {{12, 12}, {12, 21}}},
             [](State &s) { place_box(s); }},
            {"Wedge", {{{3, 19}, {21, 19}, {21, 6}, {3, 19}}}, [](State &s) { studio_geometry(s, false); }},
            {"Cylinder",
             {arc(12, 6, 7, 3, 0, 360), arc(12, 18, 7, 3, 0, 180), {{5, 6}, {5, 18}}, {{19, 6}, {19, 18}}},
             [](State &s) { place_shape(s, K::Cylinder); }},
            {"Stairs",
             {{{3, 20}, {3, 16}, {9, 16}, {9, 11}, {15, 11}, {15, 6}, {21, 6}, {21, 20}, {3, 20}}},
             [](State &s) { studio_geometry(s, true); }},
            {"Arch", {band(12, 18, 9, 12, .6f, 180, 360)}, [](State &s) { place_shape(s, K::Arch); }},
            {"Cone",
             {arc(12, 18, 8, 3, 0, 180), {{4, 18}, {12, 3}, {20, 18}}},
             [](State &s) { place_shape(s, K::Cone); }},
            {"Curved wall", {band(5, 20, 16, 16, .7f, 270, 360)}, [](State &s) { place_shape(s, K::CurvedWall); }}};
    }();
    return shapes;
}
// ---------------------------------------------------------------- menus
bool holds_brushes(State &s, ObjectId id)
{
    if (find_brush(s, id))
        return true;
    const auto *entity = find_entity(s, id);
    return entity && !entity->brushes.empty();
}
std::string context_name(State &s)
{
    const auto &selection = s.editor.selection();
    if (selection.size() != 1)
        return std::to_string(selection.size()) + " objects";
    const auto id = selection.front();
    if (const auto *entity = find_entity(s, id))
    {
        const std::string name(entity->property("targetname")), type(entity->property("classname"));
        return name.empty() ? type : name;
    }
    return (find_mesh(s, id) ? "Terrain " : "Brush ") + std::to_string(id);
}
void context_tool_row(State &s, const ToolDef &tool)
{
    const bool active = tool.active && tool.active(s);
    if (context_row(tool.icon != SI::None ? ContextGlyph(tool.icon) : ContextGlyph(tool.palette_icon),
                    tool.name.c_str(), tool.action.c_str(), true, active))
        invoke_tool(s, tool);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", tool.description.c_str());
}
void context_object(State &s)
{
    using I = ui::Icon;
    const auto selection = s.editor.selection();
    const bool brushes =
        std::any_of(selection.begin(), selection.end(), [&](ObjectId id) { return holds_brushes(s, id); });
    const bool meshes = std::any_of(selection.begin(), selection.end(), [&](ObjectId id) { return find_mesh(s, id); });
    {
        const float width = context_tile_width({"Cut", "Copy", "Paste", "Duplicate", "Delete"});
        const auto tile = [&](const char *label, const ContextGlyph &glyph, bool enabled = true) {
            const bool picked =
                context_tile(label, width, enabled, [&](ImDrawList *d, ImVec2 at, float size, ImU32 ink) {
                    glyph.draw(d, at, size, ink);
                });
            return picked;
        };
        const float gap = ui::met().space_xs;
        if (tile("Cut", SI::Clip))
            clipboard_action(s, ClipboardAction::Cut);
        ImGui::SameLine(0, gap);
        if (tile("Copy", I::Copy))
            clipboard_action(s, ClipboardAction::Copy);
        ImGui::SameLine(0, gap);
        if (tile("Paste", I::File, clipboard_filled()))
            clipboard_action(s, ClipboardAction::Paste);
        ImGui::SameLine(0, gap);
        if (tile("Duplicate", I::Layers))
            clipboard_action(s, ClipboardAction::Duplicate);
        ImGui::SameLine(0, gap);
        if (tile("Delete", I::Trash))
        {
            finish_material_stroke(s);
            s.editor.erase_selection();
            changed(s);
            RSR_TUT_EVENT("rebuild.editor.deleted");
        }
    }
    if (s.editor.selection().empty()) // cut or deleted this frame
        return;
    context_header(context_name(s));
    if (brushes)
    {
        if (context_submenu(SI::Geometry, "Edit shape"))
        {
            if (context_row(SI::Face, "Faces", "tool.faces"))
                set_element_mode(s, ElementMode::Face);
            if (context_row(SI::Vertex, "Edges", "select_mode.edge"))
                set_element_mode(s, ElementMode::Edge);
            if (context_row(SI::Vertex, "Vertices", "select_mode.vertex"))
                set_element_mode(s, ElementMode::Vertex);
            ImGui::Separator();
            if (context_row(SI::Clip, "Clip", "tool.clip"))
                clip_tool(s, true);
            if (context_row(SI::Extrude, "Extrude", "modal.extrude"))
                request_shape(s, ModalOp::Extrude);
            if (context_row(SI::Inset, "Inset", "modal.inset"))
                request_shape(s, ModalOp::Inset);
            if (context_row(SI::Bevel, "Bevel", "modal.bevel"))
                request_shape(s, ModalOp::Bevel);
            ImGui::EndMenu();
        }
    }
    if ((brushes || meshes) &&
        context_row(SI::Paint, "Paint with current material", nullptr, !s.material.empty()))
    {
        finish_material_stroke(s);
        if (s.editor.assign_material(s.material))
        {
            changed(s);
            s.status = "Painted " + s.material + ".";
        }
    }
    const bool grouped = std::any_of(selection.begin(), selection.end(), [&](ObjectId id) {
        const auto *entity = find_entity(s, id);
        return entity && is_editor_brush_group(*entity);
    });
    if (context_row(SI::Objects, "Group", "edit.group", brushes))
        group_selection(s);
    if (context_row(SI::Objects, "Ungroup", "edit.ungroup", grouped || brushes))
        ungroup_selection(s);
    if (context_row(SI::Snap, "Snap to grid", nullptr, s.grid > 0))
    {
        redo_box::snap(s, s.grid);
        changed(s);
    }
    ImGui::Separator();
    if (context_row(I::Maximize, "Frame selection", "view.focus"))
    {
        focus(s);
        RSR_TUT_EVENT("rebuild.editor.framed");
    }
    if (context_row(I::EyeOff, "Hide", "view.hide_selected"))
        hide_selection(s);
    if (context_submenu(SI::Undo, "Reset"))
    {
        if (context_row(SI::Move, "Location", "edit.clear_location"))
            clear_transform(s, transform_keys[0]);
        if (context_row(SI::Rotate, "Rotation", "edit.clear_rotation"))
            clear_transform(s, transform_keys[1]);
        if (context_row(SI::Scale, "Scale", "edit.clear_scale"))
            clear_transform(s, transform_keys[2]);
        ImGui::EndMenu();
    }
    if (brushes && context_row(SI::Geometry, "Moving brush"))
        bind_prop_brushes(s);
    if (ImGui::IsItemHovered() && brushes)
        ImGui::SetTooltip("Turns the selected brushes into 1 brush entity that scripts can move, hide and show");
}
void context_faces(State &s)
{
    const auto &e = s.edit_ops;
    const auto count = e.faces.size() + e.mesh_faces.size();
    const auto &target = context_menu_state().target;
    const auto material = face_material(s, target);
    context_header(count > 1 ? std::to_string(count) + " faces" : material.empty() ? "Face" : "Face, " + material);
    const bool solid = !e.faces.empty();
    if (context_row(SI::Extrude, "Extrude", "modal.extrude", solid))
        request_shape(s, ModalOp::Extrude);
    if (context_row(SI::Inset, "Inset", "modal.inset", solid))
        request_shape(s, ModalOp::Inset);
    ImGui::Separator();
    if (context_row(SI::Paint, "Paint with current material", nullptr, !s.material.empty()))
        paint_selected_faces(s);
    if (context_row(ui::Icon::Eyedropper, "Pick this material", nullptr, !material.empty()))
    {
        s.material = material;
        s.status = "Picked up " + material + ".";
    }
    if (context_row(SI::Sculpt, "Displacement from face", nullptr, solid))
        displacement_from_face(s);
    ImGui::Separator();
    if (context_row(ui::Icon::Maximize, "Frame selection", "view.focus"))
    {
        focus(s);
        RSR_TUT_EVENT("rebuild.editor.framed");
    }
    if (context_row(SI::Box, "Select whole object"))
        set_element_mode(s, ElementMode::Object);
}
void context_terrain(State &s)
{
    context_header("Terrain brush");
    for (const auto &tool : tool_registry())
        if (tool.strip == ToolDef::Terrain && tool.active)
            context_tool_row(s, tool);
    ImGui::Separator();
    const bool idle = !s.terrain_stroke && !s.live_paint_transaction;
    if (context_row(SI::Layer, "Add terrain tile"))
        add_terrain(s);
    if (context_row(SI::Grid, "Stitch terrain tiles"))
        focus_prop_tab(s, PropTab::Authoring);
    if (context_row(SI::Flatten, "Merge overlapping terrain", nullptr,
                    idle && !s.editor.document().terrains.empty()))
        merge_overlapping_terrain(s);
    if (context_row(SI::Wire, "Refine selected terrain", nullptr, idle && selected_terrain(s)))
        refine_selected_terrain(s);
}
void context_empty(State &s)
{
    using I = ui::Icon;
    // What gets armed follows the pointer: it returns to where the menu was asked for.
    const auto here = [] { ImGui::TeleportMousePos(context_menu_state().at); };
    context_header("Add here");
    const auto &shapes = context_shapes();
    float width = 0;
    for (const auto &shape : shapes)
        width = std::max(width, context_tile_width({shape.label}));
    constexpr std::size_t columns = 4;
    for (std::size_t i = 0; i < shapes.size(); ++i)
    {
        if (i % columns)
            ImGui::SameLine(0, ui::met().space_xs);
        const auto &shape = shapes[i];
        if (context_tile(shape.label, width, true, [&](ImDrawList *d, ImVec2 at, float size, ImU32 ink) {
                const float k = size / 24.f;
                for (const auto &stroke : shape.strokes)
                {
                    for (const auto &p : stroke)
                        d->PathLineTo({at.x + (p.x - 12) * k, at.y + (p.y - 12) * k});
                    d->PathStroke(ink, 0, std::max(1.25f, size / 13.5f));
                }
            }))
        {
            shape.place(s);
            here();
        }
    }
    if (context_row(I::Flag, "Player start"))
    {
        place_player_start(s);
        here();
    }
    if (context_row(SI::Light, "Light"))
    {
        place_point_light(s);
        here();
    }
    if (context_submenu(SI::Gameplay, "Gameplay"))
    {
        if (context_row(I::Person, "NPCs and spawn points"))
            place_page(s, 3);
        if (context_row(SI::Box, "Trigger volume"))
        {
            activate_authoring(s, AuthoringMode::None);
            focus_prop_tab(s, PropTab::Triggers);
        }
        if (context_row(SI::Zipline, "Zipline"))
            place_page(s, 1);
        if (context_row(I::Door, "Jump pads and doors"))
            place_traversal(s);
        if (context_row(I::ReAudition, "Sound"))
            place_page(s, 4);
        ImGui::EndMenu();
    }
    if (context_submenu(SI::World, "World"))
    {
        const auto author = [&](AuthoringMode mode) {
            activate_authoring(s, mode);
            focus_prop_tab(s, PropTab::Authoring);
        };
        if (context_row(I::Water, "Water volume"))
            author(AuthoringMode::Water);
        if (context_row(I::ReIgnite, "Particles"))
            author(AuthoringMode::Particles);
        if (context_row(SI::Prop, "Vegetation and scatter"))
            author(AuthoringMode::Vegetation);
        if (context_row(SI::Decal, "Decal"))
            author(AuthoringMode::Decal);
        if (context_row(SI::Layer, "Terrain tile"))
            add_terrain(s);
        ImGui::Separator();
        if (context_row(SI::Sky, "Skybox"))
            place_page(s, 2);
        ImGui::EndMenu();
    }
    ImGui::Separator();
    if (context_row(I::File, "Paste", "edit.paste", clipboard_filled()))
        clipboard_action(s, ClipboardAction::Paste);
    if (context_row(SI::Select, "Select all"))
        select_everything(s);
    if (context_row(I::Eye, "Reveal hidden objects", "view.unhide_all", !s.hidden_objects.empty()))
        unhide_all(s);
    if (context_row(I::Maximize, "Frame whole map", "view.frame_all"))
    {
        frame_all(s);
        RSR_TUT_EVENT("rebuild.editor.framed_all");
    }
}
// Selects what the tap hit and chooses the menu for it. False when the tap means something else.
bool context_menu_open(State &s, PickResult hit)
{
    auto &menu = context_menu_state();
    if (placing(s))
    {
        // As in every placement tool: the right button gives the pointer back.
        end_placement(s);
        s.status = "Placement cancelled.";
        return false;
    }
    if (modal_owns_pointer(s) || s.drag_axis >= 0 || s.trigger_drag_axis >= 0 || s.terrain_stroke ||
        s.live_paint_transaction || s.edit_ops.paint_stroke)
        return false;
    menu.target = hit;
    if (terrain_key_context(s))
    {
        menu.kind = ContextMenuState::Terrain;
        return true;
    }
    if (s.face_mode && (hit.brush_face() || hit.mesh_face()))
    {
        const auto &e = s.edit_ops;
        const bool selected =
            std::any_of(e.faces.begin(), e.faces.end(),
                        [&](const FaceRef &f) { return f.brush_id == hit.id && f.face_index == hit.face_index; }) ||
            std::any_of(e.mesh_faces.begin(), e.mesh_faces.end(), [&](const auto &f) {
                return f.mesh == hit.id && std::find(f.triangles.begin(), f.triangles.end(),
                                                     std::uint32_t(hit.face_index)) != f.triangles.end();
            });
        if (!selected)
            select_face(s, hit, false);
        menu.kind = ContextMenuState::Faces;
        return true;
    }
    pick_group(s, hit);
    if (hit.id)
    {
        if (!move_selected(s, hit.id))
        {
            s.editor.select(hit.id, false);
            selection_changed(s);
        }
        menu.kind = ContextMenuState::Object;
        return true;
    }
    if (!s.editor.selection().empty() || s.selected_face)
    {
        s.editor.clear_selection();
        s.selected_face.reset();
        selection_changed(s);
    }
    menu.kind = ContextMenuState::Empty;
    return true;
}
// tap: what is under the pointer on the frame the menu was asked for.
void context_menu(State &s, const std::optional<PickResult> &tap)
{
    if (tap && context_menu_open(s, *tap))
        ImGui::OpenPopup("##viewport-context");
    const auto &m = ui::met();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {m.space_s, m.space_s});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {m.space_s, m.space_s});
    if (ImGui::BeginPopup("##viewport-context"))
    {
        switch (context_menu_state().kind)
        {
        case ContextMenuState::Object:
            context_object(s);
            break;
        case ContextMenuState::Faces:
            context_faces(s);
            break;
        case ContextMenuState::Terrain:
            context_terrain(s);
            break;
        case ContextMenuState::Empty:
            context_empty(s);
            break;
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar(2);
}
