// NPCs and cover, Triggers: gameplay entity tools on the shared tool kit.
// Classes, keys, outputs and inputs come from the S3 entity schema. A tile group holds every
// schema class built on the engine base types listed for it. Links are GUID/targetname keys
// generated on click; the viewport draws every link and offers radius and volume handles.
namespace gameplay_tools
{

// ------------------------------------------------------------------ panel pieces
// Model a class's tile shows: the same rule the placement hologram uses (placement::class_model), so a tile and the
// hologram it arms show one model.
inline const std::string &class_model(std::string_view classname)
{
    return placement::class_model(classname);
}
// Why a model tile shows its icon, in plain words; empty while the model loads or once it is drawn. A model no loaded
// package holds is drawn from the installed package the shared asset index of the game names (tk::model_for_preview).
// A class the game's data names no model for (triggers, markers) has nothing missing: its tile shows its own icon. Nor
// does a class whose named models neither the loaded catalog nor any installed package holds (the install ships none):
// note then says so for the tooltip. Only a model that exists but cannot be read, or unreadable game data, is a failure.
inline std::string model_missing(const std::string &model, std::string &note)
{
    if (model.empty())
    {
        const auto data = rsr::map::npc_game_data();
        return data && !data->error.empty() ? "No model: " + data->error : std::string{};
    }
    auto why = tk::model_for_preview_problem(model, rsr::map::npc_asset_package);
    if (!why.empty() && rsr::map::npc_asset_package(model).empty() &&
        map_assets_status(model, MapAssetKind::Model).blocker.empty())
    {
        note = "The game names " + tk::leaf(model) + "; no installed package holds it.";
        why.clear();
    }
    return why;
}
template <class Enabled>
bool tiles(const Group &g, const std::string &filter, std::string &armed, bool toggle, ID3D11Device *device,
           Enabled &&enabled)
{
    std::vector<const Entry *> shown;
    for (const auto &e : g.entries)
        if (tk::contains_ci(e.caption, filter) || tk::contains_ci(e.classname, filter) ||
            tk::contains_ci(e.about, filter))
            shown.push_back(&e);
    if (shown.empty())
        return false;
    std::stable_partition(shown.begin(), shown.end(), [&](const Entry *e) { return enabled(e->classname); });
    ImGui::PushID(g.spec->label);
    bool picked = false;
    const bool open = panel_ui::group(g.spec->label);
    tk::tip(g.spec->about);
    if (open)
    {
        const float edge = tk::tile_edge();
        const int columns = tk::tile_columns(edge);
        int column = 0;
        for (const auto *e : shown)
        {
            if (column++ % columns)
                ImGui::SameLine();
            ImGui::PushID(e->classname.data(), e->classname.data() + e->classname.size());
            ID3D11ShaderResourceView *preview = nullptr;
            const auto placed = tools().models.find(std::string(e->classname));
            const std::string &model = placed != tools().models.end() ? placed->second : class_model(e->classname);
            const auto shown = model.empty() ? nullptr : tk::model_for_preview(model, rsr::map::npc_asset_package);
            if (shown)
                preview = tk::model_thumbnail(device, shown, tk::tile_image_edge(edge));
            // No image and a reason (the model or the game data is unreadable): the tile shows the failure.
            std::string note;
            const auto why = preview ? std::string{} : model_missing(model, note);
            const bool on = enabled(e->classname);
            ImGui::BeginDisabled(!on);
            if (tk::image_tile("tile", ImTextureRef(reinterpret_cast<ImTextureID>(preview)), preview != nullptr,
                               e->caption.c_str(), armed == e->classname, edge, e->icon, e->slash,
                               tk::tile_caption_lines, !why.empty(), [&](float big) {
                                   return ImTextureRef(
                                       reinterpret_cast<ImTextureID>(tk::model_thumbnail(device, shown, big)));
                               }))
            {
                armed = toggle && armed == e->classname ? std::string{} : std::string(e->classname);
                picked = true;
            }
            ImGui::EndDisabled();
            if (!why.empty() || !note.empty())
                tk::tip((e->about + "\n" + (why.empty() ? note : why)).c_str());
            else
                tk::tip(e->about.c_str());
            ImGui::PopID();
        }
    }
    ImGui::PopID();
    return picked;
}
// Engine keys of the selected entity, edited as text (Advanced only).
inline bool boolean_key(std::string_view classname, std::string_view key)
{
    for (const auto *row : rb_class_key_rows_s3(classname, key))
        if (row->toggle || row->type == S3FieldType::Boolean)
            return true;
    if (const auto *schema = rb_find_entity_s3(classname))
        for (const auto &field : schema->fields)
            if (field.is_key() && field.name == key)
                return rb_field_type_s3(field) == S3FieldType::Boolean;
    return false;
}
inline void engine_keys(State &s, ObjectId id, bool can_edit)
{
    auto &t = tools();
    const auto *e = entity(s.editor.document(), id);
    if (!e)
        return;
    if (t.keys_entity != id || t.keys_revision != s.editor.revision())
    {
        t.keys.clear();
        t.keys_entity = id;
        t.keys_revision = s.editor.revision();
    }
    const auto keys = fields_of(e->property("classname"), &S3EntityField::is_key);
    ImGui::BeginDisabled(!can_edit);
    for (const auto key : keys)
    {
        const std::string name(key);
        auto &text = t.keys.try_emplace(name, e->property(name)).first->second;
        const auto classname = e->property("classname");
        kit::prop_label(name.c_str());
        ImGui::SetNextItemWidth(-FLT_MIN);
        bool picker = false, done = false;
        if (boolean_key(classname, name))
        {
            const char *names[] = {"Default", "On", "Off"};
            const int at = text.empty() ? 0 : text == "0" ? 2 : 1;
            if (ImGui::BeginCombo(("##key-" + name).c_str(), names[at]))
            {
                for (int i = 0; i < 3; ++i)
                    if (ImGui::Selectable(names[i], i == at) && i != at)
                    {
                        text = i == 0 ? "" : i == 1 ? "1" : "0";
                        done = true;
                    }
                ImGui::EndCombo();
            }
        }
        else
        {
            // The kind follows the stored value, so a field does not turn into a picker while it is typed in.
            auto value = e->property(name);
            done = inspector_pickers::value_field(s, std::to_string(id), classname, name, value, tk::panel_device(),
                                                  picker);
            if (picker)
                text = value;
            else
            {
                ImGui::InputText(("##key-" + name).c_str(), &text);
                done = ImGui::IsItemDeactivatedAfterEdit();
            }
        }
        if (done)
        {
            const auto value = text;
            edit(s, [&](Document &d) {
                auto *x = entity(d, id);
                if (!x || x->property(name) == value)
                    return false;
                if (value.empty())
                    std::erase_if(x->properties, [&](const auto &p) { return p.first == name; });
                else
                    x->set_property(name, value);
                return true;
            });
            break;
        }
    }
    ImGui::EndDisabled();
}
inline void start_pick(State &s, Pick pick, ObjectId source, bool add, std::size_t index)
{
    auto &t = tools();
    t.pick = pick;
    t.pick_source = source;
    t.pick_new = add;
    t.pick_output = index;
    s.status = "Click the entity to link to. Esc cancels.";
}
inline bool picking(Pick pick, bool add, std::size_t index)
{
    const auto &t = tools();
    return t.pick == pick && t.pick_new == add && (add || t.pick_output == index);
}
inline void links_list(State &s, ObjectId id, bool can_edit)
{
    const auto *e = entity(s.editor.document(), id);
    if (!e)
        return;
    struct Row
    {
        std::string key;
        ObjectId target{};
        std::string label;
    };
    std::vector<Row> rows;
    for (const auto &[k, v] : e->properties)
    {
        if (v.empty() || (k != "target" && !k.starts_with("link_to_guid_")))
            continue;
        Row row{k, {}, v};
        for (const auto &n : tools().nodes)
            if (n.id != id && (k == "target" ? n.name == v : n.guid == v))
            {
                row.target = n.id;
                row.label = caption(n);
                break;
            }
        rows.push_back(std::move(row));
    }
    const bool open = panel_ui::group("Links");
    tk::tip("Entities this one points to");
    if (!open)
        return;
    std::string remove;
    for (const auto &row : rows)
    {
        ImGui::PushID(row.key.c_str());
        if (ImGui::Selectable(
                row.label.c_str(), false, ImGuiSelectableFlags_AllowOverlap,
                {ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() - ImGui::GetStyle().ItemSpacing.x, 0}) &&
            row.target)
            select(s, row.target);
        tk::tip(row.target ? "Select it" : "Not found in the map");
        ImGui::SameLine();
        ImGui::BeginDisabled(!can_edit);
        if (kit::icon_button("##unlink", kit::Icon::Close, "Remove link"))
            remove = row.key;
        ImGui::EndDisabled();
        ImGui::PopID();
    }
    ImGui::BeginDisabled(!can_edit);
    const bool armed = picking(Pick::Link, true, 0) && tools().pick_source == id;
    if (kit::icon_button("##link", kit::Icon::Link, "Click another entity in the viewport to link to it", armed))
        start_pick(s, Pick::Link, id, true, 0);
    ImGui::SameLine();
    ImGui::TextUnformatted(armed ? "Click the target" : "Link");
    ImGui::EndDisabled();
    if (!remove.empty())
        edit(s, [&](Document &d) {
            auto *x = entity(d, id);
            if (!x)
                return false;
            std::erase_if(x->properties, [&](const auto &p) { return p.first == remove; });
            return true;
        });
}
inline void outputs_list(State &s, ObjectId id, bool can_edit)
{
    const auto *e = entity(s.editor.document(), id);
    if (!e)
        return;
    const auto cls = e->property("classname");
    const auto events = fields_of(cls, &S3EntityField::is_output);
    if (events.empty())
        return;
    struct Row
    {
        std::string key;
        Connection c;
        std::vector<std::string_view> inputs;
    };
    std::vector<Row> rows;
    for (const auto &[k, v] : e->properties)
        if (rb_is_output_s3(cls, k))
        {
            Row row{k, parse(v), {}};
            for (const auto &n : tools().nodes)
                if (!row.c.target.empty() && n.name == row.c.target)
                {
                    row.inputs = fields_of(n.classname, &S3EntityField::is_input);
                    break;
                }
            rows.push_back(std::move(row));
        }
    const bool open = panel_ui::group("Outputs");
    tk::tip("What this entity does to others when something happens");
    if (!open)
        return;
    auto &t = tools();
    if (t.outputs_entity != id || t.outputs_revision != s.editor.revision() || t.outputs.size() != rows.size())
    {
        t.outputs_entity = id;
        t.outputs_revision = s.editor.revision();
        t.outputs.clear();
        for (const auto &row : rows)
            t.outputs.push_back({parse_number(row.c.delay, 0), row.c.parameter,
                                 std::uint32_t(std::clamp(parse_number(row.c.count, 1), 1.,
                                                          double(std::numeric_limits<std::uint32_t>::max())))});
    }
    ImGui::BeginDisabled(!can_edit);
    std::optional<std::size_t> remove;
    std::optional<std::pair<std::size_t, Row>> update;
    for (std::size_t i = 0; i < rows.size(); ++i)
    {
        auto row = rows[i];
        bool dirty = false;
        ImGui::PushID(int(i));
        kit::prop_label("When");
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() -
                                ImGui::GetStyle().ItemSpacing.x);
        if (ImGui::BeginCombo("##event", words(row.key).c_str()))
        {
            for (const auto ev : events)
                if (ImGui::Selectable(words(ev).c_str(), ev == row.key) && ev != row.key)
                {
                    row.key = std::string(ev);
                    dirty = true;
                }
            ImGui::EndCombo();
        }
        tk::tip("The event that fires this output");
        ImGui::SameLine();
        if (kit::icon_button("##remove", kit::Icon::Trash, "Remove output"))
            remove = i;
        kit::prop_label("Target");
        const bool waiting = picking(Pick::Output, false, i) && tools().pick_source == id;
        if (ImGui::Button(waiting                ? "Click an entity"
                          : row.c.target.empty() ? "Pick target"
                                                 : row.c.target.c_str(),
                          {-FLT_MIN, 0}))
            start_pick(s, Pick::Output, id, false, i);
        tk::tip("Click, then click the target entity in the viewport");
        kit::prop_label("Action");
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::BeginDisabled(row.inputs.empty());
        if (ImGui::BeginCombo("##input", row.c.input.empty() ? "Choose" : words(row.c.input).c_str()))
        {
            for (const auto in : row.inputs)
                if (ImGui::Selectable(words(in).c_str(), in == row.c.input) && in != row.c.input)
                {
                    row.c.input = std::string(in);
                    dirty = true;
                }
            ImGui::EndCombo();
        }
        ImGui::EndDisabled();
        tk::tip("What the target does");
        if (tk::advanced("output", "Timing and count"))
        {
            auto &buffer = t.outputs[i];
            tk::value("Delay (s)", "##delay", buffer.delay, .05, 0, 86400, "%.2f", "Wait before the action");
            if (ImGui::IsItemDeactivatedAfterEdit())
            {
                row.c.delay = number_text(buffer.delay);
                dirty = true;
            }
            kit::prop_label("Parameter");
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::InputText("##parameter", &buffer.parameter);
            tk::tip("Value passed to the action");
            if (ImGui::IsItemDeactivatedAfterEdit())
            {
                row.c.parameter = buffer.parameter;
                std::erase(row.c.parameter, ',');
                dirty = true;
            }
            bool always = parse_number(row.c.count, -1) < 0;
            if (tk::toggle("Every time", always, "Fire on every event; off limits the count"))
            {
                row.c.count = always ? "-1" : std::to_string(buffer.times);
                dirty = true;
            }
            if (!always)
            {
                tk::count("Times", "##times", buffer.times, .1f, 1, std::numeric_limits<std::uint32_t>::max(),
                          "How many times it fires");
                if (ImGui::IsItemDeactivatedAfterEdit())
                {
                    row.c.count = std::to_string(buffer.times);
                    dirty = true;
                }
            }
        }
        ImGui::Separator();
        ImGui::PopID();
        if (dirty && !update)
            update.emplace(i, std::move(row));
    }
    const bool adding = picking(Pick::Output, true, 0) && tools().pick_source == id;
    if (kit::icon_button("##add-output", kit::Icon::Plus, "Click, then click the entity to trigger", adding))
        start_pick(s, Pick::Output, id, true, 0);
    ImGui::SameLine();
    ImGui::TextUnformatted(adding ? "Click the target" : "Add output");
    ImGui::EndDisabled();
    if (remove)
        edit_output(s, id, *remove, [&](Document &, Entity &x, auto it) {
            x.properties.erase(it);
            return true;
        });
    else if (update)
        edit_output(s, id, update->first, [&](Document &, Entity &, auto it) {
            auto next = join(update->second.c);
            if (it->first == update->second.key && it->second == next)
                return false;
            it->first = update->second.key;
            it->second = std::move(next);
            return true;
        });
}

