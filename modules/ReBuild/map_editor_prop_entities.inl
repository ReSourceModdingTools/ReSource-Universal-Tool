// Included by map_editor_right.inl after the shared authoring catalog helpers.
#include "map_editor_prop_schema.inl"
#include "map_editor_prop_preview.inl"

// Exact spellings from installed ResourceTF2MenuLighting/maps/
// mp_rr_{arena_composite,desertlands_64k_x_64k}_script.ent. These are
// suggestions, not defaults or an assertion of engine support for other classes.
std::set<std::string> prop_key_choices(const Document &doc, const std::string &classname)
{
    std::set<std::string> keys;
    prop_schema_choices(keys, classname);
    for (const auto &other : doc.entities)
        if (entity_value(other, "classname") == classname)
            for (const auto &kv : other.properties)
                keys.insert(kv.first);
    return keys;
}

#include "map_editor_prop_links.inl"

struct PropInspectorState
{
    PropLinkIndex links;
    float linear_position{};
    ObjectId id{};
    std::string filter, key, value, key_search, model_search, previous_search;
    std::vector<std::size_t> matches;
    std::set<std::string> choices, classes;
    std::uint64_t catalog{~std::uint64_t{}}, revision{~std::uint64_t{}};
    PropPreview preview;
};

bool prop_commit(State &s, const Entity &e, std::string key, std::string value)
{
    if (key.empty())
    {
        s.status = "Enter a property name.";
        return false;
    }
    const auto &pairs = e.properties;
    auto it = std::find_if(pairs.begin(), pairs.end(), [&](const auto &pair) { return pair.first == key; });
    if (it != pairs.end() && it->second == value)
        return false;
    if (it == pairs.end() && pairs.size() >= 65536)
    {
        s.status = "Entity property limit reached.";
        return false;
    }
    if (value.empty() && it == pairs.end())
    {
        // Editor::set_entity_property compares a missing key equal to empty text.
        auto doc = s.editor.document();
        auto &dest = doc.entities.at(std::size_t(&e - s.editor.document().entities.data()));
        dest.set_property(key, value);
        std::string error;
        if (!s.editor.apply_document(std::move(doc), error))
        {
            s.status = error;
            return false;
        }
    }
    else if (!s.editor.set_entity_property(e.id, key, value))
    {
        s.status = "Could not set " + key + ". Check the property name and value.";
        return false;
    }
    changed(s);
    s.status = "Updated " + key;
    return true;
}

bool prop_model_controls(State &s, const Entity &e, PropInspectorState &panel, ID3D11Device *device)
{
    const auto path = e.property("model");
    if (std::string picked;
        blend_paint::model_field(s, "prop-model-" + std::to_string(e.id), path, picked, device) && !picked.empty())
        return prop_commit(s, e, "model", picked);
    auto typed = path;
    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputTextWithHint("##model", "Model path", &typed, ImGuiInputTextFlags_EnterReturnsTrue))
        return prop_commit(s, e, "model", typed);
    if (ImGui::BeginDragDropTarget())
    {
        std::string error;
        MapAssetSelection asset;
        bool accepted = false;
        if (const auto *payload = ImGui::AcceptDragDropPayload(map_asset_payload_type))
        {
            if (decode_map_asset_drop(payload->Data, std::size_t(payload->DataSize), asset, error) &&
                asset.kind == MapBrowserAssetKind::Model)
                accepted = true;
            else
                s.status = error.empty() ? "Drop a model asset here." : error;
        }
        ImGui::EndDragDropTarget();
        if (accepted)
            return prop_commit(s, e, "model", asset.authoring_path);
    }
    if (path.empty() || path.front() == '*')
        return false;
    map_assets_request_model(path);
    const auto model = map_assets_get_model(path);
    if (!model)
    {
        const auto status = map_assets_status(path, MapAssetKind::Model);
        ImGui::TextWrapped("%s", status.pending           ? "Loading model..."
                                 : status.blocker.empty() ? "Model unavailable"
                                                          : status.blocker.c_str());
        return false;
    }
    const auto skin = e.property("skin");
    const auto label = skin.empty() ? std::string("Choose skin") : "Skin " + skin;
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##skin", label.c_str()))
    {
        std::string picked;
        for (std::size_t i = 0; i < std::max<std::size_t>(1, model->skin_families.size()); ++i)
        {
            const auto index = std::to_string(i);
            auto name = index;
            if (i < model->skin_names.size() && !model->skin_names[i].empty())
                name += "  " + model->skin_names[i];
            else if (!i)
                name += "  Default";
            if (ImGui::Selectable(name.c_str(), skin == index))
                picked = index;
        }
        ImGui::EndCombo();
        if (!picked.empty())
            return prop_commit(s, e, "skin", picked);
    }
    if (ImGui::CollapsingHeader("Bodygroups and animation"))
    {
        if (auto edit = prop_preview_panel(panel.preview, device, e, model))
            return prop_commit(s, e, edit->first, edit->second);
    }
    return false;
}

