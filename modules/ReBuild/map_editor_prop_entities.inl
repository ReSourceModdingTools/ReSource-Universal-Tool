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

namespace object_overview
{
bool model_entity(const Entity &e);
bool scale_kept(std::string_view classname);
bool set_class(State &s, const std::vector<const Entity *> &picked, const std::string &classname);
} // namespace object_overview
// The model of an entity: picker, its path (typed on demand) which also takes a dropped model, and its packages.
bool model_choice(State &s, const std::string &owner, const std::string &path, std::string &picked,
                  ID3D11Device *device)
{
    if (blend_paint::model_field(s, owner, path, picked, device) && !picked.empty())
        return true;
    picked = path;
    if (inspector_pickers::path_line(owner, picked, "No model"))
        return true;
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
        {
            picked = asset.authoring_path;
            return true;
        }
    }
    inspector_pickers::package_rows(path);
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
// The model chosen in the Models pane, from the list that is open there.
std::string model_place_path(const State &s)
{
    if (!s.presets.browse_maps)
        return map_model_browser_selection();
    const auto &b = preset_pool::browser();
    return b.models && b.selected >= 0 && std::size_t(b.selected) < b.library.rows.size()
               ? b.library.rows[std::size_t(b.selected)].name
               : std::string{};
}
// An armed Models pane hologram follows the settings as they change. Map RPaks rebuilds its own row of copies
// (preset_pool::panel).
void model_place_refresh(State &s)
{
    const auto path = model_place_path(s);
    if (s.presets.browse_maps || path.empty() || !placing(s) || s.place.entities.size() != 1 || !s.place.brushes.empty() ||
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
// Class list of placed models; returns the class picked this frame, or nothing.
std::string model_class_combo(const std::string &current)
{
    ImGui::TextUnformatted("Type");
    ImGui::SetNextItemWidth(-1);
    if (!ImGui::BeginCombo("##model-placement-kind", model_class_label(current).c_str(), ImGuiComboFlags_HeightLarge))
        return {};
    std::string picked;
    for (const auto &name : model_place_classes())
    {
        if (ImGui::Selectable(model_class_label(name).c_str(), name == current))
            picked = name;
        if (auto about = rb_entity_description_s3(name); !about.empty())
            ImGui::SetItemTooltip("%.*s", int(about.size()), about.data());
    }
    ImGui::EndCombo();
    return picked == current ? std::string{} : picked;
}
void model_place_set_class(State &s, const std::string &picked)
{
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
void model_placement_control(State &s)
{
    if (const auto picked = model_class_combo(model_place_class(s)); !picked.empty())
        model_place_set_class(s, picked);
}
// One class key: on/off keys as Default/On/Off, keys that name an asset or entity as its picker, everything else as
// text. Empty means unset. live: text applies while typing, else when the field is left.
void model_place_key(State &s, const Entity &entity, const std::string &cls, const std::string &key, bool live,
                     ID3D11Device *device, std::optional<PropEdit> &edit)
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
    const auto value = entity.property(key);
    ImGui::PushID(key.c_str());
    ImGui::TextUnformatted(key.c_str());
    if (!hint.empty())
        ImGui::SetItemTooltip("%s", hint.c_str());
    auto typed = value;
    bool picker = false;
    if (toggle)
    {
        const char *names[] = {"Default", "On", "Off"};
        const int at = value.empty() ? 0 : value == "0" ? 2 : 1;
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##value", names[at]))
        {
            for (int i = 0; i < 3; ++i)
                if (ImGui::Selectable(names[i], i == at))
                    edit = {key, i == 0 ? "" : i == 1 ? "1" : "0"};
            ImGui::EndCombo();
        }
    }
    else if (inspector_pickers::value_field(s, std::to_string(entity.id), cls, key, typed, device, picker))
        edit = {key, typed};
    else if (!picker)
    {
        ImGui::SetNextItemWidth(-1);
        const bool typing = ImGui::InputTextWithHint("##value", hint.empty() ? "Default" : hint.c_str(), &typed);
        if ((live ? typing : ImGui::IsItemDeactivatedAfterEdit()) && typed != value)
            edit = {key, typed};
    }
    ImGui::PopID();
}
// The class's own editor keys (schema class_keys shortcuts), then every other key it takes.
void class_key_rows(State &s, const Entity &entity, const std::string &cls, const std::set<std::string> &keys, bool live,
                    ID3D11Device *device, std::optional<PropEdit> &edit)
{
    static std::string key_filter;
    std::vector<std::string> shortcuts;
    for (const auto *row : rb_class_keys_s3(cls))
        if (row->shortcut && keys.count(std::string(row->name)) &&
            std::find(shortcuts.begin(), shortcuts.end(), row->name) == shortcuts.end())
            shortcuts.emplace_back(row->name);
    for (const auto &key : shortcuts)
        model_place_key(s, entity, cls, key, live, device, edit);
    // A class without shortcuts shows its keys at once.
    if (keys.size() <= shortcuts.size() ||
        !ImGui::CollapsingHeader("More keys", shortcuts.empty() ? ImGuiTreeNodeFlags_DefaultOpen : 0))
        return;
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##place-key-filter", "Filter keys", &key_filter);
    for (const auto &key : keys)
        if (std::find(shortcuts.begin(), shortcuts.end(), key) == shortcuts.end() &&
            (key_filter.empty() || ImStristr(key.c_str(), nullptr, key_filter.c_str(), nullptr)))
            model_place_key(s, entity, cls, key, live, device, edit);
}
bool next_entity_rows(State &s, Entity &entity, ID3D11Device *device, bool turns)
{
    const auto cls = entity.property("classname");
    std::optional<PropEdit> edit;
    if (turns)
    {
        static constexpr const char *names[] = {"P", "Y", "R"};
        Vec3 a{};
        placement::read3(entity.property("angles"), a);
        double v[] = {a.x, a.y, a.z};
        if (inspector_pickers::number_row("rotation", "Rotation", names, v, 1, -std::numeric_limits<double>::max(),
                                          "%.2f", true, "Pitch, yaw and roll in degrees", false) >= 0)
            edit = {"angles", placement::text3({v[0], v[1], v[2]})};
    }
    std::set<std::string> keys;
    prop_schema_choices(keys, cls);
    for (const auto &[key, value] : entity.properties)
        keys.insert(key);
    // The class was picked, the viewport sets the position, and rotation has its own row.
    for (auto frame : {"classname", "origin", "angles"})
        keys.erase(frame);
    class_key_rows(s, entity, cls, keys, true, device, edit);
    if (!edit)
        return false;
    if (edit->second.empty())
        std::erase_if(entity.properties, [&](const auto &kv) { return kv.first == edit->first; });
    else
        entity.set_property(edit->first, edit->second);
    return true;
}
void placement_entity_keys(State &s, ID3D11Device *device)
{
    if (!placing(s) || !s.place.entity_keys || s.place.entities.size() != 1)
        return;
    Entity entity = s.place.entities.front();
    ImGui::PushID("placement-entity-keys");
    if (rsr::ui::section_header("Settings of the next entity"))
    {
        ImGui::TextWrapped("%s", model_class_label(entity.property("classname")).c_str());
        if (next_entity_rows(s, entity, device, true))
            update_placement(s, {}, {std::move(entity)});
    }
    ImGui::PopID();
}
// Sets a key of the placed entity, or of the model placed next (placed null). An empty value removes the key.
bool model_row_put(State &s, const Entity *placed, const PropEdit &edit)
{
    const auto &[key, value] = edit;
    if (!placed)
    {
        if (!model_place_put(s, key, value))
            return false;
        model_place_refresh(s);
        return true;
    }
    if (!value.empty())
        return prop_commit(s, *placed, key, value);
    Entity copy = *placed;
    if (!std::erase_if(copy.properties, [&](const auto &kv) { return kv.first == key; }))
        return false;
    std::string error;
    if (!s.editor.replace_objects({std::move(copy)}, {}, error))
    {
        s.status = error;
        return false;
    }
    changed(s);
    s.status = "Removed " + key;
    return true;
}
// Placement of 1 model: the same rows for the model placed next (placed null, in the Models pane) and for a placed one.
// pane: with the type and the class keys, which the inspector shows in its own rows. True when an edit was applied;
// placed is then stale.
bool model_rows(State &s, const Entity *placed, const Entity &entity, bool pane, ID3D11Device *device)
{
    // Process lifetime: the previews hold GPU resources that must not be released after the device at exit.
    static auto &previews = *new std::array<PropPreview, 2>;
    namespace pick = inspector_pickers;
    const auto cls = entity.property("classname"), path = entity.property("model");
    const auto owner = "model-" + std::to_string(entity.id);
    const bool live = !placed;
    std::optional<PropEdit> edit;
    std::string type;
    ImGui::PushID(owner.c_str());
    if (pane)
        type = model_class_combo(cls);
    else if (std::string picked; model_choice(s, owner, path, picked, device))
        edit = {"model", picked};
    std::shared_ptr<const ModelPreview> model;
    if (!path.empty())
    {
        map_assets_request_model(path);
        model = map_assets_get_model(path);
    }
    static constexpr const char *axes[] = {"X", "Y", "Z"}, *sides[] = {"W", "D", "H"}, *turns[] = {"P", "Y", "R"},
                                *none[] = {""};
    if (placed)
    {
        Vec3 at{};
        placement::read3(entity.property("origin"), at);
        double v[] = {at.x, at.y, at.z};
        if (pick::number_row("position", "Position", axes, v, 1, -std::numeric_limits<double>::max(), "%.2f", live) >= 0)
            edit = {"origin", placement::text3({v[0], v[1], v[2]})};
    }
    {
        Vec3 a{};
        placement::read3(entity.property("angles"), a);
        double v[] = {a.x, a.y, a.z};
        if (pick::number_row("rotation", "Rotation", turns, v, 1, -std::numeric_limits<double>::max(), "%.2f", live,
                             "Pitch, yaw and roll in degrees", false) >= 0)
            edit = {"angles", placed || v[0] || v[1] || v[2] ? placement::text3({v[0], v[1], v[2]}) : std::string{}};
    }
    // The format stores 1 scale, so a changed side scales the model evenly.
    const bool scales = object_overview::scale_kept(cls);
    double scale = scales ? placement::model_scale(entity) : 1.;
    const char *why = scales ? "Scales the model evenly: the map stores 1 scale"
                             : "This class has no model scale in the game, so the model is drawn at scale 1";
    double next = 0;
    ImGui::BeginDisabled(!scales);
    if (double v[] = {scale}; pick::number_row("scale", "Scale", none, v, .01f, 0, "%.4g", live, why) >= 0)
        next = v[0];
    if (model)
    {
        double extent[3], v[3];
        for (int i = 0; i < 3; ++i)
        {
            extent[i] = double(model->bounds_max[i]) - double(model->bounds_min[i]);
            v[i] = extent[i] * scale;
        }
        if (const int i = pick::number_row("size", "Size in units", sides, v, 1, 0, "%.1f", live, why);
            i >= 0 && extent[i] > 0)
            next = v[i] / extent[i];
    }
    ImGui::EndDisabled();
    if (next > 0 && std::isfinite(next))
    {
        char text[48];
        std::snprintf(text, sizeof text, "%.10g", next);
        edit = {"modelscale", !placed && next == 1 ? "" : text};
    }
    std::set<std::string> keys;
    prop_schema_choices(keys, cls);
    if (keys.count("skin") || !entity.property("skin").empty())
    {
        ImGui::TextUnformatted("Skin");
        if (std::string picked; pick::skin_field(owner, path, entity.property("skin"), picked, device))
            edit = {"skin", !placed && picked == "0" ? std::string{} : picked};
    }
    else if (!model)
        ImGui::TextDisabled(path.empty() ? "Pick a model" : "Loading model...");
    if (model && prop_class_supported(cls) && ImGui::CollapsingHeader("Bodygroups and animation"))
        if (auto change = prop_preview_panel(previews[placed ? 1 : 0], device, entity, model))
            edit = std::move(change);
    if (pane)
    {
        for (auto frame : {"classname", "model", "origin", "angles", "modelscale", "skin"})
            keys.erase(frame);
        class_key_rows(s, entity, cls, keys, live, device, edit);
    }
    ImGui::PopID();
    if (!type.empty())
    {
        if (placed)
            return object_overview::set_class(s, {placed}, type);
        model_place_set_class(s, type);
        return true;
    }
    return edit && model_row_put(s, placed, *edit);
}
// The Models pane's box: the model with its packages, then its class, rotation, scale, skin and keys. It edits the model
// being placed, and the same model once it is placed and selected.
void model_place_settings(State &s, ID3D11Device *device)
{
    const Entity *placed = nullptr;
    if (!placing(s) && s.editor.selection().size() == 1)
        if (const auto *e = find_entity(s, s.editor.selection().front()); e && object_overview::model_entity(*e))
            placed = e;
    const Entity entity = placed ? *placed : model_entity(s, model_place_path(s), {}, false);
    const auto &t = ui::tok();
    ImGui::PushStyleColor(ImGuiCol_ChildBg, t.raised);
    ImGui::PushStyleColor(ImGuiCol_Border, t.accent);
    const bool shown = ImGui::BeginChild("model-placement", {0, 0},
                                         ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY |
                                             ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleColor(2);
    if (shown)
    {
        if (const auto path = entity.property("model"); !path.empty())
        {
            inspector_pickers::model_card(path, placed ? "Selected object" : "Next model", device);
            inspector_pickers::package_rows(path);
        }
        if (ui::section_header("Model settings"))
            model_rows(s, placed, entity, true, device);
    }
    ImGui::EndChild();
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
    else if (std::string picked; !object_overview::model_entity(e) && // a model's rows are drawn above, with its class
                                 model_choice(s, "prop-model-" + std::to_string(e.id), path, picked, device))
        return prop_commit(s, e, "model", picked);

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
        // The model has its picker above; other keys that name an asset or entity get theirs here.
        bool picker = false;
        bool edit = key != "model" &&
                    inspector_pickers::value_field(s, std::to_string(e.id) + "-" + std::to_string(i), classname, key,
                                                   value, device, picker);
        if (!picker)
        {
            ImGui::SetNextItemWidth(-1);
            edit = ImGui::InputText("##field", &value, ImGuiInputTextFlags_EnterReturnsTrue);
        }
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