// ------------------------------------------------------------------ panels
// What a new trigger of the class starts with; empty for every other class.
inline std::map<std::string, std::string> trigger_start_values(const std::string &classname)
{
    TriggerDraft draft;
    std::string error;
    set_trigger_draft_class(draft, classname, error);
    return error.empty() && draft.classname == classname ? std::move(draft.properties)
                                                         : std::map<std::string, std::string>{};
}
// Keys of the armed class before it is placed. Another class starts from its own defaults.
inline void next_settings(State &s, const char *title, const std::string &armed, Entity &settings, bool turns,
                          bool can_edit)
{
    if (armed.empty())
        return;
    if (settings.property("classname") != armed)
    {
        settings = {};
        settings.set_property("classname", armed);
        for (const auto &[key, value] : trigger_start_values(armed))
            settings.set_property(key, value);
    }
    ImGui::PushID(title);
    if (panel_ui::group(title))
    {
        ImGui::BeginDisabled(!can_edit);
        next_entity_rows(s, settings, tk::panel_device(), turns);
        ImGui::EndDisabled();
    }
    ImGui::PopID();
}
// Every frame of the NPC pane, whichever part is open: the viewport keeps its rings and links.
inline void npc_track(State &s)
{
    tools().npc_frame = ImGui::GetFrameCount();
    refresh(s);
}
// Cover for every wall of the map.
inline void cover_panel(State &s, bool can_edit)
{
    kit::section_title("Cover");
    tk::hint("Adds cover points along the walls of the selected floors, or of every floor when none is selected.");
    if (draw_map_cover_candidate_panel(s.editor, s.cover_candidates, can_edit))
    {
        set_map_compile_ai_graph_enabled(true);
        changed(s);
        rebuild_and_focus(s, false);
    }
}
inline void npc_panel(State &s, ID3D11Device *device, bool can_edit)
{
    auto &t = tools();
    tk::hint("Pick a tile, then click in the viewport. Esc stops placing.");
    tk::presets("npcs");
    next_settings(s, "Settings of the next one", t.npc_armed, t.npc_settings, true, can_edit);
    if (const auto id = selected_entity(s); id && node(id))
    {
        const auto *n = node(id);
        const Entry *entry = find_entry(npc_tiles(), n->classname);
        kit::section_title(caption(*n).c_str());
        if (entry)
            tk::tip(entry->about.c_str());
        auto &radii = const_cast<std::vector<RadiusKey> &>(radius_keys(s, id));
        ImGui::BeginDisabled(!can_edit);
        for (auto &r : radii)
        {
            tk::value(words(r.name).c_str(), ("##" + r.name).c_str(), r.value, std::max(1., double(s.grid)) * .25, 0,
                      tool_extent(s), "%.0f u", "Drag the ring handle in the viewport");
            if (ImGui::IsItemDeactivatedAfterEdit())
                set_key(s, id, r.name, number_text(r.value));
        }
        ImGui::EndDisabled();
        links_list(s, id, can_edit);
        draw_ai_senses_panel(s, id);
        ImGui::PushID("npc-keys");
        const bool more = kit::section_header("More settings", -1, false);
        ImGui::PopID();
        if (more)
            engine_keys(s, id, can_edit);
    }
    // What can be placed comes last, under every setting.
    tk::search("##npc-search", t.npc_search, "Search NPCs and points");
    ImGui::BeginDisabled(!can_edit);
    for (const auto &g : npc_tiles())
        if (tiles(g, t.npc_search, t.npc_armed, true, device, [](std::string_view) { return true; }))
        {
            t.npc_graph = g.spec->ai_graph;
            t.pick = Pick::None;
        }
    ImGui::EndDisabled();
}
inline void trigger_panel(State &s, bool can_edit)
{
    auto &t = tools();
    t.trigger_frame = ImGui::GetFrameCount();
    s.trigger_preview = false;
    refresh(s);
    const auto id = selected_entity(s);
    const Node *selected = id ? node(id) : nullptr;
    const bool trigger = selected && find_entry(trigger_tiles(), selected->classname);
    static ObjectId synced{};
    if (trigger && synced != id)
        t.trigger_armed = selected->classname;
    synced = id;
    // Placement arms only from an explicit tile pick or a selected trigger; showing the panel must not arm a default
    // class and claim viewport clicks.
    if (!t.trigger_armed.empty() && !trigger_placeable(t.trigger_armed))
        t.trigger_armed.clear();
    tk::hint("Pick a type, then drag in the viewport to draw a trigger.");
    tk::presets("triggers");
    // What the armed type does; the tiles explain the others on hover.
    if (const Entry *shown = find_entry(trigger_tiles(), t.trigger_armed); shown && shown->described)
        ImGui::TextWrapped("%s", shown->about.c_str());
    tk::value("Height (u)", "##trigger-height", t.trigger_height, std::max(1., double(s.grid)) * .25, 1, tool_extent(s),
              "%.0f", "Height of new triggers");
    if (selected)
    {
        kit::section_title(caption(*selected).c_str());
        if (const auto *e = find_entry(trigger_tiles(), selected->classname))
            tk::tip(e->about.c_str());
        outputs_list(s, id, can_edit);
        if (panel_ui::group("Trigger settings"))
            engine_keys(s, id, can_edit);
    }
    else
        next_settings(s, "Settings of the next trigger", t.trigger_armed, t.trigger_settings, false, can_edit);
    // The types to pick from come last, under every setting.
    tk::search("##trigger-search", t.trigger_search, "Search trigger types");
    ImGui::BeginDisabled(!can_edit);
    for (const auto &g : trigger_tiles())
        if (tiles(g, t.trigger_search, t.trigger_armed, false, tk::panel_device(),
                  [](std::string_view c) { return trigger_placeable(c); }) &&
            trigger && selected->classname != t.trigger_armed)
        {
            const auto from = selected->classname, to = t.trigger_armed;
            edit(s, [&](Document &d) {
                auto *x = entity(d, id);
                if (!x)
                    return false;
                x->set_property("classname", to);
                for (const auto &[key, value] : trigger_start_values(to))
                    if (x->property(key).empty())
                        x->set_property(key, value);
                std::erase_if(x->properties, [&](const auto &p) {
                    return rb_is_output_s3(from, p.first) && !rb_is_output_s3(to, p.first);
                });
                return true;
            });
        }
    ImGui::EndDisabled();
}
}
