// ReBuild developer notes: the Annotate tool, viewport markers and the Notes panel. The data and its rules live in
// rsr/map_annotations.hpp (Document::annotations, undoable through the Editor, saved in the project only).
struct AnnotationUi
{
    AnnotationLocator locator;
    std::uint64_t selected{}, hovered{}, focus_text{}, draft_id{};
    std::string draft;
    bool draft_active{};
    bool attach = true; // pin onto the clicked object so the note follows it
    int filter = 0;     // 0 all, 1 open, 2 resolved (panel list and viewport markers)
    char search[256]{};
    // Annotate tool drag: a click pins a point, a drag across surfaces marks an area.
    bool pressing{}, dragged{};
    Vec3 start{}, end{};
    ObjectId start_target{};
};
AnnotationUi annotation_ui;
// map_editor_multi_select.inl
std::vector<std::uint64_t> selected_notes(const State &s);
bool note_chosen(const State &s, std::uint64_t id);
void click_note(State &s, std::uint64_t id);

std::string annotation_tool_usage(State &)
{
    return "Click a surface to pin a note. Drag across surfaces to mark an area. Click a marker to select it. Delete removes it.";
}
const Annotation *annotation_find(const State &s, std::uint64_t id)
{
    if (!id)
        return nullptr;
    for (const auto &n : s.editor.document().annotations)
        if (n.id == id)
            return &n;
    return nullptr;
}
bool annotation_shown(const Annotation &note)
{
    const auto &ui = annotation_ui;
    if ((ui.filter == 1 && note.resolved) || (ui.filter == 2 && !note.resolved))
        return false;
    return annotation_matches(note, ui.search);
}
void annotation_sync(State &s)
{
    auto &ui = annotation_ui;
    ui.locator.update(s.editor.document(), s.editor.revision());
    if (ui.selected && !annotation_find(s, ui.selected))
        ui.selected = 0;
}
// Notes are not scene geometry: commit them as an edit that keeps the rendered scene (no rebuild).
bool annotation_commit(State &s, std::vector<Annotation> notes, const char *done)
{
    std::string error;
    if (!s.editor.set_annotations(std::move(notes), error))
    {
        if (!error.empty())
            s.status = error;
        return false;
    }
    adopt_group_edit(s);
    annotation_sync(s);
    if (done)
        s.status = done;
    return true;
}
template <class Change> bool annotation_change(State &s, std::uint64_t id, const char *done, Change &&change)
{
    auto notes = s.editor.document().annotations;
    for (auto &n : notes)
        if (n.id == id)
        {
            change(n);
            return annotation_commit(s, std::move(notes), done);
        }
    return false;
}
template <class Match> bool annotation_delete(State &s, const char *done, Match &&match)
{
    auto notes = s.editor.document().annotations;
    if (!std::erase_if(notes, match))
        return false;
    if (!annotation_commit(s, std::move(notes), done))
        return false;
    RSR_TUT_EVENT("rebuild.editor.deleted");
    return true;
}
bool delete_selection_available(const State &s)
{
    return !s.editor.selection().empty() || !selected_notes(s).empty();
}
// Delete acts on the selected objects and the notes selected with them, or on the selected notes alone, as 1 undo step.
void delete_selection(State &s)
{
    auto notes = selected_notes(s);
    std::sort(notes.begin(), notes.end());
    const auto chosen = [&](const Annotation &n) { return std::binary_search(notes.begin(), notes.end(), n.id); };
    if (s.editor.selection().empty() && !notes.empty())
    {
        annotation_delete(s, notes.size() == 1 ? "Note deleted. Undo brings it back." : "Notes deleted. Undo brings them back.",
                          chosen);
        return;
    }
    s.editor.begin_transaction();
    s.editor.erase_selection();
    if (!notes.empty())
    {
        auto left = s.editor.document().annotations;
        std::erase_if(left, chosen);
        if (std::string error; !s.editor.set_annotations(std::move(left), error) && !error.empty())
            s.status = error;
    }
    s.editor.end_transaction();
    changed(s);
    RSR_TUT_EVENT("rebuild.editor.deleted");
}
void annotation_select(State &s, std::uint64_t id, bool edit_text);
// A right-click on a marker opens the note's own menu instead of the scene menu.
bool annotation_context_open(State &s)
{
    if (!annotation_ui.hovered)
        return false;
    annotation_select(s, annotation_ui.hovered, false);
    ImGui::OpenPopup("##note-context");
    return true;
}
void annotation_context_menu(State &s)
{
    if (!ImGui::BeginPopup("##note-context"))
        return;
    if (const auto *note = annotation_find(s, annotation_ui.selected))
    {
        if (ImGui::MenuItem("Edit note"))
        {
            annotation_ui.focus_text = note->id;
            focus_prop_tab(s, PropTab::Notes);
        }
        if (ImGui::MenuItem("Delete note", shortcut_label("edit.delete").c_str()))
            delete_selection(s);
    }
    ImGui::EndPopup();
}
void annotation_frame(State &s, const Annotation &note)
{
    const auto p = annotation_ui.locator.position(note);
    frame_bounds(s, p - note.extent, p + note.extent);
}
// Attach a note to an object, keeping its marker where it is now.
void annotation_attach(Annotation &note, const Vec3 &at, ObjectId target, const Vec3 &anchor)
{
    note.target = target;
    note.offset = at - anchor;
    note.position = at;
    note.detached = false;
}
// Picking a note replaces the object selection, so Delete always has one unambiguous target.
void annotation_select(State &s, std::uint64_t id, bool edit_text)
{
    auto &ui = annotation_ui;
    if (!s.editor.selection().empty())
    {
        s.editor.clear_selection();
        selection_changed(s);
    }
    s.note_selection = {};
    s.note_anchor = id;
    ui.selected = id;
    if (edit_text)
        ui.focus_text = id;
}
void annotation_pin(State &s, Vec3 low, Vec3 high, ObjectId target)
{
    auto &ui = annotation_ui;
    const auto &doc = s.editor.document();
    Annotation note;
    note.id = next_annotation_id(doc.annotations);
    note.position = (low + high) * .5;
    note.extent = (high - low) * .5;
    Vec3 anchor{};
    if (ui.attach && annotation_target_allowed(doc, target) && ui.locator.anchor(doc, target, anchor))
        annotation_attach(note, note.position, target, anchor);
    auto notes = doc.annotations;
    notes.push_back(note);
    if (annotation_commit(s, std::move(notes),
                          note.target ? "Note pinned to the object. Type the comment in the Notes panel."
                                      : "Note pinned. Type the comment in the Notes panel."))
    {
        annotation_select(s, note.id, true);
        focus_prop_tab(s, PropTab::Notes);
    }
}
bool annotation_marker_at(const State &s, ImVec2 mouse, ImVec2 origin, ImVec2 size, std::uint64_t &id)
{
    const auto &ui = annotation_ui;
    const double limit = s.effects.marker_distance;
    const float reach = studio_px(10);
    float best = reach * reach;
    id = 0;
    for (const auto &n : s.editor.document().annotations)
    {
        const bool chosen = note_chosen(s, n.id);
        if (!annotation_shown(n) && !chosen)
            continue;
        const auto p = ui.locator.position(n);
        if (!chosen && limit > 0 && length(p - s.camera.eye) > limit)
            continue;
        ImVec2 at;
        if (!project(s.camera, p, origin, size, at))
            continue;
        const float dx = at.x - mouse.x, dy = at.y - mouse.y, d = dx * dx + dy * dy;
        if (d <= best)
        {
            best = d;
            id = n.id;
        }
    }
    return id != 0;
}
void annotation_input(State &s, bool &hovered, ImVec2 origin, ImVec2 size)
{
    auto &ui = annotation_ui;
    auto &rt = layout_rt;
    annotation_sync(s);
    const auto &io = ImGui::GetIO();
    ui.hovered = 0;
    // Markers show their text on hover in every tool; they never take clicks outside the Annotate tool.
    if (hovered && !s.flying && !s.edit_ops.overlays_hidden)
        annotation_marker_at(s, io.MousePos, origin, size, ui.hovered);
    if (rt.auxiliary_tool != 3)
    {
        ui.pressing = false;
        return;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) && !io.WantTextInput)
    {
        if (ui.pressing)
            ui.pressing = false;
        else
            rt.auxiliary_tool = 0;
        return;
    }
    if (!hovered || s.flying)
        return;
    const auto surface = [&](Vec3 &at, ObjectId &id) {
        const double x = (io.MousePos.x - origin.x - size.x * .5) / (size.y * .8660254);
        const double y = -(io.MousePos.y - origin.y - size.y * .5) / (size.y * .8660254);
        const auto ray = normalized(s.camera.forward() + s.camera.right() * x + s.camera.up() * y);
        const auto hit = pick_surface(s.geometry(), s.camera.eye, ray, s.camera.forward());
        if (!hit.id)
            return false;
        at = hit.position;
        id = hit.id;
        return true;
    };
    if (ImGui::IsMouseClicked(0))
    {
        if (ui.hovered)
        {
            click_note(s, ui.hovered);
            focus_prop_tab(s, PropTab::Notes);
        }
        else if (ObjectId id{}; surface(ui.start, id))
        {
            ui.pressing = true;
            ui.dragged = false;
            ui.end = ui.start;
            ui.start_target = id;
        }
        else
            s.status = "Click a surface or object to pin a note.";
    }
    if (ui.pressing && ImGui::IsMouseDown(0))
    {
        if (!ui.dragged && ImGui::IsMouseDragPastThreshold(0))
            ui.dragged = true;
        if (Vec3 at{}; ui.dragged)
            if (ObjectId id{}; surface(at, id))
                ui.end = at;
    }
    if (ui.pressing && ImGui::IsMouseReleased(0))
    {
        ui.pressing = false;
        if (ui.dragged)
        {
            const Vec3 low{std::min(ui.start.x, ui.end.x), std::min(ui.start.y, ui.end.y),
                           std::min(ui.start.z, ui.end.z)};
            const Vec3 high{std::max(ui.start.x, ui.end.x), std::max(ui.start.y, ui.end.y),
                            std::max(ui.start.z, ui.end.z)};
            annotation_pin(s, low, high, ui.start_target);
        }
        else
            annotation_pin(s, ui.start, ui.start, ui.start_target);
    }
    hovered = false; // the Annotate tool owns left clicks in the view
}
// Box edges of an area; axes with no size are flat, so their duplicate edges are skipped.
void annotation_box(ImDrawList *draw, const State &s, Vec3 center, Vec3 extent, ImVec2 origin, ImVec2 size,
                    ImU32 color, float thickness)
{
    const double e[3] = {extent.x, extent.y, extent.z};
    for (int axis = 0; axis < 3; ++axis)
    {
        if (e[axis] <= 0)
            continue;
        const int a = (axis + 1) % 3, b = (axis + 2) % 3;
        for (int sa = -1; sa <= 1; sa += 2)
            for (int sb = -1; sb <= 1; sb += 2)
            {
                if ((e[a] <= 0 && sa < 0) || (e[b] <= 0 && sb < 0))
                    continue;
                double from[3], to[3];
                from[axis] = -e[axis];
                to[axis] = e[axis];
                from[a] = to[a] = sa * e[a];
                from[b] = to[b] = sb * e[b];
                ImVec2 p, q;
                if (project(s.camera, center + Vec3{from[0], from[1], from[2]}, origin, size, p) &&
                    project(s.camera, center + Vec3{to[0], to[1], to[2]}, origin, size, q))
                    draw->AddLine(p, q, color, thickness);
            }
    }
}
void annotation_card(ImDrawList *draw, const Annotation &note, ImVec2 at, ImVec2 origin, ImVec2 size)
{
    const auto &t = ui::tok();
    auto *font = ImGui::GetFont();
    const float fs = ImGui::GetFontSize(), pad = studio_px(8), wrap = fs * 18;
    const std::string &body = note.text.empty() ? std::string("Empty note") : note.text;
    std::string meta;
    if (note.target)
    {
        const auto &label = annotation_ui.locator.target_label(note.target);
        meta = label.empty() ? std::string("Object missing") : "On " + label;
    }
    else
        meta = note.detached ? "Object removed, note kept where it was" : "Free note";
    if (annotation_is_area(note))
        meta += " with an area";
    if (note.resolved)
        meta += ", resolved";
    const ImVec2 text = font->CalcTextSizeA(fs, FLT_MAX, wrap, body.c_str());
    const ImVec2 sub = font->CalcTextSizeA(fs, FLT_MAX, wrap, meta.c_str());
    const ImVec2 box{std::max(text.x, sub.x) + pad * 2, text.y + sub.y + pad * 2.5f};
    ImVec2 p{at.x + studio_px(14), at.y - box.y * .5f};
    p.x = std::clamp(p.x, origin.x, std::max(origin.x, origin.x + size.x - box.x));
    p.y = std::clamp(p.y, origin.y, std::max(origin.y, origin.y + size.y - box.y));
    draw->AddRectFilled(p, {p.x + box.x, p.y + box.y}, t.popup, studio_px(3));
    draw->AddRect(p, {p.x + box.x, p.y + box.y}, note.resolved ? t.line : t.accent, studio_px(3), 0, studio_px(1));
    draw->AddText(font, fs, {p.x + pad, p.y + pad}, note.text.empty() ? t.dim : t.text, body.c_str(), nullptr, wrap);
    draw->AddText(font, fs, {p.x + pad, p.y + pad * 1.5f + text.y}, t.dim, meta.c_str(), nullptr, wrap);
}
void draw_annotations(State &s, ImDrawList *draw, ImVec2 origin, ImVec2 size)
{
    auto &ui = annotation_ui;
    const auto &doc = s.editor.document();
    if (doc.annotations.empty() && !ui.pressing)
        return;
    annotation_sync(s);
    const auto &t = ui::tok();
    const double limit = s.effects.marker_distance;
    const float r = studio_px(7), line = studio_px(1.5f);
    const Annotation *card = nullptr;
    ImVec2 card_at{};
    for (const auto &n : doc.annotations)
    {
        const bool chosen = note_chosen(s, n.id), hot = n.id == ui.hovered;
        if (!chosen && !annotation_shown(n))
            continue;
        bool found = true;
        const auto p = ui.locator.position(n, &found);
        if (!chosen && limit > 0 && length(p - s.camera.eye) > limit)
            continue;
        const ImU32 color = n.resolved ? t.dim : (found && !n.detached ? t.accent : t.warn);
        if (annotation_is_area(n))
            annotation_box(draw, s, p, n.extent, origin, size, chosen || hot ? color : (color & 0x00ffffffu) | 0x99000000u,
                           chosen ? line * 1.5f : line);
        ImVec2 at;
        if (!project(s.camera, p, origin, size, at))
            continue;
        const float k = chosen || hot ? 1.3f : 1.f;
        const ImVec2 diamond[] = {{at.x, at.y - r * k}, {at.x + r * k, at.y}, {at.x, at.y + r * k}, {at.x - r * k, at.y}};
        draw->AddConvexPolyFilled(diamond, 4, color);
        draw->AddPolyline(diamond, 4, chosen ? t.text : t.bg, ImDrawFlags_Closed, line);
        if (hot || (chosen && !card))
        {
            card = &n;
            card_at = at;
        }
    }
    if (ui.pressing && ui.dragged)
    {
        const Vec3 center = (ui.start + ui.end) * .5, half = (ui.end - ui.start) * .5;
        annotation_box(draw, s, center, {std::abs(half.x), std::abs(half.y), std::abs(half.z)}, origin, size,
                       t.accent, line * 1.5f);
    }
    if (card)
        annotation_card(draw, *card, card_at, origin, size);
}

