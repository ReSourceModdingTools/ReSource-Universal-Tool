// Inside the map editor's namespace. Use the existing Place and Details panes.
// Picking a class (or typing one and pressing Enter) arms the cursor hologram at once: click places, Shift keeps
// placing, Esc cancels. Script and logic classes carry no model, so the picker lists them by name.
void place_script_entity(State &s)
{
    if (!ImGui::CollapsingHeader("Script and logic entities"))
        return;
    auto valid = [](const std::string &name) {
        const auto *cls = rb_find_entity_s3(name);
        return !name.empty() && entity_io::script_class(cls ? cls->classname : std::string_view(name)) &&
               name.size() <= 255 && name.back() != '_' &&
               name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_ABCDEFGHIJKLMNOPQRSTUVWXYZ") ==
                   name.npos;
    };
    auto arm = [&s](const std::string &name) {
        Entity e;
        e.set_property("classname", name);
        arm_entity_placement(s, std::move(e));
    };
    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputTextWithHint("##io-class", "Type a class name, Enter places", &s.io_class,
                                 ImGuiInputTextFlags_EnterReturnsTrue) &&
        valid(s.io_class))
        arm(s.io_class);
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##io-factory", "Pick a class", ImGuiComboFlags_HeightLarge))
    {
        static std::string filter;
        if (ImGui::IsWindowAppearing())
            filter.clear();
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##filter", "Search classes", &filter);
        std::vector<std::string_view> names;
        for (const auto &cls : rb_entity_schema_s3())
            if (entity_io::script_class(cls.classname))
                names.push_back(cls.classname);
        draw_entity_class_groups(
            group_entity_classes(names), !filter.empty(), s.io_class,
            [&](const EntityClassRow &row) {
                return filter.empty() || contains_text(row.label, filter) ||
                       contains_text(std::string(row.classname), filter);
            },
            [&](const EntityClassRow &row) {
                const std::string name(row.classname);
                if (ImGui::Selectable(row.label.c_str(), s.io_class == row.classname))
                {
                    s.io_class = name;
                    arm(name);
                }
                ImGui::SetItemTooltip("%.*s", int(row.classname.size()), row.classname.data());
                place_drag_source(s, name.c_str(), [&] {
                    s.io_class = name;
                    arm(name);
                });
            });
        ImGui::EndCombo();
    }
    const auto &name = s.io_class;
    if (const auto *cls = rb_find_entity_s3(name))
    {
        if (const auto about = rb_entity_description_s3(cls->classname); !about.empty())
            ImGui::TextWrapped("%s", std::string(about).c_str());
    }
    else if (!name.empty())
        ImGui::TextDisabled("Not a known class");
}

#include "map_entity_io_choices.inl"

// Which partition the entity is compiled into, for the Map data part of Properties.
bool entity_partition(State &s, const Entity &e)
{
    ImGui::PushID("entity-io");
    const bool edited = io_partition_choice(s, e);
    ImGui::PopID();
    if (edited)
        changed(s);
    return edited;
}