// Models pane: one place to choose what a placed model becomes. Classes come from the entity schema: every prop
// editor class whose native keys take a studio model (model and skin), plus the static prop class.
std::string model_place_class(const State &s)
{
    return !s.place_class.empty()
               ? s.place_class
               : std::string(rb_class_of_kind_s3(s.place_static_props ? "static_prop" : "dynamic_prop"));
}
std::vector<std::string> model_place_classes()
{
    std::vector<std::string> names;
    auto add = [&](std::string_view name) {
        if (!name.empty() && std::find(names.begin(), names.end(), name) == names.end())
            names.emplace_back(name);
    };
    add(rb_class_of_kind_s3("static_prop"));
    add(rb_class_of_kind_s3("dynamic_prop"));
    for (const auto &schema : rb_entity_schema_s3())
        if (prop_class_supported(schema.classname) && prop_native_key(schema.classname, "model") &&
            prop_native_key(schema.classname, "skin"))
            add(schema.classname);
    return names;
}
// "Dynamic prop (prop_dynamic)": a class of the profile's prop family reads with its family word last.
std::string model_class_label(std::string_view name)
{
    std::string words = entity_class_words(name);
    const auto cut = name.find('_');
    if (rb_class_is_s3("prop", name) && cut != std::string_view::npos && cut + 1 < name.size())
    {
        std::string family(name.substr(0, cut));
        for (auto &c : family)
            c = char(std::tolower(static_cast<unsigned char>(c)));
        words = entity_class_words(name.substr(cut + 1)) + " " + family;
    }
    return words + " (" + std::string(name) + ")";
}
std::string place_number(double v)
{
    char text[32];
    std::snprintf(text, sizeof(text), "%g", v);
    return text;
}
// An armed Models pane hologram follows the settings as they change.
void model_place_refresh(State &s)
{
    const auto &path = map_model_browser_selection();
    if (path.empty() || !placing(s) || s.place.entities.size() != 1 || !s.place.brushes.empty() ||
        s.place.entities.front().property("model") != path)
        return;
    update_placement(s, {}, {model_entity(s, path, {}, false)});
}
// Sets or clears (empty value) one Models pane key. Returns true when it changed.
bool model_place_put(State &s, const std::string &key, const std::string &value)
{
    auto &props = s.place_settings.properties;
    auto it = std::find_if(props.begin(), props.end(), [&](const auto &kv) { return kv.first == key; });
    if (it == props.end() ? value.empty() : it->second == value)
        return false;
    if (it != props.end())
        props.erase(it);
    if (!value.empty())
        s.place_settings.set_property(key, value);
    return true;
}
void model_placement_control(State &s)
{
    const auto current = model_place_class(s);
    ImGui::TextUnformatted("Type");
    ImGui::SetNextItemWidth(-1);
    if (!ImGui::BeginCombo("##model-placement-kind", model_class_label(current).c_str(), ImGuiComboFlags_HeightLarge))
        return;
    std::string picked;
    for (const auto &name : model_place_classes())
    {
        if (ImGui::Selectable(model_class_label(name).c_str(), name == current))
            picked = name;
        if (auto about = rb_entity_description_s3(name); !about.empty())
            ImGui::SetItemTooltip("%.*s", int(about.size()), about.data());
    }
    ImGui::EndCombo();
    if (picked.empty() || picked == current)
        return;
    s.place_class = picked;
    s.place_static_props = rb_class_is_s3("static_prop", picked);
    // Keys the new class does not take are dropped; the model frame keys (rotation, scale) stay.
    std::set<std::string> keys;
    prop_schema_choices(keys, picked);
    std::erase_if(s.place_settings.properties, [&](const auto &kv) {
        return kv.first != "angles" && kv.first != "modelscale" && !keys.count(kv.first);
    });
    model_place_refresh(s);
}
// One class key: on/off keys as Default/On/Off, everything else as text. Empty means unset and is never written.
bool model_place_key(State &s, const std::string &cls, const std::string &key)
{
    const auto rows = rb_class_key_rows_s3(cls, key);
    std::string hint;
    bool toggle = false;
    for (const auto *row : rows)
    {
        if (hint.empty() && !row->hint.empty())
            hint = row->hint;
        toggle |= row->toggle || row->type == S3FieldType::Boolean;
    }
    if (const auto *field = prop_native_key(cls, key))
        toggle |= rb_field_type_s3(*field) == S3FieldType::Boolean;
    for (const auto &[k, v] : rb_class_placement_keys_s3(cls))
        if (k == key)
            hint = "Placed as " + std::string(v);
    const auto value = s.place_settings.property(key);
    ImGui::PushID(key.c_str());
    ImGui::TextUnformatted(key.c_str());
    if (!hint.empty())
        ImGui::SetItemTooltip("%s", hint.c_str());
    ImGui::SetNextItemWidth(-1);
    bool edited = false;
    if (toggle)
    {
        const char *names[] = {"Default", "On", "Off"};
        const int at = value.empty() ? 0 : value == "0" ? 2 : 1;
        if (ImGui::BeginCombo("##value", names[at]))
        {
            for (int i = 0; i < 3; ++i)
                if (ImGui::Selectable(names[i], i == at))
                    edited = model_place_put(s, key, i == 0 ? "" : i == 1 ? "1" : "0");
            ImGui::EndCombo();
        }
    }
    else
    {
        auto typed = value;
        if (ImGui::InputTextWithHint("##value", hint.empty() ? "Default" : hint.c_str(), &typed))
            edited = model_place_put(s, key, typed);
    }
    ImGui::PopID();
    return edited;
}
void model_place_settings(State &s, ID3D11Device *device)
{
    // Process lifetime: the preview holds GPU resources that must not be released after the device at exit.
    static auto &preview = *new PropPreview;
    static std::string key_filter;
    model_placement_control(s);
    const auto cls = model_place_class(s);
    const auto &path = map_model_browser_selection();
    std::shared_ptr<const ModelPreview> model;
    if (!path.empty())
    {
        map_assets_request_model(path);
        model = map_assets_get_model(path);
    }
    bool edited = false;
    if (ui::section_header("Size and rotation", -1, false))
    {
        const double scale = placement::model_scale(s.place_settings);
        float value = float(scale);
        ImGui::TextUnformatted("Scale");
        ImGui::SetNextItemWidth(-1);
        if (ImGui::DragFloat("##place-scale", &value, .01f, 0, 0, "%.3f") && std::isfinite(value) && value > 0)
            edited |= model_place_put(s, "modelscale", value == 1 ? "" : place_number(value));
        if (model)
        {
            // Size from the model's bounds at this scale; editing one side scales the model evenly to match it.
            float size[3], extent[3];
            for (int i = 0; i < 3; ++i)
            {
                extent[i] = model->bounds_max[i] - model->bounds_min[i];
                size[i] = float(extent[i] * scale);
            }
            ImGui::TextUnformatted("Size in units (X, Y, Z)");
            ImGui::SetNextItemWidth(-1);
            float typed[3] = {size[0], size[1], size[2]};
            if (ImGui::DragFloat3("##place-size", typed, 1, 0, 0, "%.1f"))
                for (int i = 0; i < 3; ++i)
                    if (typed[i] != size[i] && extent[i] > 0 && std::isfinite(typed[i]) && typed[i] > 0)
                    {
                        const double next = typed[i] / extent[i];
                        edited |= model_place_put(s, "modelscale", next == 1 ? "" : place_number(next));
                        break;
                    }
        }
        Vec3 a{};
        placement::read3(s.place_settings.property("angles"), a);
        float angles[3] = {float(a.x), float(a.y), float(a.z)};
        ImGui::TextUnformatted("Rotation (pitch, yaw, roll)");
        ImGui::SetNextItemWidth(-1);
        if (ImGui::DragFloat3("##place-angles", angles, 1, -360, 360, "%.1f"))
            edited |= model_place_put(s, "angles",
                                      angles[0] || angles[1] || angles[2]
                                          ? placement::text3({angles[0], angles[1], angles[2]})
                                          : std::string());
    }
    std::set<std::string> keys;
    prop_schema_choices(keys, cls);
    for (auto frame : {"classname", "model", "origin", "angles", "modelscale"})
        keys.erase(frame);
    if (ui::section_header("Model settings", -1, false))
    {
        if (!model)
            ImGui::TextDisabled(path.empty() ? "Select a model below" : "Loading model...");
        if (model && keys.count("skin"))
        {
            // Skin: the model's material families.
            const auto skin = s.place_settings.property("skin");
            ImGui::TextUnformatted("Skin");
            ImGui::SetNextItemWidth(-1);
            auto label = [&](std::size_t i) {
                auto name = std::to_string(i);
                if (i < model->skin_names.size() && !model->skin_names[i].empty())
                    name += "  " + model->skin_names[i];
                else if (!i)
                    name += "  Default";
                return name;
            };
            std::size_t current = 0;
            std::from_chars(skin.data(), skin.data() + skin.size(), current);
            if (ImGui::BeginCombo("##place-skin", label(current).c_str()))
            {
                for (std::size_t i = 0; i < std::max<std::size_t>(1, model->skin_families.size()); ++i)
                    if (ImGui::Selectable(label(i).c_str(), i == current))
                        edited |= model_place_put(s, "skin", i ? std::to_string(i) : std::string());
                ImGui::EndCombo();
            }
        }
        if (model && ImGui::CollapsingHeader("Bodygroups and animation"))
            if (auto edit = prop_preview_panel(preview, device, model_entity(s, path, {}, false), model))
                edited |= model_place_put(s, edit->first, edit->second);
        // The class's own editor keys (schema class_keys shortcuts), then every other key it takes.
        std::vector<std::string> shortcuts;
        for (const auto *row : rb_class_keys_s3(cls))
            if (row->shortcut && keys.count(std::string(row->name)) &&
                std::find(shortcuts.begin(), shortcuts.end(), row->name) == shortcuts.end() && row->name != "skin")
                shortcuts.emplace_back(row->name);
        for (const auto &key : shortcuts)
            edited |= model_place_key(s, cls, key);
        if (ImGui::CollapsingHeader("More keys"))
        {
            ImGui::SetNextItemWidth(-1);
            ImGui::InputTextWithHint("##place-key-filter", "Filter keys", &key_filter);
            for (const auto &key : keys)
                if (key != "skin" && std::find(shortcuts.begin(), shortcuts.end(), key) == shortcuts.end() &&
                    (key_filter.empty() || ImStristr(key.c_str(), nullptr, key_filter.c_str(), nullptr)))
                    edited |= model_place_key(s, cls, key);
        }
    }
    if (edited)
        model_place_refresh(s);
}

