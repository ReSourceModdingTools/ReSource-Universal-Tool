// Vertex / edge box select for sub-element editing (included by map_editor_edit_ops.inl before edit_ops_input).
// A left press in Vertex or Edge mode arms a box. Released without a drag it is a click (pick_element: nearest
// element, else open the brush under the cursor). Dragged, it selects every element of the open brushes whose
// projected points all lie inside the box, through depth like the object marquee. Select toggle adds to the set.
// Selection only: moving goes through the modal transform, which validates brushes and records one undo step.
bool element_box_mode(const EditOps &e)
{
    return e.mode == ElementMode::Vertex || e.mode == ElementMode::Edge;
}
void element_box_begin(State &s, ImVec2 mouse, bool additive)
{
    auto &e = s.edit_ops;
    e.box = true;
    e.box_dragged = false;
    e.box_additive = additive;
    e.box_start = mouse;
}
void select_elements_in_box(State &s, ImVec2 lo, ImVec2 hi, ImVec2 origin, ImVec2 size)
{
    auto &e = s.edit_ops;
    auto inside = [&](Vec3 p) {
        ImVec2 q;
        return project(s.camera, p, origin, size, q) && q.x >= lo.x && q.x <= hi.x && q.y >= lo.y && q.y <= hi.y;
    };
    std::vector<ElementPick> found;
    auto add = [&](ElementPick pick) {
        if (std::none_of(found.begin(), found.end(), [&](const ElementPick &x) { return same_element(x, pick); }))
            found.push_back(std::move(pick));
    };
    const bool vertices = e.mode == ElementMode::Vertex;
    const auto &open = edit_brushes(s);
    if (open.empty())
    {
        s.status = std::string("Click a brush to open it for") + (vertices ? " vertex" : " edge") + " editing.";
        return;
    }
    for (const auto &b : open)
        for (const auto &f : b.faces)
            for (std::size_t i = 0; i < f.vertices.size(); ++i)
            {
                const Vec3 a = f.vertices[i], c = f.vertices[(i + 1) % f.vertices.size()];
                if (vertices ? inside(a) : inside(a) && inside(c))
                    add(vertices ? ElementPick{b.id, {a}} : ElementPick{b.id, {a, c}});
            }
    if (!e.box_additive)
        e.elements.clear();
    for (auto &pick : found)
        if (std::none_of(e.elements.begin(), e.elements.end(), [&](const ElementPick &x) { return same_element(x, pick); }))
            e.elements.push_back(std::move(pick));
    ++e.elements_serial;
    const char *what = vertices ? " vertices" : " edges";
    s.status = std::to_string(e.elements.size()) + what + " selected. " + shortcut_hint("Move", "modal.move") + ".";
}
// Runs every frame, before the viewport hover gate, so a release outside the viewport still ends the box.
void element_box_update(State &s, ImVec2 origin, ImVec2 size)
{
    auto &e = s.edit_ops;
    if (!e.box)
        return;
    const auto &io = ImGui::GetIO();
    if (!element_box_mode(e) || e.modal != ModalOp::None || s.flying || io.AppFocusLost)
    {
        e.box = false;
        return;
    }
    const float dx = io.MousePos.x - e.box_start.x, dy = io.MousePos.y - e.box_start.y, reach = studio_px(8);
    e.box_dragged |= dx * dx + dy * dy >= reach * reach;
    if (ImGui::IsMouseDown(ImGuiMouseButton_Left))
        return;
    e.box = false;
    if (!e.box_dragged)
    {
        pick_element(s, e.box_start, origin, size, e.box_additive);
        return;
    }
    const ImVec2 end = io.MousePos;
    select_elements_in_box(s, {std::min(end.x, e.box_start.x), std::min(end.y, e.box_start.y)},
                           {std::max(end.x, e.box_start.x), std::max(end.y, e.box_start.y)}, origin, size);
}
void draw_element_box(const State &s, ImDrawList *draw)
{
    const auto &e = s.edit_ops;
    if (!e.box || !e.box_dragged)
        return;
    const auto &t = ui::tok();
    const ImVec2 end = ImGui::GetIO().MousePos;
    const ImVec2 lo{std::min(end.x, e.box_start.x), std::min(end.y, e.box_start.y)},
        hi{std::max(end.x, e.box_start.x), std::max(end.y, e.box_start.y)};
    draw->AddRectFilled(lo, hi, ui::with_alpha(t.accent, .14f));
    draw->AddRect(lo, hi, t.accent, 0, 0, studio_px(1.5f));
}
