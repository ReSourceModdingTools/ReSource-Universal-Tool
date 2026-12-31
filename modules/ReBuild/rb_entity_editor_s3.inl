// Included inside map_editor.cpp after selection and panel helpers.
// Placement hologram and list drag (map_editor_placement.inl, included later).
void arm_entity_placement(State &s, Entity e);
void place_drag_source(State &s, const char *label, const std::function<void()> &arm);
namespace s3_editor
{
using Type = S3FieldType;

// Schema text is string_view: an absent value has a null data() that ImStristr must never see.
bool matches(std::string_view text, const char *filter)
{
    return !text.empty() && ImStristr(text.data(), text.data() + text.size(), filter, nullptr);
}

bool busy(const State &s)
{
    return s.terrain_stroke || s.live_paint_transaction || s.authoring_drag || s.drag_axis >= 0 ||
           s.trigger_drag_axis >= 0;
}

void place(State &s, std::string name, bool bind)
{
    ObjectId id{};
    if (rb_is_world_class_s3(name))
    {
        if (s.editor.document().entities.empty())
            return;
        id = s.editor.document().entities.front().id;
    }
    else if (bind)
    {
        auto doc = s.editor.document();
        if (doc.entities.empty() || doc.next_id > max_object_id)
        {
            s.status = "Cannot allocate entity.";
            return;
        }
        Entity entity;
        entity.id = id = doc.next_id++;
        entity.set_property("classname", name);
        auto &world = doc.entities.front().brushes;
        for (const auto &brush : world)
            if (selected(s, brush.id))
                entity.brushes.push_back(brush);
        if (entity.brushes.empty() || entity.brushes.size() != s.editor.selection().size())
        {
            s.status = "Select only individual world brushes to bind them.";
            return;
        }
        std::erase_if(world, [&](const auto &brush) { return selected(s, brush.id); });
        doc.entities.push_back(std::move(entity));
        std::string error;
        if (!s.editor.apply_document(std::move(doc), error))
        {
            s.status = error;
            return;
        }
    }
    else
    {
        // A point entity follows the cursor as a hologram; the click (or the drop) decides where it goes.
        Entity e;
        e.set_property("classname", name);
        arm_entity_placement(s, std::move(e));
        return;
    }
    activate_authoring(s, AuthoringMode::None);
    s.editor.select(id);
    if (!rb_is_world_class_s3(name))
        changed(s);
    selection_changed(s);
    focus_prop_tab(s, PropTab::Object);
    s.status = "Selected " + name;
}

} // namespace s3_editor
