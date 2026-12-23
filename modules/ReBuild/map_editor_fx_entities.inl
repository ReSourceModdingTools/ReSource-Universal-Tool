#include "map_editor_fx_fields.inl"
// Included in map_editor_right.inl after the shared authoring catalog helpers.

bool draw_fx_entity(State &s, const Entity &e, ID3D11Device *device)
{
    const auto kind = lower(e.property("classname"));
    if (!fx_fields::handles(kind))
        return false;
    // Particle classes carry a particle_effect key role in the entity schema.
    const std::string effect_key(rb_class_role_key_s3(kind, "particle_effect"));
    const bool particle = !effect_key.empty();
    const auto fields = fx_fields::describe(kind);
    const bool registered = rb_find_entity_s3(kind) != nullptr;
    auto guid_key = [&](std::string_view name) {
        const auto link = rb_entity_semantics_s3().link.prefix;
        return registered && (fx_fields::matches(name, "link_guid") || (!link.empty() && name.starts_with(link)));
    };
    const auto id = e.id;
    const auto scope = "fx-" + std::to_string(id);
    ImGui::PushID(scope.c_str());
    ImGui::TextWrapped("%s", kind.c_str());
    for (const auto *note : rb_class_notes_s3(kind))
        if (rb_class_note_applies_s3(*note, [&](std::string_view k) { return e.property(k); }))
            inspector_note("Class note", std::string(note->note).c_str());
    (void)0;

    // Defer all mutations. Commits invalidate entity references.
    std::string key, value;
    bool remove = false, add = false;
    std::size_t row = e.properties.size();
    auto lookup = [&](std::string_view name) -> const fx_fields::Field * {
        for (const auto &f : fields)
            if (fx_fields::matches(name, f))
                return &f;
        return nullptr;
    };
    auto field = [&](const std::string &name, const std::string *stored, std::size_t index) {
        const auto *spec = lookup(name);
        auto text = stored ? *stored : std::string{};
        ImGui::PushID(name.c_str());
        const bool guid = guid_key(name);
        const auto declared = guid ? S3FieldType::String : spec ? spec->type : S3FieldType::Unknown;
        ImGui::PushID(static_cast<int>(index));
        ImGui::TextDisabled("%s", name.c_str());
        const bool removable = stored && !fx_fields::matches(name, "origin");
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip) && (spec || removable))
        {
            ImGui::BeginTooltip();
            if (spec)
                ImGui::Text("%.*s", int(spec->source.size()), spec->source.data());
            if (removable)
                ImGui::TextDisabled("Right-click to remove");
            ImGui::EndTooltip();
        }
        if (removable && ImGui::BeginPopupContextItem("key-menu"))
        {
            if (ImGui::MenuItem("Remove"))
            {
                key = name;
                remove = true;
                row = index;
            }
            ImGui::EndPopup();
        }
        const auto type = fx_fields::choose_type(declared, guid);
        if (fx_fields::edit(type, text, stored != nullptr) && (stored ? text != *stored : !text.empty()))
        {
            if (guid && type == S3FieldType::String ? fx_fields::valid_guid(text) : fx_fields::valid(type, text))
            {
                key = name;
                value = std::move(text);
                row = index;
            }
            else
                s.status = name + " expects " + (guid ? "a hexadecimal GUID" : fx_fields::label(type)) + ".";
        }
        ImGui::PopID();
        ImGui::PopID();
    };
    for (std::size_t i = 0; i < e.properties.size(); ++i)
    {
        const auto &p = e.properties[i];
        if (p.first != "classname")
            field(p.first, &p.second, i);
    }
    auto missing = [&](std::string_view name) {
        return std::none_of(e.properties.begin(), e.properties.end(), [&](const auto &p) { return p.first == name; });
    };
    auto suggest = [&](const fx_fields::Field &f) {
        if (std::none_of(e.properties.begin(), e.properties.end(),
                         [&](const auto &p) { return fx_fields::matches(p.first, f); }))
            field(std::string(f.name), nullptr, e.properties.size());
    };
    if (particle)
    {
        if (const auto *effect = lookup(effect_key))
            suggest(*effect);
        if (ImGui::CollapsingHeader("Choose effect"))
        {
            refresh_authoring_catalog(s);
            ImGui::SetNextItemWidth(-1);
            ImGui::InputTextWithHint("##filter", "Search effect names", &s.effect_filter);
            const auto &matches = authoring_matches(s.effect_catalog, s.effect_filter, s.effect_match_filter,
                                                    s.effect_matches, s.effect_matches_dirty);
            if (ImGui::BeginChild("effects", {0, ImGui::GetTextLineHeightWithSpacing() * 7}, true))
            {
                const auto current = e.property(effect_key);
                ImGuiListClipper clip;
                clip.Begin(static_cast<int>(matches.size()));
                while (clip.Step())
                    for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
                    {
                        const auto &name = s.effect_catalog[matches[i]];
                        ImGui::PushID(i);
                        if (ImGui::Selectable(name.c_str(), name == current) && name != current)
                        {
                            key = effect_key;
                            value = name;
                        }
                        if (ImGui::IsItemHovered())
                            ImGui::SetTooltip("%s", name.c_str());
                        ImGui::PopID();
                    }
            }
            ImGui::EndChild();
        }
        if (ImGui::CollapsingHeader("EFCT preview"))
        {
            (void)0;
            draw_map_particle_preview(device, e.property(effect_key));
        }
    }
    for (const auto &f : fields)
        if (!f.extra && f.name != effect_key)
            suggest(f);
    if (std::any_of(fields.begin(), fields.end(), [](const auto &f) { return f.extra; }) &&
        ImGui::CollapsingHeader("Base keys and outputs"))
    {
        for (const auto &f : fields)
            if (f.extra)
                suggest(f);
    }
    if (ImGui::CollapsingHeader("Add exact key"))
    {
        static ObjectId owner{};
        static std::uint64_t revision{};
        static std::string new_key, new_value;
        if (owner != id || revision != s.editor.revision())
        {
            owner = id;
            revision = s.editor.revision();
            new_key.clear();
            new_value.clear();
        }
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##key", "Key", &new_key);
        if (registered)
            inspector_tip("For a named link, append its suffix to link_to_guid_.");
        const auto *spec = lookup(new_key);
        ImGui::PushID(new_key.c_str());
        const bool guid = guid_key(new_key);
        const auto type = fx_fields::choose_type(guid   ? S3FieldType::String
                                                 : spec ? spec->type
                                                        : S3FieldType::Unknown,
                                                 guid);
        fx_fields::edit(type, new_value, true);
        ImGui::PopID();
        const bool exists = !missing(new_key);
        const bool valid =
            guid && type == S3FieldType::String ? fx_fields::valid_guid(new_value) : fx_fields::valid(type, new_value);
        if (!valid)
            ImGui::TextWrapped("Expected %s.", guid ? "a hexadecimal GUID" : fx_fields::label(type));
        ImGui::BeginDisabled(exists || new_key.empty() || !valid || (new_key == "origin" && new_value.empty()));
        if (ImGui::Button("Add key"))
        {
            key = new_key;
            value = new_value;
            add = true;
            ImGui::PushID(key.c_str());
            ImGui::PushID(static_cast<int>(e.properties.size()));
            ImGui::GetStateStorage()->SetInt(ImGui::GetID("format"), int(type));
            ImGui::PopID();
            ImGui::PopID();
        }
        ImGui::EndDisabled();
        if (exists)
            ImGui::TextDisabled("Key exists");
    }
    ImGui::PopID();
    if (!key.empty())
    {
        bool edited = false;
        // Address repeated imported keys individually, including output events.
        const bool repeated = row < e.properties.size() && std::any_of(
                                                               e.properties.begin(), e.properties.begin() + row,
                                                               [&](const auto &p) { return p.first == key; });
        if (remove || repeated || (add && value.empty()))
        {
            // set_entity_property treats absent and empty as equal.
            auto next = s.editor.document();
            for (auto &entity : next.entities)
                if (entity.id == id)
                {
                    if (remove)
                        entity.properties.erase(entity.properties.begin() + row);
                    else if (repeated)
                        entity.properties[row].second = value;
                    else
                        entity.set_property(key, value);
                    break;
                }
            edited = s.editor.apply_document(std::move(next), s.status);
        }
        else
            edited = s.editor.set_entity_property(id, key, value);
        if (edited)
        {
            changed(s);
            s.status = key + (remove ? " removed." : " saved.");
        }
        else if (!remove && !(add && value.empty()))
            s.status = "Invalid FX key or value.";
    }
    else if (layout_rt.clip || ui::more_options("keys", int(e.properties.size()), "Advanced"))
        inspector(s);
    return true;
}
