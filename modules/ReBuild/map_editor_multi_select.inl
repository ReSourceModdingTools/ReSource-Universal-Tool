// Selecting several things at once: ranges in lists, objects along a line in the 3D view, everything with Ctrl+A, and
// developer notes selected next to objects. Rules: map_multi_select.hpp. Included by map_editor_viewport.cpp.

// The modifiers that keep the current selection where a range has no meaning (faces, corners, box select).
bool select_additive()
{
    return shortcut_held("select.toggle") || shortcut_held("select.range");
}
// Selected notes that still exist, in the order of the document. The note open in the Notes panel counts while no
// object is selected, like for Delete.
std::vector<std::uint64_t> selected_notes(const State &s)
{
    const auto &several = s.note_selection;
    const bool valid = several.selection_revision == s.editor.selection_revision();
    std::vector<std::uint64_t> out;
    for (const auto &n : s.editor.document().annotations)
        if ((valid && std::binary_search(several.ids.begin(), several.ids.end(), n.id)) ||
            (n.id == annotation_ui.selected && s.editor.selection().empty()))
            out.push_back(n.id);
    return out;
}
// Selects these notes and keeps the objects as they are. 1 note alone opens in the Notes panel.
void select_notes(State &s, std::vector<std::uint64_t> ids)
{
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    annotation_ui.selected = ids.size() == 1 && s.editor.selection().empty() ? ids.front() : 0;
    s.note_selection = {std::move(ids), s.editor.selection_revision()};
}
bool note_chosen(const State &s, std::uint64_t id)
{
    const auto &several = s.note_selection;
    return id == annotation_ui.selected || (several.selection_revision == s.editor.selection_revision() &&
                                            std::binary_search(several.ids.begin(), several.ids.end(), id));
}
std::string selected_summary(const State &s)
{
    const auto objects = s.editor.selection().size(), notes = selected_notes(s).size();
    const auto part = [](std::size_t n, const char *one) {
        return std::to_string(n) + " " + one + (n == 1 ? "" : "s");
    };
    return (objects || !notes ? part(objects, "object") : std::string()) + (objects && notes ? " and " : "") +
           (notes ? part(notes, "note") : std::string()) + " selected.";
}
ObjectId range_start(const State &s)
{
    if (s.range_anchor.id && s.range_anchor.selection_revision == s.editor.selection_revision())
        return s.range_anchor.id;
    return s.editor.selection().empty() ? ObjectId{} : s.editor.selection().back();
}
// Selects the range, or adds it; the next range starts at the same place.
bool select_range(State &s, std::vector<ObjectId> ids, ObjectId anchor, bool add)
{
    const auto notes = add ? selected_notes(s) : std::vector<std::uint64_t>{};
    std::unordered_set<ObjectId> wanted(ids.begin(), ids.end());
    if (add)
        for (const auto id : s.editor.selection())
            if (wanted.insert(id).second)
                ids.push_back(id);
    // An entity and its own brushes are 1 object: the entity stands for them.
    for (const auto &e : s.editor.document().entities)
        if (wanted.contains(e.id))
            for (const auto &b : e.brushes)
                wanted.erase(b.id);
    std::vector<ObjectId> chosen;
    for (const auto id : ids)
        if (wanted.erase(id))
            chosen.push_back(id);
    std::string error;
    if (!s.editor.select_many(chosen, error))
    {
        s.status = error;
        return false;
    }
    selection_changed(s);
    s.range_anchor = {anchor, s.editor.selection_revision()};
    select_notes(s, notes);
    s.status = selected_summary(s);
    return true;
}
bool select_list_range(State &s, std::span<const ObjectId> shown, ObjectId clicked, bool add)
{
    const auto start = range_start(s);
    const bool listed = std::find(shown.begin(), shown.end(), start) != shown.end();
    return select_range(s, list_range(shown, start, clicked), listed ? start : clicked, add);
}
// What a click in the 3D view can pick, with its bounds: a brush of a group stands for the group unless the
// inside-group modifier is held (pick_group).
std::vector<MoveSnapBounds> line_objects(const State &s)
{
    std::unordered_map<ObjectId, ObjectId> group_of;
    if (!shortcut_held("select.inside_group"))
        for (const auto &e : s.editor.document().entities)
            if (is_editor_brush_group(e))
                for (const auto &b : e.brushes)
                    group_of.emplace(b.id, e.id);
    const auto &bounds = s.geometry().object_bounds;
    const std::size_t shown = bounds.size() - (s.effects.hide_props ? std::min(bounds.size(), s.geometry().props.size()) : 0);
    std::vector<MoveSnapBounds> out;
    std::unordered_map<ObjectId, std::size_t> at;
    for (std::size_t i = 0; i < shown; ++i)
    {
        auto o = bounds[i];
        const auto group = group_of.find(o.id);
        if (s.hidden_objects.contains(o.id) || (group != group_of.end() && s.hidden_objects.contains(group->second)))
            continue;
        if (group != group_of.end())
            o.id = group->second;
        const auto [found, first] = at.emplace(o.id, out.size());
        if (first)
        {
            out.push_back(o);
            continue;
        }
        auto &whole = out[found->second];
        whole.minimum = {std::min(whole.minimum.x, o.minimum.x), std::min(whole.minimum.y, o.minimum.y),
                         std::min(whole.minimum.z, o.minimum.z)};
        whole.maximum = {std::max(whole.maximum.x, o.maximum.x), std::max(whole.maximum.y, o.maximum.y),
                         std::max(whole.maximum.z, o.maximum.z)};
    }
    return out;
}
// Shift + click in the 3D view: the objects between the selected one and the clicked one, both included.
void select_line(State &s, ObjectId clicked, bool add)
{
    const auto objects = line_objects(s);
    const auto start = range_start(s);
    const auto bounds = [&](ObjectId id) {
        return std::find_if(objects.begin(), objects.end(), [&](const auto &o) { return o.id == id; });
    };
    const auto from = bounds(start), to = bounds(clicked);
    if (from == objects.end() || to == objects.end() || start == clicked)
    {
        select_range(s, {clicked}, clicked, add);
        return;
    }
    auto ids = line_selection(objects, (from->minimum + from->maximum) * .5, (to->minimum + to->maximum) * .5);
    for (const auto id : {start, clicked})
        if (std::find(ids.begin(), ids.end(), id) == ids.end())
            ids.push_back(id);
    select_range(s, std::move(ids), start, add);
}
// A click on a note marker or a row of the Notes list: plain selects it alone, the toggle modifier adds or removes it,
// the range modifier selects the notes in between in list order.
void click_note(State &s, std::uint64_t id)
{
    const bool toggle = shortcut_held("select.toggle"), range = shortcut_held("select.range");
    if (!toggle && !range)
    {
        annotation_select(s, id, false);
        return;
    }
    auto notes = selected_notes(s);
    if (range)
    {
        std::vector<std::uint64_t> shown;
        for (const auto &n : s.editor.document().annotations)
            if (annotation_shown(n))
                shown.push_back(n.id);
        const auto start = std::find(notes.begin(), notes.end(), s.note_anchor) != notes.end() ? s.note_anchor
                           : notes.empty()                                                    ? id
                                                                                              : notes.back();
        auto between = list_range(shown, start, id);
        s.note_anchor = start;
        if (toggle)
            between.insert(between.end(), notes.begin(), notes.end());
        else if (!s.editor.selection().empty())
        {
            s.editor.clear_selection();
            selection_changed(s);
        }
        notes = std::move(between);
    }
    else if (std::erase(notes, id) == 0)
    {
        notes.push_back(id);
        s.note_anchor = id;
    }
    select_notes(s, std::move(notes));
    s.status = selected_summary(s);
}
// World brushes one by one, every other entity and terrain as a whole, and the developer notes. What is hidden or
// filtered out stays unselected.
void select_everything(State &s)
{
    if (modal_active(s) || s.drag_axis >= 0 || s.gizmo_transform_drag)
        return;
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
    std::vector<std::uint64_t> notes;
    for (const auto &n : doc.annotations)
        if (annotation_shown(n))
            notes.push_back(n.id);
    if (ids.empty() && notes.empty())
    {
        s.status = "Nothing to select.";
        return;
    }
    std::string error;
    if (ids.empty())
        s.editor.clear_selection();
    else if (!s.editor.select_many(ids, error))
    {
        s.status = error;
        return;
    }
    selection_changed(s);
    select_notes(s, std::move(notes));
    s.status = selected_summary(s);
}
void clear_selected_notes(State &s)
{
    s.note_selection = {};
    annotation_ui.selected = 0;
}
// Notes that move with the selected objects. A note pinned to an object already follows that object.
std::vector<std::uint64_t> moving_notes(const State &s)
{
    const auto &several = s.note_selection;
    std::vector<std::uint64_t> out;
    if (several.ids.empty() || several.selection_revision != s.editor.selection_revision())
        return out;
    for (const auto &n : s.editor.document().annotations)
        if (!n.target && std::binary_search(several.ids.begin(), several.ids.end(), n.id))
            out.push_back(n.id);
    std::sort(out.begin(), out.end());
    return out;
}
bool edit_with_notes(State &s, const std::vector<std::uint64_t> &notes, const std::function<bool()> &edit,
                     const std::function<Vec3(Vec3)> &place, std::string &error)
{
    if (notes.empty())
        return edit();
    auto moved = s.editor.document().annotations;
    try
    {
        for (auto &n : moved)
            if (std::binary_search(notes.begin(), notes.end(), n.id))
                n.position = place(n.position);
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
    s.editor.begin_transaction();
    const bool done = edit();
    if (done)
        s.editor.set_annotations(std::move(moved), error);
    s.editor.end_transaction();
    return done;
}
