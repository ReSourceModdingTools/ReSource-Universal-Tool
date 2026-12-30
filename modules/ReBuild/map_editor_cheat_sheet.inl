// The Cheat Sheet: a searchable reference of entities and of the names the game's scripts look for.
// Included inside map_editor_panels.cpp after rb_entity_editor_s3.inl.
void open_cheat_sheet(State &s, bool bindings, std::string filter)
{
    s.show_cheat_sheet = s.cheat_turn = true;
    s.cheat_bindings = bindings;
    s.cheat_filter = std::move(filter);
}
namespace cheat_sheet
{
// Each name once, in the order the game declares them.
template <class Pick> std::vector<const S3EntityField *> fields(const S3EntityClass &cls, Pick pick)
{
    std::vector<const S3EntityField *> out;
    for (const auto &field : cls.fields)
        if (pick(field) && !field.name.empty() &&
            std::none_of(out.begin(), out.end(), [&](const auto *seen) { return seen->name == field.name; }))
            out.push_back(&field);
    return out;
}
void field_list(const char *title, const std::vector<const S3EntityField *> &list)
{
    if (list.empty())
        return;
    ImGui::SeparatorText(title);
    for (const auto *field : list)
    {
        const std::string name(field->name);
        ImGui::PushID(field);
        if (ImGui::Selectable(name.c_str()))
            ImGui::SetClipboardText(name.c_str());
        ImGui::SetItemTooltip("Click to copy");
        if (field->type != S3FieldType::Void)
        {
            ImGui::SameLine();
            ImGui::TextDisabled("%s", s3_editor::label(field->type));
        }
        ImGui::PopID();
    }
}
void entities(State &s)
{
    const auto classes = rb_entity_schema_s3();
    if (classes.empty())
    {
        ImGui::TextWrapped("%s", std::string(rb_entity_schema_error_s3()).c_str());
        return;
    }
    const char *filter = s.cheat_filter.c_str();
    bool any = false;
    for (const auto &cls : classes)
    {
        const std::string name(cls.classname);
        const auto about = rb_entity_description_s3(cls.classname);
        const bool exact = s.cheat_filter == name;
        if (!exact && *filter && !s3_editor::matches(cls.classname, filter) &&
            !s3_editor::matches(entity_class_words(cls.classname), filter) && !s3_editor::matches(about, filter) &&
            std::none_of(cls.fields.begin(), cls.fields.end(),
                         [&](const auto &field) { return s3_editor::matches(field.name, filter); }))
            continue;
        any = true;
        if (exact && s.cheat_turn)
        {
            ImGui::SetNextItemOpen(true);
            ImGui::SetScrollHereY(0);
        }
        if (!ImGui::TreeNode(name.c_str()))
            continue;
        if (!about.empty())
            ImGui::TextWrapped("%s", std::string(about).c_str());
        ImGui::BeginDisabled(s3_editor::busy(s));
        if (ImGui::Button("Place"))
            s3_editor::place(s, name, false);
        ImGui::EndDisabled();
        field_list("Receives (inputs)", fields(cls, [](const auto &f) { return f.is_input(); }));
        field_list("Sends (outputs)", fields(cls, [](const auto &f) { return f.is_output(); }));
        field_list("Settings (keys)", fields(cls, [](const auto &f) { return f.is_key(); }));
        ImGui::TreePop();
    }
    if (!any)
        ImGui::TextDisabled("No matches");
}
void bindings(State &s)
{
    namespace ms = rsr::map::map_scripts;
    const auto catalog = ms::shipped_catalog();
    if (!catalog)
    {
        ImGui::TextWrapped("The game's scripts are not loaded. Choose the game folder first.");
        return;
    }
    const auto selected = s.editor.selection();
    const Entity *entity = selected.size() == 1 ? find_entity(s, selected.front()) : nullptr;
    const std::string classname = entity ? std::string(entity->property("classname")) : std::string{};
    ImGui::TextDisabled("%s", entity ? "Click a name to use it on the selected entity"
                                     : "Select an entity to give it 1 of these names");
    if (!ImGui::BeginTable("bindings", 3,
                           ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable |
                               ImGuiTableFlags_BordersInnerV))
        return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("Name");
    ImGui::TableSetupColumn("Entity");
    ImGui::TableSetupColumn("Script");
    ImGui::TableHeadersRow();
    const auto &text = s.cheat_filter;
    const auto name_of = [](const ms::Binding &b) -> const std::string & {
        return b.kind == "classname" ? b.classname : b.kind == "editorclass" ? b.editorclass : b.value;
    };
    std::vector<const ms::Binding *> rows;
    for (const auto &b : catalog->bindings)
        if (text.empty() || contains_text(name_of(b), text) || contains_text(b.classname, text) ||
            contains_text(b.file, text) || contains_text(b.function, text))
            rows.push_back(&b);
    ImGuiListClipper clipper;
    clipper.Begin(int(rows.size()));
    const ms::Binding *use = nullptr;
    while (clipper.Step())
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
        {
            const auto &b = *rows[std::size_t(i)];
            ImGui::TableNextRow();
            ImGui::PushID(&b);
            ImGui::TableNextColumn();
            // A name that belongs to another class can't go on this entity.
            ImGui::BeginDisabled(!entity || b.kind == "classname" || (!b.classname.empty() && b.classname != classname));
            if (ImGui::Selectable(name_of(b).c_str()))
                use = &b;
            ImGui::EndDisabled();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(b.classname.empty() ? "Any" : b.classname.c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(b.file.c_str());
            if (ImGui::IsItemHovered())
            {
                const bool server = b.realm.find("SERVER") != std::string::npos,
                           client = b.realm.find("CLIENT") != std::string::npos;
                ImGui::SetTooltip("%s\nRuns on the %s", b.function.c_str(),
                                  server && client ? "server and the client" : client ? "client" : "server");
            }
            ImGui::PopID();
        }
    ImGui::EndTable();
    if (!use)
        return;
    std::string error;
    if (ms::apply_binding(s.editor, entity->id, *use, error))
    {
        s.status = "The game script now handles this entity";
        changed(s);
    }
    else
        s.status = error;
}
} // namespace cheat_sheet
void draw_cheat_sheet(State &s)
{
    if (!s.show_cheat_sheet)
        return;
    if (s.cheat_turn)
    {
        ImGui::SetNextWindowCollapsed(false);
        ImGui::SetNextWindowFocus();
    }
    ImGui::SetNextWindowSize({studio_px(700), studio_px(650)}, ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Cheat Sheet", &s.show_cheat_sheet))
    {
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##search", "Search", &s.cheat_filter);
        if (ImGui::BeginTabBar("pages"))
        {
            for (const bool bindings : {false, true})
                if (ImGui::BeginTabItem(bindings ? "Game scripts" : "Entities", nullptr,
                                        s.cheat_turn && s.cheat_bindings == bindings ? ImGuiTabItemFlags_SetSelected
                                                                                     : 0))
                {
                    if (!s.cheat_turn)
                        s.cheat_bindings = bindings;
                    if (ImGui::BeginChild("page"))
                        bindings ? cheat_sheet::bindings(s) : cheat_sheet::entities(s);
                    ImGui::EndChild();
                    if (s.cheat_bindings == bindings)
                        s.cheat_turn = false;
                    ImGui::EndTabItem();
                }
            ImGui::EndTabBar();
        }
    }
    ImGui::End();
}
