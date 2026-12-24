// Blender-style editing (state: map_editor_edit_ops_types.inl, keys: engine/keybindings.cpp).
// Modal move/rotate reuse the direct-move preview (s.drag, snap solver, translate_selection) and the gizmo preview
// (s.gizmo_preview, transform_selected_geometry); extrude, inset and bevel are in map_editor_edit_ops_shape.inl; sub-element edits rebuild brushes with move_brush_vertices and
// publish them as one undo step through Editor::replace_brushes.
constexpr double degrees_per_radian = 57.29577951308232;
// Entity keys the editor reads as a point entity's transform (see the model transform reader), with identity values.
struct TransformKey
{
    const char *key;
    const char *identity;
    const char *name;
};
constexpr TransformKey transform_keys[] = {
    {"origin", "0 0 0", "location"}, {"angles", "0 0 0", "rotation"}, {"modelscale", "1", "scale"}};
bool modal_active(const State &s)
{
    return s.edit_ops.modal != ModalOp::None;
}
// The modal owns the pointer while it runs and while the button that ended it is still held (no select, no fly).
bool modal_owns_pointer(const State &s)
{
    unsigned held = 0;
    for (int b = 0; b < ImGuiMouseButton_COUNT; ++b)
        if (ImGui::IsMouseDown(b))
            held |= 1u << b;
    return modal_active(s) || (s.edit_ops.block_buttons & held) != 0;
}
// Number keys belong to the terrain brushes while a terrain tool or the Terrain workspace is active.
bool terrain_key_context(const State &s)
{
    return s.sculpt_mode || s.material_paint_mode || s.authoring == AuthoringMode::TerrainPaint ||
           map_layout::active_workspace() == map_layout::Workspace::Terrain;
}
Vec3 world_axis(int a)
{
    return {a == 0 ? 1. : 0., a == 1 ? 1. : 0., a == 2 ? 1. : 0.};
}
const char *axis_name(int a)
{
    return a == 0 ? "X" : a == 1 ? "Y" : "Z";
}
const char *plane_name(int normal)
{
    return normal == 0 ? "ZY" : normal == 1 ? "XZ" : "XY";
}
bool same_position(Vec3 a, Vec3 b)
{
    return length(a - b) <= brush_vertex_tolerance;
}
Vec3 cursor_ray_at(const State &s, ImVec2 mouse, ImVec2 origin, ImVec2 size)
{
    const double x = (mouse.x - origin.x - size.x * .5) / (size.y * .8660254),
                 y = -(mouse.y - origin.y - size.y * .5) / (size.y * .8660254);
    return normalized(s.camera.forward() + s.camera.right() * x + s.camera.up() * y);
}
Vec3 rotate_about(Vec3 p, Vec3 pivot, Vec3 axis, double degrees)
{
    const double r = degrees / degrees_per_radian, c = std::cos(r), si = std::sin(r);
    const Vec3 v = p - pivot;
    return pivot + v * c + cross(axis, v) * si + axis * (dot(axis, v) * (1 - c));
}
Vec3 element_transform(const EditOps &e, ModalOp op, Vec3 p)
{
    if (op == ModalOp::Scale)
    {
        const Vec3 v = p - e.pivot;
        return e.pivot + Vec3{v.x * e.scale.x, v.y * e.scale.y, v.z * e.scale.z};
    }
    return op == ModalOp::Rotate ? rotate_about(p, e.pivot, e.axis, e.degrees) : p + e.delta;
}
// Axis-angle as the Euler degrees of transform_selected_geometry (p' = Rz*Ry*Rx*p): column c of R is the image of basis
// c.
Vec3 euler_degrees(Vec3 axis, double degrees)
{
    const Vec3 X = rotate_about({1, 0, 0}, {}, axis, degrees), Y = rotate_about({0, 1, 0}, {}, axis, degrees),
               Z = rotate_about({0, 0, 1}, {}, axis, degrees);
    const double sine = std::clamp(-X.z, -1., 1.), beta = std::asin(sine);
    double alpha = 0, gamma = 0;
    if (std::abs(sine) < 1 - 1e-12)
    {
        alpha = std::atan2(Y.z, Z.z);
        gamma = std::atan2(X.y, X.x);
    }
    else
        gamma = std::atan2(-Y.x, Y.y);
    return Vec3{alpha, beta, gamma} * degrees_per_radian;
}
// Brushes open for sub-element editing: selected brushes, every brush of a selected brush entity, and the
// owners of selected elements; hidden brushes stay closed.
const std::vector<EditOps::EditBrush> &edit_brushes(State &s)
{
    auto &e = s.edit_ops;
    if (e.cache_revision == s.editor.revision() && e.cache_selection == s.editor.selection_revision() &&
        e.cache_serial == e.elements_serial)
        return e.brushes;
    e.cache_revision = s.editor.revision();
    e.cache_selection = s.editor.selection_revision();
    e.cache_serial = e.elements_serial;
    e.brushes.clear();
    std::unordered_set<ObjectId> owners;
    for (const auto &el : e.elements)
        owners.insert(el.brush);
    std::string error;
    for (const auto &entity : s.editor.document().entities)
    {
        const bool whole = selected(s, entity.id) && !rb_is_world_class_s3(entity.property("classname"));
        for (const auto &b : entity.brushes)
            if ((whole || selected(s, b.id) || owners.contains(b.id)) && !s.hidden_objects.contains(b.id))
            {
                EditOps::EditBrush open;
                open.id = b.id;
                if (polygons(b, open.faces, error))
                    e.brushes.push_back(std::move(open));
            }
    }
    return e.brushes;
}
std::vector<Vec3> moving_points(const EditOps &e, ObjectId brush)
{
    std::vector<Vec3> out;
    for (const auto &el : e.elements)
        if (el.brush == brush)
            for (auto p : el.points)
                if (std::none_of(out.begin(), out.end(), [&](Vec3 q) { return same_position(p, q); }))
                    out.push_back(p);
    return out;
}
bool same_element(const ElementPick &a, const ElementPick &b)
{
    return a.brush == b.brush && a.points.size() == b.points.size() &&
           std::all_of(b.points.begin(), b.points.end(), [&](Vec3 p) {
               return std::any_of(a.points.begin(), a.points.end(), [&](Vec3 q) { return same_position(p, q); });
           });
}
void toggle_element(EditOps &e, ElementPick pick, bool additive)
{
    auto it =
        std::find_if(e.elements.begin(), e.elements.end(), [&](const ElementPick &x) { return same_element(x, pick); });
    if (!additive)
        e.elements.assign(1, std::move(pick));
    else if (it != e.elements.end())
        e.elements.erase(it);
    else
        e.elements.push_back(std::move(pick));
    ++e.elements_serial;
}
void set_element_mode(State &s, ElementMode mode)
{
    auto &e = s.edit_ops;
    activate_authoring(s, AuthoringMode::None);
    e.mode = mode;
    e.elements.clear();
    ++e.elements_serial;
    e.faces.clear();
    e.mesh_faces.clear();
    s.face_mode = mode == ElementMode::Face;
    const char *names[] = {"Object mode", "Vertex select", "Edge select", "Face select"};
    s.status = mode == ElementMode::Object
                   ? std::string(names[0])
                   : std::string(names[int(mode)]) + ": click elements of the selected brushes (" +
                         shortcut_label("select.toggle") + " adds). " + shortcut_hint("Move", "modal.move") + ", " +
                         shortcut_hint("rotate", "modal.rotate") + ".";
}
// Screen distance within which a click picks a vertex or edge; the hover ring in draw_edit_ops uses the same reach.
float element_reach()
{
    return studio_px(20);
}
// Vertex / edge mode click: nearest projected element of the open brushes; otherwise open the brush under the cursor.
void pick_element(State &s, ImVec2 mouse, ImVec2 origin, ImVec2 size, bool additive)
{
    auto &e = s.edit_ops;
    const float reach = element_reach();
    ElementPick best;
    float best_distance = reach;
    double best_depth = 1e300;
    auto consider = [&](ObjectId brush, std::vector<Vec3> points, float distance) {
        Vec3 mid{};
        for (auto p : points)
            mid = mid + p;
        mid = mid * (1. / double(points.size()));
        const double depth = dot(mid - s.camera.eye, s.camera.forward());
        if (distance < best_distance - 1 || (distance <= best_distance + 1 && depth < best_depth && distance < reach))
        {
            best_distance = distance;
            best_depth = depth;
            best = {brush, std::move(points)};
        }
    };
    for (const auto &b : edit_brushes(s))
        for (const auto &f : b.faces)
            for (std::size_t i = 0; i < f.vertices.size(); ++i)
            {
                const Vec3 a = f.vertices[i], c = f.vertices[(i + 1) % f.vertices.size()];
                ImVec2 pa, pc;
                if (!project(s.camera, a, origin, size, pa))
                    continue;
                if (e.mode == ElementMode::Vertex)
                    consider(b.id, {a}, std::hypot(pa.x - mouse.x, pa.y - mouse.y));
                else if (project(s.camera, c, origin, size, pc))
                    consider(b.id, {a, c}, segment_distance(mouse, pa, pc));
            }
    if (best.brush)
    {
        toggle_element(e, std::move(best), additive);
        return;
    }
    auto hit = pick_surface(s.geometry(), s.camera.eye, cursor_ray_at(s, mouse, origin, size), s.camera.forward(),
                            nullptr, false);
    // A repeat click opens the next brush behind the one the last click opened.
    if (!additive && click_repeats(s, mouse) && move_selected(s, s.click_cycle.id))
    {
        std::vector<PickResult> hits;
        pick_surface(s.geometry(), s.camera.eye, cursor_ray_at(s, mouse, origin, size), s.camera.forward(), nullptr,
                     false, nullptr, &hits);
        std::erase_if(hits, [](const PickResult &h) { return !h.brush_face(); });
        distinct_picks(hits, false);
        if (const auto at = find_pick(hits, s.click_cycle, false); at < hits.size())
            hit = hits[(at + 1) % hits.size()];
    }
    if (hit.brush_face())
    {
        s.editor.select(hit.id, additive);
        selection_changed(s);
        if (!additive)
            remember_click(s, mouse, hit);
        s.status = "Brush #" + std::to_string(hit.id) + " open for " +
                   (e.mode == ElementMode::Vertex ? "vertex" : "edge") + " editing.";
    }
    else if (!additive && !e.elements.empty())
    {
        e.elements.clear();
        ++e.elements_serial;
    }
}
const char *shape_name(ModalOp op);
const char *modal_name(ModalOp op)
{
    return op == ModalOp::Move ? "Move" : op == ModalOp::Rotate ? "Rotate" : op == ModalOp::Scale ? "Scale" : shape_name(op);
}
void begin_modal(State &s, ModalOp op, ImVec2 origin, ImVec2 size)
{
    auto &e = s.edit_ops;
    const auto &io = ImGui::GetIO();
    e.modal_elements = e.mode != ElementMode::Object;
    if (e.modal_elements)
    {
        std::vector<Vec3> unique;
        for (const auto &el : e.elements)
            for (auto p : el.points)
                if (std::none_of(unique.begin(), unique.end(), [&](Vec3 q) { return same_position(p, q); }))
                    unique.push_back(p);
        if (unique.empty())
        {
            s.status = "Select vertices, edges or faces first.";
            return;
        }
        Vec3 sum{};
        for (auto p : unique)
            sum = sum + p;
        e.pivot = sum * (1. / double(unique.size()));
    }
    else
    {
        if (s.editor.selection().empty())
        {
            s.status = "Nothing selected.";
            return;
        }
        if (!s.geometry().selected)
        {
            s.status = "The selection is still loading.";
            return;
        }
        e.pivot = (s.geometry().low + s.geometry().high) * .5;
        if (op == ModalOp::Move)
        {
            prepare_move_snap(s);
            s.drag = {};
        }
        else
        {
            s.gizmo_preview = {};
            s.gizmo_preview.pivot = e.pivot;
            s.gizmo_preview.active = true;
        }
    }
    e.modal = op;
    e.lock_axis = e.lock_plane = -1;
    e.delta = {};
    e.degrees = 0;
    e.angle_total = 0;
    e.axis = s.camera.forward();
    e.scale = {1, 1, 1};
    e.typed.clear();
    e.typed_only = false;
    e.armed = {};
    e.mouse_start = io.MousePos;
    e.modal_revision = s.editor.revision();
    ImVec2 center;
    e.angle_last = project(s.camera, e.pivot, origin, size, center)
                       ? std::atan2(io.MousePos.y - center.y, io.MousePos.x - center.x)
                       : 0.;
    s.status = modal_name(op);
}
void apply_element_edit(State &s, ModalOp op)
{
    auto &e = s.edit_ops;
    const auto token = redo_box::begin(s);
    const auto elements_before = e.elements;
    const auto transform = [&](Vec3 p) {
        return element_transform(e, op, p);
    };
    std::unordered_set<ObjectId> owners;
    for (const auto &el : e.elements)
        owners.insert(el.brush);
    std::vector<Brush> edited;
    std::string error;
    for (const auto &entity : s.editor.document().entities)
        for (const auto &b : entity.brushes)
            if (owners.contains(b.id))
            {
                Brush out;
                if (move_brush_vertices(b, moving_points(e, b.id), transform, out, error))
                    edited.push_back(std::move(out));
                else if (!error.empty())
                {
                    s.status = "Brush #" + std::to_string(b.id) + ": " + error;
                    return;
                }
            }
    if (edited.empty())
    {
        s.status = "Nothing changed.";
        return;
    }
    const auto count = edited.size();
    if (!s.editor.replace_brushes(std::move(edited), error))
    {
        s.status = error.empty() ? "Nothing changed." : error;
        return;
    }
    for (auto &el : e.elements)
        for (auto &p : el.points)
            p = transform(p);
    ++e.elements_serial;
    changed(s);
    s.status = std::to_string(count) + (count == 1 ? " brush" : " brushes") + " edited. " +
               shortcut_hint("Undo", "edit.undo") + ".";
    // Adjust last operation: the same picked vertices, edges or faces moved or turned by the edited amount.
    using redo_box::number;
    const bool turn = op == ModalOp::Rotate, resize = op == ModalOp::Scale;
    const double step = s.grid > 0 ? s.grid : 1;
    std::vector<redo_box::Field> fields;
    if (turn)
        fields.push_back(number("Angle", e.degrees, "\xC2\xB0", 1));
    else if (resize)
        fields = {number("Scale X", e.scale.x, {}, .01, geometry_min_scale, geometry_max_scale),
                  number("Y", e.scale.y, {}, .01, geometry_min_scale, geometry_max_scale),
                  number("Z", e.scale.z, {}, .01, geometry_min_scale, geometry_max_scale)};
    else
        fields = {number("Move X", e.delta.x, "u", step / 8), number("Y", e.delta.y, "u", step / 8),
                  number("Z", e.delta.z, "u", step / 8)};
    redo_box::offer(s, token, modal_name(op), std::move(fields),
                    [op, turn, resize, elements_before, pivot = e.pivot, axis = e.axis](
                        State &st, const std::vector<redo_box::Field> &f, std::string &error) {
                        auto &x = st.edit_ops;
                        x.elements = elements_before;
                        ++x.elements_serial;
                        x.pivot = pivot;
                        x.axis = axis;
                        if (turn)
                            x.degrees = f[0].value;
                        else if (resize)
                            x.scale = {f[0].value, f[1].value, f[2].value};
                        else
                            x.delta = {f[0].value, f[1].value, f[2].value};
                        const auto revision = st.editor.revision();
                        apply_element_edit(st, op);
                        if (st.editor.revision() != revision)
                            return true;
                        if (st.status != "Nothing changed.")
                            error = st.status;
                        return false;
                    });
}
void end_modal(State &s, bool apply);
void draw_world_line(const State &s, ImDrawList *draw, ImVec2 origin, ImVec2 size, Vec3 a, Vec3 b, ImU32 color,
                     float width);
