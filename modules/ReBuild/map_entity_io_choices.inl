// Included by map_entity_io_panel.inl. All string views used as labels
// below point to entire string literals in the S3 catalog.
const char *io_extra_evidence(std::string_view name)
{
    // Separate client registry (virtual +8).
    if (name == "env_fog_controller")
        return "S3 client factory C_FogController. Server inputs unknown.";
    if (name == "fog_volume")
        return "S3 client factory C_FogVolume. Server inputs unknown.";
    // The game parses these names.
    if (name == "info_target_clientside" || name == "light_probe_volume" || name == "light_environment_volume")
        return "S3 native handler found. Server factory unknown.";
    return "No recovered S3 factory. Runtime support is unknown.";
}

bool io_partition_choice(State &s, const Entity &e)
{
    auto name = e.property("classname");
    for (auto &ch : name)
        if (ch >= 'A' && ch <= 'Z')
            ch += 'a' - 'A';
    if (name == "worldspawn" || name == "prop_static")
        return false;
    auto route = entity_output::declared_partition(e);
    const auto choice = e.property(entity_output::override_key);
    if (route.empty())
        route = entity_output::names[entity_io::partition(name)];
    const auto label = std::string("Partition   ") + route;
    if (!e.brushes.empty() || e.property("model").starts_with('*') || name == "zipline" || name == "zipline_end")
    {
        ImGui::TextDisabled("%s", label.c_str());
        return false;
    }
    if (!ImGui::BeginCombo("##io-route", label.c_str()))
        return false;
    std::string next = choice;
    if (ImGui::Selectable("Use source or class default", choice.empty()))
        next.clear();
    for (auto part : entity_output::names)
        if (ImGui::Selectable(part.data(), choice == part))
            next = part;
    ImGui::EndCombo();
    return next != choice && s.editor.set_entity_property(e.id, entity_output::override_key, next);
}

void io_ports(const S3EntityClass &cls, bool output, std::string &value)
{
    ImGui::PushID(output ? "output" : "input");
    const auto title = std::string(output ? "Outputs of " : "Inputs of ") + cls.classname.data();
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##ports", value.empty() ? title.c_str() : value.c_str()))
    {
        int count = 0;
        for (const auto &field : cls.fields)
        {
            if (!(output ? field.is_output() : field.is_input()))
                continue;
            ImGui::PushID(count++);
            ImGui::BeginDisabled(!output && !entity_io::supported_input(field.name));
            if (ImGui::Selectable(field.name.data(), value == field.name))
                value = field.name;
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s (%s)", field.declared_by.data(), field.member.data());
            ImGui::EndDisabled();
            ImGui::PopID();
        }
        if (!count)
            ImGui::TextDisabled("No names recovered");
        ImGui::EndCombo();
    }
    if (!value.empty() && !entity_io::has_port(cls, value, output))
        ImGui::TextWrapped("No exact %s match on %s.", output ? "output" : "input", cls.classname.data());
    ImGui::PopID();
}

void io_inputs(State &s, const Entity &source, entity_io::Connection &c)
{
    if (c.target.empty())
        return;
    std::set<std::string> classes;
    if (c.target == "!self")
        classes.insert(source.property("classname"));
    else
        for (const auto &candidate : s.editor.document().entities)
            if (candidate.property("targetname") == c.target)
                classes.insert(candidate.property("classname"));
    if (classes.empty())
        ImGui::TextWrapped("No exact local target. Runtime inputs are unknown.");
    for (const auto &name : classes)
    {
        ImGui::PushID(name.c_str());
        if (const auto *cls = rb_find_entity_s3(name))
            io_ports(*cls, false, c.input);
        else
            ImGui::TextWrapped("%s   %s", name.c_str(), io_extra_evidence(name));
        ImGui::PopID();
    }
}
