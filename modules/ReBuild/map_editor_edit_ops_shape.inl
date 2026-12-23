// Extrude, inset and bevel of the selected brush elements (geometry: map_brush_shape_edit.cpp). Included by
// map_editor_edit_ops.inl. Modal like move and rotate: drag or type the amount, confirm publishes 1 undo step.
bool shape_op(ModalOp op)
{
    return op == ModalOp::Extrude || op == ModalOp::Inset || op == ModalOp::Bevel;
}
const char *shape_name(ModalOp op)
{
    return op == ModalOp::Extrude ? "Extrude" : op == ModalOp::Inset ? "Inset" : "Bevel";
}
// Key or tool button: starts on the next edit_ops_input, or opens the element mode the operation works in.
void request_shape(State &s, ModalOp op)
{
    auto &e = s.edit_ops;
    const bool bevel = op == ModalOp::Bevel;
    const bool fits = bevel ? e.mode == ElementMode::Edge || e.mode == ElementMode::Vertex : s.face_mode;
    if (!fits)
        set_element_mode(s, bevel ? ElementMode::Edge : ElementMode::Face);
    if (fits && !e.elements.empty())
        e.shape.pending = op;
    else
        s.status = std::string(bevel ? "Select brush edges or corners" : "Select brush faces") + ", then " +
                   shortcut_hint(shape_name(op), op == ModalOp::Extrude ? "modal.extrude"
                                                 : op == ModalOp::Inset ? "modal.inset"
                                                                        : "modal.bevel") +
                   ".";
}
// The operation on every brush with a selected element, in document order. False with the reason, or with an empty
// error when nothing changes.
bool shape_results(const State &s, ModalOp op, const std::vector<ElementPick> &elements, double amount, int segments,
                   std::vector<BrushShapeResult> &results, std::string &error)
{
    results.clear();
    error.clear();
    std::unordered_map<ObjectId, std::vector<const ElementPick *>> wanted;
    for (const auto &el : elements)
        wanted[el.brush].push_back(&el);
    for (const auto &entity : s.editor.document().entities)
        for (const auto &b : entity.brushes)
        {
            const auto it = wanted.find(b.id);
            if (it == wanted.end())
                continue;
            BrushShapeResult result;
            bool done = false;
            if (op == ModalOp::Bevel)
            {
                std::vector<std::array<Vec3, 2>> edges;
                std::vector<Vec3> vertices;
                for (const auto *el : it->second)
                    if (el->points.size() == 2)
                        edges.push_back({el->points[0], el->points[1]});
                    else if (el->points.size() == 1)
                        vertices.push_back(el->points[0]);
                done = bevel_brush(b, edges, vertices, amount, segments, result, error);
            }
            else
            {
                std::vector<FacePolygon> polygons_now;
                std::vector<std::size_t> faces;
                if (polygons(b, polygons_now, error))
                    for (const auto &f : polygons_now)
                        if (std::any_of(it->second.begin(), it->second.end(), [&](const ElementPick *el) {
                                return same_element(*el, {b.id, f.vertices});
                            }))
                            faces.push_back(f.face_index);
                if (error.empty())
                    done = op == ModalOp::Extrude ? extrude_brush_faces(b, faces, amount, result, error)
                                                  : inset_brush_faces(b, faces, amount, result, error);
            }
            if (!error.empty())
            {
                error = "Brush #" + std::to_string(b.id) + ": " + error;
                return false;
            }
            if (done)
                results.push_back(std::move(result));
        }
    return !results.empty();
}
bool run_shape(State &s, ModalOp op, const std::vector<ElementPick> &elements, double amount, int segments,
               std::string &error)
{
    std::vector<BrushShapeResult> results;
    if (!shape_results(s, op, elements, amount, segments, results, error))
        return false;
    std::vector<Brush> replaced, added;
    for (const auto &r : results)
    {
        replaced.push_back(r.brushes[0]);
        added.insert(added.end(), r.brushes.begin() + 1, r.brushes.end());
    }
    std::vector<ObjectId> new_ids;
    if (!s.editor.replace_brushes(std::move(replaced), error, std::move(added), &new_ids))
        return false;
    // The new faces stay selected, so the next operation continues from them. Beveled elements are gone.
    auto &e = s.edit_ops;
    e.elements.clear();
    e.faces.clear();
    std::size_t next = 0;
    for (const auto &r : results)
    {
        for (const auto &pick : r.picks)
        {
            const ObjectId id = pick.brush ? new_ids[next + pick.brush - 1] : r.brushes[0].id;
            e.elements.push_back({id, pick.polygon.vertices});
            e.faces.push_back({id, pick.polygon.face_index});
        }
        next += r.brushes.size() - 1;
    }
    ++e.elements_serial;
    for (auto id : new_ids)
        s.editor.select(id, true);
    s.selected_face = e.faces.empty() ? std::nullopt : std::optional<FaceRef>(e.faces.back());
    s.face_revision = s.editor.revision();
    return true;
}
void begin_shape(State &s, ModalOp op)
{
    auto &e = s.edit_ops;
    if (e.elements.empty())
        return;
    // The last picked element leads the drag: extrude follows its normal on screen.
    const auto &points = e.elements.back().points;
    Vec3 sum{}, area{};
    for (std::size_t i = 0; i < points.size(); ++i)
    {
        sum = sum + points[i];
        area = area + cross(points[i] - points[0], points[(i + 1) % points.size()] - points[0]);
    }
    e.pivot = sum * (1. / double(points.size()));
    e.axis = op == ModalOp::Extrude ? normalized(area) : Vec3{};
    e.modal = op;
    e.modal_elements = true;
    e.gizmo_drag = false;
    e.lock_axis = e.lock_plane = -1;
    e.delta = {};
    e.degrees = 0;
    e.mouse_start = ImGui::GetIO().MousePos;
    e.modal_revision = s.editor.revision();
    e.shape.dragging = false;
    e.shape.amount = 0;
    e.shape.typed.clear();
    e.shape.previewed.reset();
    e.shape.outline.clear();
    e.shape.error.clear();
    s.status = shape_name(op);
}
void update_shape(State &s, ImVec2 origin, ImVec2 size)
{
    auto &e = s.edit_ops;
    auto &shape = e.shape;
    const auto &io = ImGui::GetIO();
    // World units under 1 pixel at the element's depth.
    const double depth = dot(e.pivot - s.camera.eye, s.camera.forward());
    const double scale = std::max(depth, 1.) / (size.y * .8660254);
    const double dx = io.MousePos.x - e.mouse_start.x, dy = io.MousePos.y - e.mouse_start.y;
    double amount = std::hypot(dx, dy) * scale;
    if (e.modal == ModalOp::Extrude)
    {
        // Along the normal as seen on screen; a face seen head-on has no direction there, up pulls it out.
        double x = 0, y = -1;
        ImVec2 from, to;
        if (project(s.camera, e.pivot, origin, size, from) &&
            project(s.camera, e.pivot + e.axis * (scale * size.y), origin, size, to))
            if (const double l = std::hypot(to.x - from.x, to.y - from.y); l > studio_px(8))
            {
                x = (to.x - from.x) / l;
                y = (to.y - from.y) / l;
            }
        amount = (dx * x + dy * y) * scale;
    }
    if (const auto snap = drag_snap_options(s); snap.grid && snap.grid_size > 0)
        amount = std::round(amount / snap.grid_size) * snap.grid_size;
    for (ImWchar c : io.InputQueueCharacters)
        if ((c >= '0' && c <= '9') || (c == '.' && shape.typed.find('.') == std::string::npos) ||
            (c == '-' && shape.typed.empty()))
            shape.typed.push_back(char(c));
    if (!shape.typed.empty() && ImGui::IsKeyPressed(ImGuiKey_Backspace))
        shape.typed.pop_back();
    double typed = 0;
    const char *end = shape.typed.data() + shape.typed.size();
    if (const auto r = std::from_chars(shape.typed.data(), end, typed);
        r.ec == std::errc{} && r.ptr == end && std::isfinite(typed))
        amount = typed;
    shape.amount = amount;
    if (shape.previewed != amount)
    {
        shape.previewed = amount;
        shape.outline.clear();
        std::vector<BrushShapeResult> results;
        shape_results(s, e.modal, e.elements, amount, shape.segments, results, shape.error);
        std::vector<FacePolygon> faces;
        std::string error;
        if (shape.error.empty())
            for (const auto &r : results)
                for (const auto &b : r.brushes)
                    if (polygons(b, faces, error))
                        for (auto &f : faces)
                            shape.outline.push_back(std::move(f.vertices));
    }
    if (shortcut_pressed("modal.confirm"))
    {
        if (shape.error.empty())
            end_modal(s, true);
        else
            s.status = shape.error; // stays open for another amount
    }
}
void apply_shape(State &s, ModalOp op)
{
    auto &e = s.edit_ops;
    using redo_box::number;
    const double step = (s.grid > 0 ? s.grid : 1) / 8;
    std::vector<redo_box::Field> fields;
    if (op == ModalOp::Extrude)
        fields.push_back(number("Distance", e.shape.amount, "u", step));
    else
        fields.push_back(number(op == ModalOp::Inset ? "Inset" : "Width", e.shape.amount, "u", step, 0));
    const bool edges = op == ModalOp::Bevel && e.mode == ElementMode::Edge;
    if (edges)
        fields.push_back(number("Segments", e.shape.segments, {}, 1, 1));
    std::string error;
    if (!redo_box::act(s, shape_name(op), std::move(fields),
                       [op, edges, before = e.elements](State &st, const std::vector<redo_box::Field> &f,
                                                        std::string &err) {
                           auto &shape = st.edit_ops.shape;
                           if (edges)
                               shape.segments = int(std::llround(std::max(1., f[1].value)));
                           return run_shape(st, op, before, f[0].value, edges ? shape.segments : 1, err);
                       },
                       error))
    {
        s.status = error.empty() ? "Nothing changed." : error;
        return;
    }
    changed(s);
    selection_changed(s);
    s.status = std::string(shape_name(op)) + " done. " + shortcut_hint("Undo", "edit.undo") + ".";
}
void draw_shape_preview(const State &s, ImDrawList *draw, ImVec2 origin, ImVec2 size)
{
    const auto &t = ui::tok();
    for (const auto &face : s.edit_ops.shape.outline)
        for (std::size_t i = 0; i < face.size(); ++i)
            draw_world_line(s, draw, origin, size, face[i], face[(i + 1) % face.size()], t.accent, studio_px(1.5f));
}