bool prop_inspect_fields(State &s, const Entity &e, PropInspectorState &panel, ID3D11Device *device)
{
    // The class is chosen in the Class row above (object_overview::class_row).
    const auto classname = e.property("classname");
    const auto &path = entity_value(e, "model");
    if (!e.brushes.empty() || path.starts_with("*"))
    {
        ImGui::TextWrapped("%zu brushes  %s", e.brushes.size(), path.c_str());
    }
    else if (prop_model_controls(s, e, panel, device))
        return true;

    if (rb_class_is_s3("linear_mover", classname))
        prop_linear_travel(e, panel.linear_position);
    prop_link_details(s, e, panel.links);
    prop_inputs(classname);
    for (const auto *note : rb_class_notes_s3(classname))
        if (rb_class_note_applies_s3(*note, [&](std::string_view key) { return e.property(key); }))
            inspector_note("Class note", std::string(note->note).c_str());
    ImGui::SeparatorText("Properties");
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##filter", "Filter", &panel.filter);
    inspector_tip("Filters keys and values. Press Enter in a field to apply it. Right-click a key to remove it.");
    // Retain the original Details shortcuts even for absent keys. An untouched
    // field must never insert a guessed value into the document.
    // Shortcut keys of this class from the entity schema (class_keys rows marked shortcut).
    std::vector<std::string> shortcuts;
    for (const auto *row : rb_class_keys_s3(classname))
        if (row->shortcut && std::find(shortcuts.begin(), shortcuts.end(), row->name) == shortcuts.end())
            shortcuts.emplace_back(row->name);
    for (const auto &shortcut : shortcuts)
    {
        const char *key = shortcut.c_str();
        const std::string_view name = shortcut;
        if (!contains_text(key, panel.filter) ||
            std::any_of(e.properties.begin(), e.properties.end(), [&](const auto &pair) { return pair.first == name; }))
            continue;
        ImGui::PushID(key);
        std::string value;
        inspector_label(key);
        ImGui::SetNextItemWidth(-1);
        const bool edit = ImGui::InputTextWithHint("##missing", "unset", &value, ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::PopID();
        if (edit)
            return prop_commit(s, e, key, value);
    }
    int remove = -1;
    for (std::size_t i = 0; i < e.properties.size(); ++i)
    {
        const auto &[key, original] = e.properties[i];
        if (!contains_text(key, panel.filter) && !contains_text(original, panel.filter))
            continue;
        ImGui::PushID(int(i));
        if (inspector_label(key.c_str(), true))
        {
            ImGui::BeginTooltip();
            ImGui::TextUnformatted(key.c_str());
            prop_key_help(classname, key);
            if (key != "classname")
                ImGui::TextDisabled("Right-click to remove");
            ImGui::EndTooltip();
        }
        if (key != "classname" && ImGui::BeginPopupContextItem("key-menu"))
        {
            if (ImGui::MenuItem("Remove"))
                remove = int(i);
            ImGui::EndPopup();
        }
        auto value = original;
        const auto *field = prop_native_key(classname, key);
        const bool toggle = (field && field->type == S3FieldType::Boolean) || [&] {
            for (const auto *row : rb_class_key_rows_s3(classname, key))
                if (row->toggle)
                    return true;
            return false;
        }();
        bool toggled = false;
        if (toggle && (value == "0" || value == "1"))
        {
            bool checked = value == "1";
            if (ImGui::Checkbox("##enabled", &checked))
            {
                value = checked ? "1" : "0";
                toggled = true;
            }
            ImGui::SameLine();
        }
        ImGui::SetNextItemWidth(-1);
        const bool edit = ImGui::InputText("##field", &value, ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::PopID();
        if (edit || toggled)
        {
            // The editor setter addresses the first occurrence. Preserve repeated
            // outputs and their ordering when editing any subsequent occurrence.
            auto first = std::find_if(e.properties.begin(), e.properties.end(),
                                      [&](const auto &pair) { return pair.first == key; });
            if (first == e.properties.begin() + i)
                return prop_commit(s, e, key, value);
            if (value == original)
                return false;
            auto doc = s.editor.document();
            doc.entities.at(std::size_t(&e - s.editor.document().entities.data())).properties.at(i).second = value;
            std::string error;
            if (!s.editor.apply_document(std::move(doc), error))
            {
                s.status = error;
                return false;
            }
            changed(s);
            return true;
        }
    }
    if (remove >= 0)
    {
        auto doc = s.editor.document();
        auto &fields = doc.entities.at(std::size_t(&e - s.editor.document().entities.data())).properties;
        fields.erase(fields.begin() + remove);
        std::string error;
        if (!s.editor.apply_document(std::move(doc), error))
        {
            s.status = error;
            return false;
        }
        changed(s);
        return true;
    }
    ImGui::SeparatorText("Add property");
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##keys", "Keys for this class"))
    {
        if (ImGui::IsWindowAppearing())
        {
            panel.choices = prop_key_choices(s.editor.document(), classname);
            panel.key_search.clear();
        }
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##key-search", "Filter property names", &panel.key_search);
        for (const auto &name : panel.choices)
            if (contains_text(name, panel.key_search) && ImGui::Selectable(name.c_str(), panel.key == name))
            {
                panel.key = name;
                panel.value = e.property(name);
            }
        ImGui::EndCombo();
    }
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##key", "Property name", &panel.key);
    ImGui::SetNextItemWidth(-1);
    const bool enter = ImGui::InputTextWithHint("##value", "Value", &panel.value, ImGuiInputTextFlags_EnterReturnsTrue);
    if (!panel.key.empty())
    {
        prop_key_help(classname, panel.key);
        if (const auto *field = prop_native_key(classname, panel.key); field && field->type == S3FieldType::Boolean)
        {
            if (ImGui::SmallButton("Off"))
                panel.value = "0";
            ImGui::SameLine();
            if (ImGui::SmallButton("On"))
                panel.value = "1";
        }
    }
    if ((ImGui::Button("Apply property") || enter) && prop_commit(s, e, panel.key, panel.value))
    {
        panel.key.clear();
        panel.value.clear();
        panel.filter.clear();
        return true;
    }
    return false;
}

bool prop_entity_details(State &s, const Entity &e, ID3D11Device *device)
{
    if (!prop_class_supported(entity_value(e, "classname")))
        return false;
    static PropInspectorState panel;
    if (panel.id != e.id)
    {
        panel.id = e.id;
        panel.linear_position = 0;
        panel.filter.clear();
        panel.key.clear();
        panel.value.clear();
    }
    ImGui::PushID(std::to_string(e.id).c_str());
    const bool edited = prop_inspect_fields(s, e, panel, device);
    ImGui::PopID();
    if (!edited)
    {
        if (panel_ui::group("Outputs"))
            for (const auto &kv : e.properties)
                if (kv.first.starts_with("On"))
                    ImGui::TextWrapped("%s  %s", kv.first.c_str(), kv.second.c_str());
        if (layout_rt.clip || ui::more_options("keys", int(e.properties.size()), "Advanced"))
            inspector(s);
    }
    return true;
}
