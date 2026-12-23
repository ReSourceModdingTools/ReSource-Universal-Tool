// Included alongside the Place panel.

void bind_prop_brushes(State &s)
{
    const auto &selection = s.editor.selection();
    const auto &source = s.editor.document();
    if (selection.empty() || source.entities.empty() ||
        !rb_is_world_class_s3(source.entities.front().property("classname")))
    {
        s.status = "Select individual world brushes to bind.";
        return;
    }
    std::unordered_set<ObjectId> ids(selection.begin(), selection.end());
    const auto &world = source.entities.front().brushes;
    if (std::size_t(std::count_if(world.begin(), world.end(), [&](const Brush &b) { return ids.contains(b.id); })) !=
        ids.size())
    {
        s.status = "Only individual world brushes can be bound together.";
        return;
    }
    if (source.next_id > max_object_id)
    {
        s.status = "Object ID limit reached.";
        return;
    }
    auto next = source;
    Entity mover;
    const auto id = next.next_id++;
    mover.id = id;
    mover.set_property("classname", std::string(rb_class_of_kind_s3("brush_mover")));
    // Keep authored planes in document coordinates and retain brush IDs.
    auto &brushes = next.entities.front().brushes;
    for (auto &brush : brushes)
        if (ids.contains(brush.id))
            mover.brushes.push_back(std::move(brush));
    std::erase_if(brushes, [&](const Brush &b) { return ids.contains(b.id); });
    next.entities.push_back(std::move(mover));
    std::string error;
    if (!s.editor.apply_document(std::move(next), error))
    {
        s.status = error;
        return;
    }
    s.editor.select(id);
    changed(s);
    focus_prop_tab(s, PropTab::Object);
}