// Inputs and outputs only.
bool draw_entity_io(State &s, const Entity &e)
{
    const auto classname = e.property("classname");
    const auto output = [&](const std::string &key) {
        return audio_output_key(key) || rb_is_output_s3(classname, key);
    };
    const auto rows = std::count_if(e.properties.begin(), e.properties.end(), [&](const auto &p) { return output(p.first); });
    const bool io_open = rsr::ui::section_header("Connections", int(rows));
    const auto *factory = rb_find_entity_s3(classname);
    inspector_tip("What happens to other entities when something happens to this one, and the other way round");
    if (!io_open)
        return false;
    auto &p = s.io_panel;
    if (p.owner != e.id || p.revision != s.editor.revision())
    {
        p = {};
        p.owner = e.id;
        p.revision = s.editor.revision();
    }
    ImGui::PushID("entity-io");
    const auto field = [](const char *label, std::string &value) {
        inspector_label(label);
        ImGui::SetNextItemWidth(-1);
        ImGui::PushID(label);
        ImGui::InputText("##field", &value);
        ImGui::PopID();
    };
    const auto typed = [](const char *hint, std::string &value) {
        ImGui::PushID(hint);
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##typed", hint, &value);
        ImGui::PopID();
    };
    bool edited = false;
    if (factory && rsr::ui::section_header("What this entity can send and receive", -1, false))
        for (const bool sends : {true, false})
        {
            std::set<std::string_view> names;
            for (const auto &port : factory->fields)
                if (sends ? port.is_output() : port.is_input())
                    names.insert(port.name);
            ImGui::TextDisabled("%s", names.empty() ? sends ? "Sends nothing" : "Receives nothing"
                                      : sends       ? "Sends"
                                                    : "Receives");
            ImGui::PushID(sends);
            for (const auto name : names)
            {
                const std::string text(name);
                const bool blocked = !sends && rb_map_output_blocked_s3(name);
                if (ImGui::Selectable((text + (blocked ? "  (not from maps)" : "")).c_str()))
                {
                    ImGui::SetClipboardText(text.c_str());
                    s.status = "Copied " + text;
                }
                inspector_tip(blocked ? "Scripts can use this input. The game ignores it from a map. Click to copy the name"
                                      : "Click to copy the name");
            }
            ImGui::PopID();
        }
    if (!edited && rsr::ui::section_header("Incoming", -1, false))
    {
        const auto target = e.property("targetname");
        int matches = 0;
        if (!target.empty())
            for (const auto &source : s.editor.document().entities)
            {
                for (std::size_t row = 0; row < source.properties.size(); ++row)
                {
                    const auto &[key, value] = source.properties[row];
                    if (!audio_output_key(key))
                        continue;
                    entity_io::Connection action;
                    if (!entity_io::decode(key, value, action) || action.target != target)
                        continue;
                    ++matches;
                    ImGui::TextWrapped("%s %s (#%llu)  %s -> %s (%s)", source.property("classname").c_str(),
                                       source.property("targetname").c_str(),
                                       static_cast<unsigned long long>(source.id), key.c_str(), action.input.c_str(),
                                       action.parameter.c_str());
                    ImGui::PushID(matches);
                    const bool open = ImGui::SmallButton("Edit at source");
                    ImGui::PopID();
                    if (open)
                    {
                        p = {};
                        p.owner = source.id;
                        p.revision = s.editor.revision();
                        p.index = row;
                        p.draft = std::move(action);
                        s.editor.select(source.id);
                        ImGui::PopID();
                        return true;
                    }
                }
            }
        if (!matches)
            ImGui::TextDisabled("%s", target.empty() ? "Give this entity a name first." : "Nothing in this map triggers it.");
    }
    if (!edited)
    {
        for (std::size_t i = 0; i < e.properties.size(); ++i)
        {
            const auto &[key, value] = e.properties[i];
            if (!output(key))
                continue;
            ImGui::PushID(static_cast<int>(i));
            entity_io::Connection action;
            if (audio_output_key(key) && entity_io::decode(key, value, action))
            {
                const auto line = key + "  " + action.target + "  " + action.input;
                if (ImGui::Selectable(line.c_str(), p.index == i))
                {
                    p.index = i;
                    p.draft = std::move(action);
                    p.error.clear();
                }
                inspector_tip("Click to edit. Right-click to remove.");
            }
            else
            {
                // More or fewer parts than a connection has: edited as the text the map stores.
                inspector_label(key.c_str());
                auto text = value;
                ImGui::SetNextItemWidth(-1);
                ImGui::InputText("##raw", &text);
                if (ImGui::IsItemDeactivatedAfterEdit() && text != value)
                {
                    edited = s.editor.edit_entity_property(e.id, i, key, &text);
                    if (!edited)
                        p.error = "Quotes and line breaks cannot be stored in a map.";
                }
                inspector_tip("Stored as text because it is not a standard connection. Right-click to remove.");
            }
            if (ImGui::BeginPopupContextItem("connection-menu"))
            {
                if (ImGui::MenuItem("Copy value"))
                    ImGui::SetClipboardText(value.c_str());
                if (ImGui::MenuItem("Remove"))
                    edited = s.editor.edit_entity_property(e.id, i, key, nullptr);
                ImGui::EndPopup();
            }
            ImGui::PopID();
            if (edited)
                break;
        }
    }
    if (!edited)
    {
        auto &c = p.draft;
        // Lists first; the text fields under them take names the lists cannot know.
        ImGui::TextUnformatted("Output");
        ImGui::SetNextItemWidth(-1);
        if (factory)
            io_ports(*factory, true, c.output);
        typed("Output name", c.output);
        ImGui::TextUnformatted("Target");
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##target-list", c.target.empty() ? "Choose named entity" : c.target.c_str()))
        {
            int row = 0;
            for (const auto &candidate : s.editor.document().entities)
            {
                const auto name = candidate.property("targetname");
                if (name.empty())
                    continue;
                ImGui::PushID(row++);
                if (ImGui::Selectable(name.c_str(), name == c.target))
                    c.target = name;
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        typed("Target name, or !self", c.target);
        ImGui::TextUnformatted("Input");
        io_inputs(s, e, c);
        typed("Input name", c.input);
        field("Parameter", c.parameter);
        field("Delay", c.delay);
        field("Fire count (-1 unlimited)", c.times);
        if (ImGui::Button(p.index == p.append ? "Add connection" : "Update connection"))
        {
            std::string value;
            if (entity_io::encode(c, value, p.error))
            {
                edited = s.editor.edit_output(e.id, p.index, c.output, std::move(value));
                if (!edited)
                    p.error = "Connection unchanged or rejected.";
            }
        }
        if (ImGui::Button("Clear draft"))
            p = {};
    }
    if (!p.error.empty())
        ImGui::TextWrapped("%s", p.error.c_str());
    ImGui::PopID();
    if (edited)
        changed(s);
    return edited;
}
