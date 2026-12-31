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

bool palette(State &s, int category, const char *filter)
{
    // Which classes a Place category lists; the others list none.
    const auto listed_here = [category](std::string_view name) {
        return category == 1                       ? true
               : category == scripts_category      ? entity_io::script_class(name)
               : category == script_props_category ? rb_class_is_s3("script_prop", name)
                                                   : rb_class_is_s3("mover", name);
    };
    if (category != 1 && category != scripts_category && category != script_props_category &&
        category != movers_category)
        return false;
    static bool bind = false;
    // Built again only when another game is chosen.
    static const S3EntityClass *listed = nullptr;
    static std::map<int, std::vector<EntityClassGroup>> lists;
    const auto classes = rb_entity_schema_s3();
    if (classes.empty())
    {
        const auto why = rb_entity_schema_error_s3();
        ImGui::PushTextWrapPos(0);
        ImGui::TextUnformatted(why.data(), why.data() + why.size());
        ImGui::PopTextWrapPos();
        return true;
    }
    if (listed != classes.data())
        lists.clear();
    listed = classes.data();
    const auto [list, fresh] = lists.try_emplace(category);
    auto &groups = list->second;
    if (fresh)
    {
        std::vector<std::string_view> names;
        for (const auto &cls : classes)
            if (listed_here(cls.classname))
                names.push_back(cls.classname);
        groups = group_entity_classes(names);
    }
    auto visible = [&](const EntityClassRow &row) {
        if (!*filter || matches(entity_class_words(row.classname), filter) || matches(row.classname, filter) ||
            matches(rb_entity_description_s3(row.classname), filter))
            return true;
        // A key, input or output finds the classes that have it.
        const auto *cls = rb_find_entity_s3(row.classname);
        return cls && std::any_of(cls->fields.begin(), cls->fields.end(),
                                  [&](const auto &field) { return matches(field.name, filter); });
    };
    bool any = false;
    for (const auto &group : groups)
        any = any || count_entity_classes(group, visible) > 0;
    if (!any)
        return false;
    ImGui::PushID("s3-palette");
    ImGui::BeginDisabled(busy(s));
    if (category == 1)
        ImGui::SeparatorText("All entities");
    if (!s.editor.selection().empty())
        ImGui::Checkbox("Use selected brushes", &bind),
            ImGui::SetItemTooltip("Turn the selected brushes into the entity you pick instead of placing a point");
    draw_entity_class_groups(groups, *filter != 0, {}, visible, [&](const EntityClassRow &row) {
        if (ImGui::Selectable(row.label.c_str()))
        {
            place(s, std::string(row.classname), bind);
            bind = false;
        }
        RSR_TUT_CONTROL_N("rebuild.create.entity.", std::string(row.classname));
        place_drag_source(s, row.label.c_str(), [&] { place(s, std::string(row.classname), false); });
        if (ImGui::IsItemHovered())
        {
            // string_views are not NUL-terminated: print them with explicit lengths.
            const auto about = rb_entity_description_s3(row.classname);
            if (studio_tip_adds(about, row.label + " " + std::string(row.classname)))
                ImGui::SetTooltip("%.*s", int(about.size()), about.data());
        }
    });
    ImGui::EndDisabled();
    ImGui::PopID();
    return true;
}
} // namespace s3_editor