#include "map_editor_typed_transform.inl"
#include "map_editor_edit_ops_shape.inl"
void end_modal(State &s, bool apply)
{
    auto &e = s.edit_ops;
    const auto op = e.modal;
    e.modal = ModalOp::None;
    e.gizmo_drag = false;
    // Whatever button ended the modal (any confirm or cancel binding) is swallowed until released.
    for (int b = 0; b < ImGuiMouseButton_COUNT; ++b)
        if (ImGui::IsMouseDown(b))
            e.block_buttons |= 1u << b;
    if (shape_op(op))
    {
        if (apply)
            apply_shape(s, op);
    }
    else if (e.modal_elements)
    {
        if (apply)
            apply_element_edit(s, op);
    }
    else if (op == ModalOp::Move)
    {
        if (apply && length(s.drag) > 1e-10)
        {
            if (redo_box::move(s, s.drag))
            {
                changed(s);
                s.status = "Moved. " + shortcut_hint("Undo", "edit.undo") + ".";
            }
            else
                s.status = "Move refused: the result would be invalid at engine precision.";
        }
        clear_direct_move(s);
    }
    else
    {
        if (apply)
        {
            GeometryTransformOptions options;
            options.pivot = s.gizmo_preview.pivot;
            options.rotation_degrees = s.gizmo_preview.rotation;
            options.scale = s.gizmo_preview.scale;
            GeometryTransformStats stats;
            std::string error;
            if (redo_box::transform(s, options, stats, error))
            {
                changed(s);
                s.status = op == ModalOp::Scale ? transform_summary(stats)
                                                : "Rotated. " + shortcut_hint("Undo", "edit.undo") + ".";
            }
            else
                s.status = error.empty() ? "Nothing changed." : error;
        }
        s.gizmo_preview = {};
    }
    if (!apply)
        s.status = std::string(modal_name(op)) + " canceled.";
}
void update_modal(State &s, ImVec2 origin, ImVec2 size)
{
    auto &e = s.edit_ops;
    const auto &io = ImGui::GetIO();
    if (io.AppFocusLost || s.flying || s.editor.revision() != e.modal_revision)
    {
        end_modal(s, false);
        return;
    }
    if (shortcut_pressed("modal.cancel"))
    {
        end_modal(s, false);
        return;
    }
    if (shortcut_pressed("edit.cancel"))
    {
        end_modal(s, false);
        return;
    }
    if (shape_op(e.modal))
    {
        update_shape(s, origin, size);
        return;
    }
    const char *axis_ids[] = {"modal.axis_x", "modal.axis_y", "modal.axis_z"};
    const char *plane_ids[] = {"modal.plane_yz", "modal.plane_xz", "modal.plane_xy"};
    for (int a = 0; a < 3; ++a)
    {
        if (shortcut_pressed(axis_ids[a]))
        {
            e.lock_axis = e.lock_axis == a ? -1 : a;
            e.lock_plane = -1;
        }
        if (shortcut_pressed(plane_ids[a]))
        {
            e.lock_plane = e.lock_plane == a ? -1 : a;
            e.lock_axis = -1;
        }
    }
    const Vec3 forward = s.camera.forward();
    if (type_number_keys(e.typed) && e.gizmo_drag)
    {
        // Typing during a handle drag: letting go no longer applies, Enter or a click does.
        e.gizmo_drag = false;
        e.typed_only = true;
    }
    if (typed_transform(s, origin, size))
    {
    }
    else if (e.modal == ModalOp::Move)
    {
        if (Vec3 d; modal_mouse_delta(s, origin, size, d))
            e.delta = d;
        auto options = drag_snap_options(s);
        if (e.lock_axis >= 0)
        {
            options.axes = {false, false, false};
            options.axes[std::size_t(e.lock_axis)] = true;
        }
        else if (e.lock_plane >= 0)
            options.axes[std::size_t(e.lock_plane)] = false;
        if (e.modal_elements)
        {
            if (options.grid)
            {
                const double g = options.grid_size;
                for (int a = 0; a < 3; ++a)
                    if (options.axes[std::size_t(a)])
                    {
                        double &c = a == 0 ? e.delta.x : a == 1 ? e.delta.y : e.delta.z;
                        c = std::round(c / g) * g;
                    }
            }
        }
        else
        {
            std::string error;
            Vec3 snapped;
            if (!snap_drag(s, e.delta, options, snapped, error))
                s.status = error;
            else
            {
                // Resolve against solids along the locked axis, within the locked plane, or freely.
                std::array<Vec3, 3> span;
                std::size_t count = 0;
                for (int a = 0; a < 3; ++a)
                    if (e.lock_axis >= 0 ? a == e.lock_axis : a != e.lock_plane)
                        span[count++] = world_axis(a);
                s.drag = solid_drag(s, snapped, std::span<const Vec3>(span.data(), count));
            }
        }
    }
    else
    {
        ImVec2 center;
        if (project(s.camera, e.pivot, origin, size, center))
        {
            const double angle = std::atan2(io.MousePos.y - center.y, io.MousePos.x - center.x);
            e.angle_total += std::remainder(angle - e.angle_last, 2 * std::acos(-1.));
            e.angle_last = angle;
        }
        const int locked = e.lock_axis >= 0 ? e.lock_axis : e.lock_plane;
        e.axis = locked >= 0 ? world_axis(locked) : forward;
        double degrees = e.angle_total * degrees_per_radian * (dot(e.axis, forward) > 0 ? 1 : -1);
        if (const double step = s.effects.rotate_snap_degrees; step > 0 && shortcut_held("gizmo.snap"))
            degrees = std::round(degrees / step) * step;
        e.degrees = degrees;
        if (!e.modal_elements)
            s.gizmo_preview.rotation = locked >= 0 ? e.axis * degrees : euler_degrees(e.axis, degrees);
    }
    if (e.gizmo_drag)
    {
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
        {
            const bool dragged = ImGui::IsMouseDragPastThreshold(ImGuiMouseButton_Left);
            const auto op = e.modal;
            end_modal(s, dragged);
            if (!dragged)
                arm_handle(s, op, e.lock_axis);
        }
    }
    else if (shortcut_pressed("modal.confirm"))
    {
        if (const auto refusal = typed_refusal(e); refusal.empty())
            end_modal(s, true);
        else
            s.status = refusal;
    }
}
// Gizmo on the picked vertices/edges: arrows (rings in Rotate mode) at their centre. Dragging a handle runs the
// axis-locked modal edit, applied on release. Returns the handle under the mouse, -1 for none; draws when draw is set.
int element_gizmo(const State &s, ImDrawList *draw, ImVec2 origin, ImVec2 size, ImVec2 mouse)
{
    const auto &e = s.edit_ops;
    if (e.mode == ElementMode::Object || e.elements.empty() || e.overlays_hidden || s.flying)
        return -1;
    if (e.modal != ModalOp::None && !e.gizmo_drag)
        return -1;
    Vec3 center{};
    if (e.modal != ModalOp::None)
        center = element_transform(e, e.modal, e.pivot);
    else
    {
        std::vector<Vec3> unique;
        for (const auto &el : e.elements)
            for (auto p : el.points)
                if (std::none_of(unique.begin(), unique.end(), [&](Vec3 q) { return same_position(p, q); }))
                    unique.push_back(p);
        if (unique.empty())
            return -1;
        for (auto p : unique)
            center = center + p;
        center = center * (1. / double(unique.size()));
    }
    ImVec2 base;
    if (!project(s.camera, center, origin, size, base))
        return -1;
    const bool rings = e.modal != ModalOp::None ? e.modal == ModalOp::Rotate : s.gizmo_mode == MapGizmoMode::Rotate;
    if (rings)
        return rotate_sphere_gizmo(s.camera, center, origin, size, draw, mouse, !e.gizmo_drag,
                                   e.gizmo_drag ? e.lock_axis : -1)
            .hot;
    if (e.gizmo_drag && e.lock_axis < 0)
        return -1;
    return draw_move_handles(rebuild_gizmo_view(s.camera, origin, size), center, draw, mouse, true,
                             e.gizmo_drag ? e.lock_axis : -1, {.hide_inactive = true})
        .hot;
}
void hide_selection(State &s)
{
    if (s.editor.selection().empty())
    {
        s.status = "Nothing selected to hide.";
        return;
    }
    const auto count = s.editor.selection().size();
    for (auto id : s.editor.selection())
        s.hidden_objects.insert(id);
    s.editor.clear_selection();
    s.selected_face.reset();
    s.edit_ops.elements.clear();
    ++s.edit_ops.elements_serial;
    ++s.visibility_generation;
    s.rebuild = true;
    selection_changed(s);
    s.status = std::to_string(count) + " hidden. " + shortcut_hint("Reveal all", "view.unhide_all") + ".";
}
void unhide_all(State &s)
{
    if (s.hidden_objects.empty())
    {
        s.status = "Nothing is hidden.";
        return;
    }
    const auto count = s.hidden_objects.size();
    s.hidden_objects.clear();
    ++s.visibility_generation;
    s.rebuild = true;
    s.status = std::to_string(count) + " revealed.";
}
// Overlays: grid, guides, labels, gizmos and element wireframes; geometry stays.
void toggle_overlays(State &s)
{
    auto &e = s.edit_ops;
    e.overlays_hidden = !e.overlays_hidden;
    if (e.overlays_hidden)
    {
        e.saved_grid = s.show_grid;
        e.saved_labels = s.show_marker_labels;
        s.show_grid = false;
        s.show_marker_labels = false;
    }
    else
    {
        s.show_grid = e.saved_grid;
        s.show_marker_labels = e.saved_labels;
    }
    refresh_background_grid(s);
    s.status = e.overlays_hidden ? "Overlays hidden." : "Overlays shown.";
}
// Alt+G / Alt+R / Alt+S: reset a transform key of the selected point entities (one undo step).
void clear_transform(State &s, const TransformKey &key)
{
    std::vector<ObjectId> targets;
    for (auto id : s.editor.selection())
        if (const Entity *entity = find_entity(s, id); entity && entity->brushes.empty())
        {
            const auto value = entity->property(key.key);
            if (!value.empty() && value != key.identity)
                targets.push_back(id);
        }
    if (targets.empty())
    {
        s.status = std::string("No selected point entity has a ") + key.name +
                   " to clear. Brushes and meshes are stored in world space.";
        return;
    }
    std::size_t done = 0;
    s.editor.begin_transaction();
    for (auto id : targets)
        done += s.editor.set_entity_property(id, key.key, key.identity) ? 1 : 0;
    s.editor.end_transaction();
    if (done)
    {
        changed(s);
        selection_changed(s);
    }
    s.status = "Cleared " + std::string(key.name) + " of " + std::to_string(done) +
               (done == 1 ? " entity. " : " entities. ") + shortcut_hint("Undo", "edit.undo") + ".";
}
// Defined in map_editor_tools.inl (the tool registry and the face, paint and clip tools).
void clip_input(State &s, bool &hovered, ImVec2 origin, ImVec2 size);
void draw_clip_preview(State &s, ImDrawList *draw, ImVec2 origin, ImVec2 size);
void end_paint_stroke(State &s);
#include "map_editor_element_box.inl"
void edit_ops_input(State &s, bool &hovered, ImVec2 origin, ImVec2 size)
{
    auto &e = s.edit_ops;
    const auto &io = ImGui::GetIO();
    end_paint_stroke(s);
    // The element mode follows the tools that own the viewport click (face tool, paint, sculpt, authoring).
    const auto previous = e.mode;
    if (s.face_mode)
        e.mode = ElementMode::Face;
    else if (e.mode == ElementMode::Face || s.paint_mode || s.sculpt_mode || s.material_paint_mode ||
             s.authoring != AuthoringMode::None)
        e.mode = ElementMode::Object;
    if (e.mode != previous)
    {
        e.elements.clear();
        ++e.elements_serial;
        e.faces.clear();
        e.mesh_faces.clear();
    }
    for (int b = 0; b < ImGuiMouseButton_COUNT; ++b)
        if (e.block_buttons & (1u << b))
        {
            if (ImGui::IsMouseDown(b))
                hovered = false;
            else
                e.block_buttons &= ~(1u << b);
        }
    if (e.modal != ModalOp::None)
    {
        // The modal scope is per frame: it must be live before update_modal reads confirm, cancel and the locks.
        map_shortcuts_set_modal(true);
        if (shape_op(e.modal) && !e.shape.dragging)
        {
            e.mouse_start = io.MousePos;
            e.shape.dragging = hovered;
        }
        update_modal(s, origin, size);
        hovered = false;
        map_shortcuts_set_modal(e.modal != ModalOp::None);
        return;
    }
    map_shortcuts_set_modal(false);
    element_box_update(s, origin, size);
    if (const auto op = std::exchange(e.shape.pending, ModalOp::None); op != ModalOp::None && !s.flying)
    {
        begin_shape(s, op);
        if (e.modal != ModalOp::None)
        {
            hovered = false;
            map_shortcuts_set_modal(true);
            return;
        }
    }
    if (!hovered || s.flying || io.WantTextInput || s.drag_axis >= 0 || s.gizmo_transform_drag || s.terrain_stroke ||
        s.authoring_drag || s.live_paint_transaction)
        return;
    if (e.clip)
    {
        map_shortcuts_set_scope("viewport.clip", true);
        clip_input(s, hovered, origin, size);
        if (!e.clip)
            return;
    }
    if (shortcut_pressed("view.hide_selected"))
        hide_selection(s);
    if (shortcut_pressed("view.unhide_all"))
        unhide_all(s);
    if (shortcut_pressed("view.overlays"))
        toggle_overlays(s);
    const char *clear_ids[] = {"edit.clear_location", "edit.clear_rotation", "edit.clear_scale"};
    for (std::size_t i = 0; i < std::size(clear_ids); ++i)
        if (shortcut_pressed(clear_ids[i]))
            clear_transform(s, transform_keys[i]);
    if (owns_turn_keys(s))
    {
    }
    else if (shortcut_pressed("modal.move"))
        begin_modal(s, ModalOp::Move, origin, size);
    else if (shortcut_pressed("modal.rotate"))
        begin_modal(s, ModalOp::Rotate, origin, size);
    if (e.modal != ModalOp::None)
    {
        hovered = false;
        map_shortcuts_set_modal(true);
        return;
    }
    if ((e.mode == ElementMode::Vertex || e.mode == ElementMode::Edge) && shortcut_pressed("edit.cancel"))
    {
        set_element_mode(s, ElementMode::Object);
        return;
    }
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
    {
        const bool additive = select_additive();
        if (const int axis = element_gizmo(s, nullptr, origin, size, io.MousePos); axis >= 0)
        {
            begin_modal(s, s.gizmo_mode == MapGizmoMode::Rotate ? ModalOp::Rotate : ModalOp::Move, origin, size);
            if (e.modal != ModalOp::None)
            {
                e.lock_axis = axis;
                e.gizmo_drag = true;
            }
            hovered = false;
            return;
        }
        if (element_box_mode(e))
        {
            // A click picks on release (pick_element); a drag becomes a box select.
            element_box_begin(s, io.MousePos, additive);
            hovered = false;
        }
    }
}
// World-space line clipped to the near plane of project() (depth >= 1).
void draw_world_line(const State &s, ImDrawList *draw, ImVec2 origin, ImVec2 size, Vec3 a, Vec3 b, ImU32 color,
                     float width)
{
    const Vec3 f = s.camera.forward();
    const double near_depth = 1.001, za = dot(a - s.camera.eye, f), zb = dot(b - s.camera.eye, f);
    if (za < near_depth && zb < near_depth)
        return;
    if (za < near_depth)
        a = a + (b - a) * ((near_depth - za) / (zb - za));
    else if (zb < near_depth)
        b = b + (a - b) * ((near_depth - zb) / (za - zb));
    ImVec2 pa, pb;
    if (project(s.camera, a, origin, size, pa) && project(s.camera, b, origin, size, pb))
        draw->AddLine(pa, pb, color, width);
}
void draw_edit_ops(State &s, ImDrawList *draw, ImVec2 origin, ImVec2 size)
{
    auto &e = s.edit_ops;
    const auto &t = ui::tok();
    const bool live = e.modal != ModalOp::None && e.modal_elements;
    const auto op = e.modal;
    if (!e.overlays_hidden)
        draw_clip_preview(s, draw, origin, size);
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    ImVec2 nearest{};
    float nearest_distance = live ? 0.f : element_reach();
    bool has_nearest = false;
    if (e.mode != ElementMode::Object && !e.overlays_hidden)
        for (const auto &b : edit_brushes(s))
        {
            const auto moving = moving_points(e, b.id);
            auto picked = [&](Vec3 p) {
                return std::any_of(moving.begin(), moving.end(), [&](Vec3 q) { return same_position(p, q); });
            };
            auto at = [&](Vec3 p) {
                return live && picked(p) ? element_transform(e, op, p) : p;
            };
            if (e.mode == ElementMode::Face)
                for (const auto &el : e.elements)
                    if (el.brush == b.id)
                    {
                        std::vector<ImVec2> polygon;
                        bool visible = true;
                        for (auto p : el.points)
                        {
                            ImVec2 q;
                            if (!project(s.camera, at(p), origin, size, q))
                            {
                                visible = false;
                                break;
                            }
                            polygon.push_back(q);
                        }
                        if (visible && polygon.size() >= 3)
                            draw->AddConvexPolyFilled(polygon.data(), int(polygon.size()),
                                                      ui::with_alpha(t.accent, .3f));
                    }
            std::vector<Vec3> corners;
            for (const auto &f : b.faces)
                for (std::size_t i = 0; i < f.vertices.size(); ++i)
                {
                    const Vec3 a = f.vertices[i], c = f.vertices[(i + 1) % f.vertices.size()];
                    const bool hot = picked(a) && picked(c);
                    draw_world_line(s, draw, origin, size, at(a), at(c), hot ? t.accent : ui::with_alpha(t.text, .55f),
                                    hot ? studio_px(2.5f) : studio_px(1));
                    if (std::none_of(corners.begin(), corners.end(), [&](Vec3 q) { return same_position(a, q); }))
                        corners.push_back(a);
                }
            if (e.mode == ElementMode::Vertex)
            {
                // Handles with a dark rim so they read on any face colour; the corner a click would pick gets a ring.
                for (auto p : corners)
                {
                    ImVec2 q;
                    if (!project(s.camera, at(p), origin, size, q))
                        continue;
                    const bool on = picked(p);
                    const float r = studio_px(on ? 7.f : 5.f), rim = studio_px(1.5f);
                    draw->AddRectFilled({q.x - r - rim, q.y - r - rim}, {q.x + r + rim, q.y + r + rim},
                                        IM_COL32(0, 0, 0, 200));
                    draw->AddRectFilled({q.x - r, q.y - r}, {q.x + r, q.y + r}, on ? t.accent : t.text);
                    if (const float d = std::hypot(q.x - mouse.x, q.y - mouse.y); d < nearest_distance)
                    {
                        nearest_distance = d;
                        nearest = q;
                        has_nearest = true;
                    }
                }
            }
        }
    if (has_nearest && element_gizmo(s, nullptr, origin, size, mouse) < 0)
        draw->AddCircle(nearest, studio_px(12), t.accent, 0, studio_px(2));
    element_gizmo(s, draw, origin, size, ImGui::GetIO().MousePos);
    draw_element_box(s, draw);
    if (e.modal == ModalOp::None)
        return;
    if (shape_op(e.modal))
    {
        draw_shape_preview(s, draw, origin, size);
        return;
    }
    // Constraint guides through the (moved) pivot, in the gizmo axis colours.
    const Vec3 pivot = e.modal == ModalOp::Move ? e.pivot + (e.modal_elements ? e.delta : s.drag) : e.pivot;
    const double reach = std::max(1., length(pivot - s.camera.eye)) * 16;
    auto guide = [&](int a) {
        const Vec3 d = world_axis(a) * reach;
        draw_world_line(s, draw, origin, size, pivot - d, pivot + d, axis_colors[a], studio_px(1.5f));
    };
    if (e.lock_axis >= 0)
        guide(e.lock_axis);
    else if (e.lock_plane >= 0)
    {
        for (int a = 0; a < 3; ++a)
            if (a != e.lock_plane)
                guide(a);
    }
    if (e.modal == ModalOp::Rotate)
    {
        ImVec2 c;
        if (project(s.camera, e.pivot, origin, size, c))
            draw->AddLine(c, ImGui::GetIO().MousePos, ui::with_alpha(t.text, .6f), studio_px(1));
    }
}
