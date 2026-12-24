// Values typed while moving, rotating or scaling (included by map_editor_edit_ops.inl). A typed number replaces what
// the mouse gives, exactly: no grid, no object snapping, no collision. Every way into a transform ends in the modal
// operation: G and R directly, a gizmo handle once a number is typed while it is dragged or after it was clicked.
ModalOp gizmo_op(MapGizmoMode mode)
{
    return mode == MapGizmoMode::Rotate ? ModalOp::Rotate : mode == MapGizmoMode::Scale ? ModalOp::Scale : ModalOp::Move;
}
// Mouse movement since the operation started, in world units: on the locked plane, along the locked axis, or on the
// view plane. False when the mouse ray misses that plane.
bool modal_mouse_delta(const State &s, ImVec2 origin, ImVec2 size, Vec3 &delta)
{
    const auto &e = s.edit_ops;
    const Vec3 forward = s.camera.forward();
    // For an axis the plane containing it that faces the camera.
    Vec3 normal = forward;
    if (e.lock_plane >= 0)
        normal = world_axis(e.lock_plane);
    else if (e.lock_axis >= 0)
    {
        const Vec3 a = world_axis(e.lock_axis);
        normal = forward - a * dot(forward, a);
        normal = length(normal) > 1e-6 ? normalized(normal) : s.camera.up();
    }
    Vec3 from, to;
    if (!move_ray_plane(s.camera.eye, cursor_ray_at(s, e.mouse_start, origin, size), e.pivot, normal, from) ||
        !move_ray_plane(s.camera.eye, cursor_ray_at(s, ImGui::GetIO().MousePos, origin, size), e.pivot, normal, to))
        return false;
    delta = to - from;
    if (e.lock_axis >= 0)
    {
        const Vec3 a = world_axis(e.lock_axis);
        delta = a * dot(delta, a);
    }
    return true;
}
// Applies the typed value to the running operation. False while the mouse is in charge.
bool typed_transform(State &s, ImVec2 origin, ImVec2 size)
{
    auto &e = s.edit_ops;
    if (e.typed.empty() && !e.typed_only)
        return false;
    const auto value = typed_number(e.typed);
    if (e.modal == ModalOp::Move)
    {
        // Without a locked axis the value is a distance in the direction the mouse was moved.
        Vec3 along{};
        if (e.lock_axis >= 0)
            along = world_axis(e.lock_axis);
        else if (Vec3 d; modal_mouse_delta(s, origin, size, d) && length(d) > 1e-6)
            along = normalized(d);
        e.delta = along * value.value_or(0);
        if (!e.modal_elements)
        {
            s.drag = e.delta;
            s.move_blocked = s.move_contact_valid = false;
        }
    }
    else if (e.modal == ModalOp::Rotate)
    {
        const int locked = e.lock_axis >= 0 ? e.lock_axis : e.lock_plane;
        e.axis = locked >= 0 ? world_axis(locked) : s.camera.forward();
        e.degrees = value && std::abs(*value) <= geometry_max_degrees ? *value : 0;
        if (!e.modal_elements)
            s.gizmo_preview.rotation = locked >= 0 ? e.axis * e.degrees : euler_degrees(e.axis, e.degrees);
    }
    else
    {
        const double k = value && *value >= geometry_min_scale && *value <= geometry_max_scale ? *value : 1;
        const auto factor = [&](int a) {
            return (e.lock_axis >= 0 ? a == e.lock_axis : a != e.lock_plane) ? k : 1.;
        };
        e.scale = {factor(0), factor(1), factor(2)};
        if (!e.modal_elements)
            s.gizmo_preview.scale = e.scale;
    }
    return true;
}
// Why the typed value cannot be applied yet; the operation stays open so it can be corrected.
std::string typed_refusal(const EditOps &e)
{
    if (e.typed.empty())
        return {};
    const auto value = typed_number(e.typed);
    char text[128];
    if (!value)
        return "Finish the number first.";
    if (e.modal == ModalOp::Scale && (*value < geometry_min_scale || *value > geometry_max_scale))
    {
        std::snprintf(text, sizeof(text), "Type a scale from %g to %g.", geometry_min_scale, geometry_max_scale);
        return text;
    }
    if (e.modal == ModalOp::Rotate && std::abs(*value) > geometry_max_degrees)
    {
        std::snprintf(text, sizeof(text), "Type an angle up to %.0f degrees.", geometry_max_degrees);
        return text;
    }
    if (e.modal == ModalOp::Move && *value != 0 && length(e.delta) == 0)
        return "Press " + shortcut_label("modal.axis_x") + ", " + shortcut_label("modal.axis_y") + " or " +
               shortcut_label("modal.axis_z") + " to choose the direction.";
    return {};
}
void arm_handle(State &s, ModalOp op, int axis)
{
    s.edit_ops.armed = {op, axis, s.gizmo_mode, s.editor.revision(), s.editor.selection_revision()};
    s.status = std::string(modal_name(op)) + (axis >= 0 ? std::string(" on ") + axis_name(axis) : std::string()) +
               ". Type a value.";
}
// Before the tool keys, which share the number row: the first number key takes over the dragged or clicked handle, or
// the object being dragged.
void typed_transform_takeover(State &s, bool hovered, ImVec2 origin, ImVec2 size)
{
    auto &e = s.edit_ops;
    const auto &io = ImGui::GetIO();
    if (modal_active(s))
        return;
    auto &armed = e.armed;
    if (s.flying || s.gizmo_mode != armed.gizmo || s.editor.revision() != armed.revision ||
        s.editor.selection_revision() != armed.selection_revision || ImGui::IsKeyPressed(ImGuiKey_Escape, false) ||
        ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right))
        armed = {};
    const bool handle = s.drag_axis >= 0 && s.drag_axis < 3;
    const bool object = s.drag_axis == 3 && ImGui::IsMouseDragging(ImGuiMouseButton_Left);
    if (io.WantTextInput || !(handle || object || (armed.op != ModalOp::None && hovered)))
        return;
    std::string first;
    if (std::none_of(io.InputQueueCharacters.begin(), io.InputQueueCharacters.end(),
                     [&](ImWchar c) { return type_number(first, c); }))
        return;
    const auto op = handle ? gizmo_op(s.gizmo_mode) : object ? ModalOp::Move : armed.op;
    const int axis = handle ? (s.gizmo_scale_all ? s.gizmo_scale_lock : s.drag_axis) : object ? -1 : armed.axis;
    const auto from = s.drag_start;
    clear_direct_move(s);
    s.gizmo_transform_drag = s.gizmo_scale_all = false;
    s.gizmo_preview = {};
    begin_modal(s, op, origin, size);
    if (e.modal == ModalOp::None)
        return;
    e.lock_axis = axis;
    // An object dragged freely keeps the direction it was dragged in; a handle has its axis.
    if (object)
        e.mouse_start = from;
    e.typed_only = !object;
}