// Notes panel (Properties, Notes tab).
void annotation_editor(State &s, const Annotation &note)
{
    auto &ui = annotation_ui;
    const auto &doc = s.editor.document();
    const auto id = note.id;
    ImGui::PushID(int(id ^ (id >> 32)));
    ui::section_title("Selected note");
    if (ui.draft_id != id || (!ui.draft_active && ui.draft != note.text))
    {
        ui.draft = note.text;
        ui.draft_id = id;
    }
    if (ui.focus_text == id)
    {
        ImGui::SetKeyboardFocusHere();
        ui.focus_text = 0;
    }
    const float rows = std::clamp(float(std::count(ui.draft.begin(), ui.draft.end(), '\n') + 2), 4.f, 16.f);
    ImGui::InputTextMultiline("##note-text", &ui.draft,
                              {-FLT_MIN, ImGui::GetTextLineHeight() * rows + ImGui::GetStyle().FramePadding.y * 2},
                              ImGuiInputTextFlags_WordWrap);
    ui.draft_active = ImGui::IsItemActive();
    inspector_tip("The comment. Lines wrap; Enter starts a new line. Saved when the field loses focus.");
    if (ImGui::IsItemDeactivatedAfterEdit() && ui.draft != note.text)
    {
        const auto text = ui.draft;
        annotation_change(s, id, "Note text saved.", [&](Annotation &n) { n.text = text; });
        ImGui::PopID();
        return; // the note list changed this frame
    }
    bool resolved = note.resolved;
    if (ImGui::Checkbox("Resolved", &resolved))
    {
        annotation_change(s, id, resolved ? "Note resolved." : "Note reopened.",
                          [&](Annotation &n) { n.resolved = resolved; });
        ImGui::PopID();
        return;
    }
    inspector_tip("Mark the note as done. Resolved notes stay in the map, drawn dim.");
    // Placement.
    bool found = true;
    const auto at = ui.locator.position(note, &found);
    if (note.target)
    {
        const auto &label = ui.locator.target_label(note.target);
        ImGui::TextDisabled("%s", label.empty() ? "Attached object is missing" : ("On " + label).c_str());
        if (ui::secondary_button("Select object", ui::Icon::Target, {0, 0}, found))
        {
            s.editor.select(note.target);
            selection_changed(s);
        }
        inspector_tip("Select the object this note is pinned to.");
        ImGui::SameLine();
        if (ui::secondary_button("Detach", ui::Icon::Pin))
        {
            annotation_change(s, id, "Note detached; it stays where it is.", [&](Annotation &n) {
                n.position = at;
                n.target = 0;
                n.offset = {};
            });
            ImGui::PopID();
            return;
        }
        inspector_tip("Keep the note at its current place instead of following the object.");
    }
    else
    {
        ImGui::TextDisabled("%s", note.detached ? "Its object was removed; the note kept its place" : "Free note");
        ObjectId pick{};
        for (const auto o : s.editor.selection())
            if (annotation_target_allowed(doc, o))
            {
                pick = o;
                break;
            }
        if (ui::secondary_button("Attach to selection", ui::Icon::Pin, {0, 0}, pick != 0))
        {
            Vec3 anchor{};
            if (ui.locator.anchor(doc, pick, anchor))
            {
                annotation_change(s, id, "Note attached; it now follows the object.",
                                  [&](Annotation &n) { annotation_attach(n, at, pick, anchor); });
                ImGui::PopID();
                return;
            }
        }
        inspector_tip("Pin this note to the selected object so it follows moves. Select an object in the view first.");
    }
    double position[3] = {at.x, at.y, at.z};
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputScalarN("##note-position", ImGuiDataType_Double, position, 3, nullptr, nullptr, "%.1f");
    inspector_tip("Marker position in world units. On an attached note, moving it changes the offset from its object.");
    if (ImGui::IsItemDeactivatedAfterEdit())
    {
        const Vec3 moved{position[0], position[1], position[2]};
        annotation_change(s, id, "Note moved.", [&](Annotation &n) {
            if (n.target)
                n.offset = n.offset + (moved - at);
            n.position = moved;
        });
        ImGui::PopID();
        return;
    }
    bool area = annotation_is_area(note);
    if (ImGui::Checkbox("Mark an area", &area))
    {
        const double grid = std::max(1., double(s.grid));
        annotation_change(s, id, area ? "Area added." : "Area removed.", [&](Annotation &n) {
            n.extent = area ? Vec3{grid * 4, grid * 4, 0} : Vec3{};
        });
        ImGui::PopID();
        return;
    }
    inspector_tip("Outline a region or volume around the marker. Drag across surfaces with the Annotate tool to draw "
                  "one directly.");
    if (area)
    {
        double full[3] = {note.extent.x * 2, note.extent.y * 2, note.extent.z * 2};
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputScalarN("##note-size", ImGuiDataType_Double, full, 3, nullptr, nullptr, "%.1f");
        inspector_tip("Area size along X, Y and Z in world units. A height of 0 marks a flat region.");
        if (ImGui::IsItemDeactivatedAfterEdit())
        {
            const Vec3 extent{std::max(0., full[0]) * .5, std::max(0., full[1]) * .5, std::max(0., full[2]) * .5};
            annotation_change(s, id, "Area resized.", [&](Annotation &n) { n.extent = extent; });
            ImGui::PopID();
            return;
        }
    }
    if (ui::secondary_button("Show in view", ui::Icon::Locate))
        annotation_frame(s, note);
    inspector_tip("Move the camera to this note.");
    ImGui::SameLine();
    if (ui::secondary_button("Delete note", ui::Icon::Trash))
    {
        annotation_delete(s, "Note deleted. Undo brings it back.", [&](const Annotation &n) { return n.id == id; });
        ImGui::PopID();
        return;
    }
    inspector_tip("Remove this note. Undo restores it.");
    ImGui::PopID();
}
void annotation_panel(State &s)
{
    auto &ui = annotation_ui;
    annotation_sync(s);
    const auto &doc = s.editor.document();
    std::size_t open = 0;
    for (const auto &n : doc.annotations)
        open += !n.resolved;
    if (ui::section_title("Notes", int(doc.annotations.size()), ui::Icon::Plus,
                          "Pin a new note: click a surface or object in the view"))
        for (const auto &tool : tool_registry())
            if (tool.action == "tool.annotate")
                tool.run(s);
    ImGui::TextDisabled("%zu open, %zu resolved. Notes stay in the editor and never ship in the map.", open,
                        doc.annotations.size() - open);
    ui::search_field("##note-search", ui.search, int(sizeof(ui.search)), "Search notes", nullptr,
                     ImGui::GetContentRegionAvail().x);
    static constexpr const char *filters[] = {"All", "Open", "Resolved"};
    static constexpr const char *filter_tips[] = {"Show every note", "Show notes still to do",
                                                  "Show notes marked resolved"};
    ui::segmented("##note-filter", &ui.filter, filters, 3, nullptr, filter_tips);
    ImGui::Checkbox("Pin onto objects", &ui.attach);
    inspector_tip("On: a note clicked onto an object follows it when it moves. Off: notes stay at the clicked point.");
    if (ui::secondary_button("Delete shown notes", ui::Icon::Trash, {0, 0},
                             std::any_of(doc.annotations.begin(), doc.annotations.end(), annotation_shown)) &&
        annotation_delete(s, "Shown notes deleted. Undo brings them back.", annotation_shown))
        return;
    inspector_tip("Delete every note listed below (search and filter apply). Undo restores them.");
    if (const auto *note = annotation_find(s, ui.selected))
    {
        annotation_editor(s, *note);
        ImGui::Separator();
    }
    const auto &t = ui::tok();
    int listed = 0;
    for (const auto &n : doc.annotations)
    {
        if (!annotation_shown(n))
            continue;
        ++listed;
        ImGui::PushID(int(n.id ^ (n.id >> 32)));
        auto title = annotation_title(n);
        const bool empty = title.empty();
        if (empty)
            title = "Empty note";
        const auto x = ImGui::GetCursorScreenPos().x;
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(n.resolved || empty ? t.dim : t.text));
        const float dot = ImGui::GetTextLineHeight();
        ImGui::SetCursorScreenPos({x + dot, ImGui::GetCursorScreenPos().y});
        if (ImGui::Selectable(title.c_str(), note_chosen(s, n.id)))
        {
            click_note(s, n.id);
            if (!select_additive())
                annotation_frame(s, n);
        }
        ImGui::PopStyleColor();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
        {
            const auto &label = n.target ? ui.locator.target_label(n.target) : std::string();
            ImGui::BeginTooltip();
            ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.f);
            ImGui::TextUnformatted(n.text.empty() ? "Empty note" : n.text.c_str());
            ImGui::TextDisabled("%s", n.target ? (label.empty() ? "Object missing" : ("On " + label).c_str())
                                               : (n.detached ? "Its object was removed" : "Free note"));
            ImGui::TextDisabled("Click to select it and move the camera to it.\n%s adds it, %s selects the notes in between.",
                                shortcut_label("select.toggle").c_str(), shortcut_label("select.range").c_str());
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
        const auto min = ImGui::GetItemRectMin();
        const float h = ImGui::GetItemRectSize().y, r = dot * .22f;
        const ImVec2 c{x + dot * .5f, min.y + h * .5f};
        const ImVec2 diamond[] = {{c.x, c.y - r}, {c.x + r, c.y}, {c.x, c.y + r}, {c.x - r, c.y}};
        ImGui::GetWindowDrawList()->AddConvexPolyFilled(
            diamond, 4, n.resolved ? t.dim : (n.detached || (n.target && ui.locator.target_label(n.target).empty()) ? t.warn : t.accent));
        ImGui::PopID();
    }
    if (!listed)
        ImGui::TextDisabled("%s", doc.annotations.empty()
                                      ? "No notes yet. Use the Annotate tool and click anywhere in the map."
                                      : "No notes match the search or filter.");
}
#include "map_editor_tutorial_create.inl"
