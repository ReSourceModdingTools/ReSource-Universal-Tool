// Included inside the gameplay UI anonymous namespace.
bool gameplay_fields(Editor &editor, ZiplineGameplayState &d, const MapZiplinePanelState &host)
{
    if (editor.selection().empty() || !ImGui::TreeNode("All keys of the selection"))
        return false;
    bool changed = false;
    for (auto id : editor.selection())
    {
        const auto &entities = editor.document().entities;
        auto found = std::find_if(entities.begin(), entities.end(), [&](const Entity &e) { return e.id == id; });
        if (found == entities.end())
            continue;
        const auto &e = *found;
        const auto cls = e.property("classname");
        const bool endpoint = cls == "zipline" || cls == "zipline_end";
        if (!endpoint && !identify_zipline_gameplay(e))
            continue;
        const auto label = cls + " #" + std::to_string(id);
        Id scope(label.c_str());
        ImGui::TextUnformatted(label.c_str());
        auto keys = gameplay_keys::catalog(cls);
        for (const auto &row : e.properties)
        {
            const auto &k = row.first;
            if (k != "classname" && !k.starts_with("resource_zipline_") &&
                std::find(keys.begin(), keys.end(), k) == keys.end())
                keys.push_back(k);
        }
        const bool active = d.edit_id == id && d.edit_revision == editor.revision();
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##key", active ? d.edit_key.c_str() : "Choose a key"))
        {
            for (const auto &key : keys)
            {
                const auto value = e.property(key);
                const auto title = key + (value.empty() ? "" : " = " + value);
                if (ImGui::Selectable(title.c_str(), active && key == d.edit_key))
                {
                    d.edit_id = id;
                    d.edit_key = key;
                    d.edit_revision = editor.revision();
                    d.edit_value.fill(0);
                    std::copy_n(value.begin(), std::min(value.size(), d.edit_value.size() - 1), d.edit_value.begin());
                }
            }
            ImGui::EndCombo();
        }
        if (!active)
            continue;
        const auto &key = d.edit_key;
        if (key == "onMovingGeo")
            ImGui::TextWrapped("This key counts even with value 0. Remove it to turn it off.");
        if (key == "link_guid" || (endpoint && key == "link_to_guid_0"))
        {
            ImGui::TextWrapped("This links the 2 parts and is set by ReBuild.");
            continue;
        }
        if (std::count_if(e.properties.begin(), e.properties.end(), [&](const auto &row) { return row.first == key; }) >
            1)
        {
            ImGui::TextWrapped("This key is there more than once. Edit it under Outputs in Properties.");
            continue;
        }
        bool picker = false, picked = false;
        std::string typed = d.edit_value.data();
        if (host.value_field)
            picked = host.value_field("gameplay-" + std::to_string(id), cls, key, typed, picker);
        if (!picker)
        {
            ImGui::SetNextItemWidth(-1);
            ImGui::InputText("##value", d.edit_value.data(), d.edit_value.size());
        }
        else if (picked)
        {
            d.edit_value.fill(0);
            std::copy_n(typed.begin(), std::min(typed.size(), d.edit_value.size() - 1), d.edit_value.begin());
        }
        // A picker applies its choice at once; text waits for the button.
        const bool apply = picker ? picked : ImGui::Button("Set value", {-1, 0});
        const bool remove = ImGui::Button("Remove key", {-1, 0});
        if (!apply && !remove)
            continue;
        const std::string value = d.edit_value.data();
        if (apply && (!entity_output::token(value) ||
                      std::any_of(value.begin(), value.end(), [](unsigned char c) { return c < 32; })))
        {
            d.status = "Use a single line without quotes, up to 2047 bytes.";
            continue;
        }
        Document next = editor.document();
        auto &target = next.entities[static_cast<std::size_t>(found - entities.begin())];
        if (remove)
            std::erase_if(target.properties, [&](const auto &row) { return row.first == key; });
        else
            target.set_property(key, value);
        if (target.properties == e.properties)
        {
            d.status = "No change.";
            continue;
        }
        std::vector<ZiplinePair> pairs;
        if (endpoint && !inspect_zipline_pairs(next, pairs, d.status))
            continue;
        if (!validate_native_document(next, d.status))
            continue;
        changed = editor.apply_document(std::move(next), d.status);
        if (changed)
            d.status = "Updated " + key + ".";
        break;
    }
    ImGui::TreePop();
    return changed;
}
