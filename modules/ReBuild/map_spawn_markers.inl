// Included beside map_editor_place.inl inside the editor's anonymous namespace.
// Cursor hologram placement (map_editor_placement.inl).
void arm_entity_placement(State &s, Entity e);
bool begin_staged_placement(State &s, const std::function<bool(Editor &, std::string &)> &place, std::string &message,
                            std::vector<std::string> point_keys);
#include "map_spawn_controls.inl"
void draw_spawn_markers(State &s, ID3D11Device *device)
{
    namespace markers = map::spawn_markers;
    namespace presets = map::spawn_presets;
    if (!ui::section_header("Spawns and game mode markers", -1, false))
        return;
    ImGui::PushID("spawn-markers");
    auto &draft = s.spawn_marker;
    auto &point = draft.point;
    const auto &entities = s.editor.document().entities;
    const auto &spawn_profile = markers::profile();
    const float line = ImGui::GetContentRegionAvail().x;
    auto text = [](const std::string &words) {
        if (!words.empty())
            ImGui::TextWrapped("%s", words.c_str());
    };

    // What the open pane can place: scripted markers, then every spawn and point class.
    const auto &scripted = spawn_profile.scripted;
    const auto &tower = spawn_profile.tower;
    if (ui::section_header("Ready-made markers", int(scripted.size()) + 1, true))
    {
        const auto tower_about = "Needs " + place_number(presets::tower_height()) + " units of free height";
        int clicked_tile = -1;
        place_ui::grid(
            "scripted", 2, scripted.size() + 1,
            [&](std::size_t i) {
                return i ? place_ui::GridCell{scripted[i - 1].first.c_str()}
                         : place_ui::GridCell{"Jump Tower", tower_about.c_str()};
            },
            [](std::size_t) { return false; },
            [&](std::size_t i, ImVec2 lo, ImVec2 hi) {
                Entity shown;
                shown.properties = i ? scripted[i - 1].second : tower.base;
                const auto model = shown.property("model");
                if (model.empty() || !place_ui::model_picture(device, model, lo, hi, 0, false))
                    place_ui::class_picture(device, shown.property("classname"), lo, hi);
            },
            [&](std::size_t i, bool clicked) {
                if (clicked)
                    clicked_tile = int(i);
            });
        // Built around the world origin; the hologram carries it to the cursor.
        if (clicked_tile == 0)
            // The cable's rest points are payload points like the origins, so they follow the placement.
            begin_staged_placement(
                s, [](Editor &scratch, std::string &error) { return presets::place_tower(scratch, {}, error); },
                draft.message, presets::tower_point_keys());
        else if (clicked_tile > 0)
        {
            const auto &[label, fields] = scripted[std::size_t(clicked_tile - 1)];
            if (spawn_profile.companions.contains(label))
                begin_staged_placement(
                    s,
                    [label = label](Editor &scratch, std::string &error) {
                        return presets::place_scripted(scratch, label, {}, error);
                    },
                    draft.message, {});
            else
            {
                Entity fresh{};
                fresh.properties = fields;
                arm_entity_placement(s, std::move(fresh));
                draft.message.clear();
            }
        }
    }
    static const auto groups = group_entity_classes({spawn_profile.classes.begin(), spawn_profile.classes.end()});
    for (const auto &group : groups)
    {
        if (!ui::section_header(group.title.c_str(), int(group.rows.size()), false))
            continue;
        std::string picked;
        std::vector<std::string> about;
        for (const auto &row : group.rows)
            about.push_back(place_ui::class_line(row.classname));
        place_ui::grid(
            group.title.c_str(), 2, group.rows.size(),
            [&](std::size_t i) { return place_ui::GridCell{group.rows[i].label.c_str(), about[i].c_str()}; },
            [&](std::size_t i) {
                return placing(s) && s.place.entity_keys && s.place.entities.size() == 1 &&
                       s.place.entities.front().property("classname") == group.rows[i].classname;
            },
            [&](std::size_t i, ImVec2 lo, ImVec2 hi) {
                place_ui::class_picture(device, group.rows[i].classname, lo, hi);
            },
            [&](std::size_t i, bool clicked) {
                if (clicked)
                    picked = group.rows[i].classname;
            });
        if (!picked.empty())
        {
            Entity fresh{};
            fresh.set_property("classname", picked);
            arm_entity_placement(s, std::move(fresh));
            draft.message.clear();
        }
    }

    // The point that is edited: the one on the cursor, else the one selected in the map.
    const bool next = placing(s) && s.place.entity_keys && s.place.entities.size() == 1 &&
                      markers::candidate(s.place.entities.front());
    if (!next)
    {
        const auto &selection = s.editor.selection();
        const auto it = std::find_if(entities.begin(), entities.end(), [&](const Entity &e) {
            return selection.size() == 1 && e.id == selection.front() && markers::candidate(e);
        });
        if (it == entities.end())
            point = {};
        else if (it->id != point.id || draft.revision != s.editor.revision())
        {
            point = *it;
            draft.revision = s.editor.revision();
            draft.new_key.clear();
        }
    }
    if (ui::section_header("Find and check", -1, false))
    {
        ImGui::SetNextItemWidth(-1);
        if (ImGui::InputTextWithHint("##find", "Search the points of this map", &draft.filter))
            draft.cursor = 0;
        if (studio_button("find-next", "Select next match", SI::None, SS::Tool, false, line))
        {
            draft.message = "No point of this map matches.";
            for (std::size_t n = 0; n < entities.size(); ++n)
            {
                const auto index = (draft.cursor + n) % entities.size();
                const auto &e = entities[index];
                if (!markers::candidate(e))
                    continue;
                if (!draft.filter.empty() && std::none_of(e.properties.begin(), e.properties.end(), [&](const auto &kv) {
                        return ImStristr(kv.first.c_str(), nullptr, draft.filter.c_str(), nullptr) ||
                               ImStristr(kv.second.c_str(), nullptr, draft.filter.c_str(), nullptr);
                    }))
                    continue;
                end_placement(s);
                draft.cursor = index + 1;
                draft.message.clear();
                s.editor.select(e.id);
                changed(s);
                break;
            }
        }
        const auto &playlists = spawn_controls::playlists();
        static const spawn_controls::Playlist unspecified{};
        if (draft.playlist < 0 || draft.playlist >= int(playlists.size()))
            draft.playlist = 0;
        const auto &playlist = playlists.empty() ? unspecified : playlists[std::size_t(draft.playlist)];
        rsr::ui::section_title("Playlist to check for");
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##playlist", playlist.name.c_str()))
        {
            for (int i = 0; i < int(playlists.size()); ++i)
                if (ImGui::Selectable(playlists[std::size_t(i)].name.c_str(), i == draft.playlist))
                    draft.playlist = i;
            ImGui::EndCombo();
        }
        text(spawn_controls::audit(s, playlist));
        if (next || point.id)
            spawn_controls::compatibility(next ? s.place.entities.front() : point, playlist);
    }

    if (next || point.id)
    {
        Entity copy = next ? s.place.entities.front() : Entity{};
        Entity &edited = next ? copy : point;
        const auto name = edited.property("classname");
        const auto title = (next ? "Next: " : "Selected: ") + entity_class_words(name);
        rsr::ui::section_title(title.c_str());
        ImGui::SetItemTooltip("%s", name.c_str());
        if (markers::has_prefix(name, spawn_profile.graph_prefixes))
            text("NPCs use this point to move. Build the map again after you move it.");
        bool edit = false;
        // Properties already shows the fields of the point on the cursor.
        if (!next || !place_ui::details_shown(s))
            edit |= next_entity_rows(s, edited, device, true);
        edit |= spawn_controls::game_modes(edited);
        if (!next)
        {
            edit |= place_ui::output_rows(edited);
            edit |= spawn_controls::more_fields(edited, draft.new_key, draft.message);
        }
        text(markers::team_warning(edited));
        const auto issue = markers::validate(edited);
        text(issue);
        if (edit)
            draft.message.clear();
        if (next && edit && issue.empty())
            update_placement(s, {}, {std::move(copy)});
        if (!next)
        {
            const auto *placed = find_entity(s, point.id);
            const bool same = placed && *placed == point;
            const float half = (line - ui::met().space_xs) * .5f;
            ImGui::BeginDisabled(!issue.empty() || same);
            if (studio_button("apply", "Apply", SI::None, SS::Tool, false, half,
                              same ? "Change a setting first" : "Changes the selected point. Undo takes it back") &&
                markers::commit(s.editor, draft, true))
                changed(s);
            ImGui::EndDisabled();
            ImGui::SameLine(0, ui::met().space_xs);
            ImGui::BeginDisabled(!issue.empty());
            if (studio_button("copy", "Place a copy", SI::None, SS::Tool, false, half,
                              "Click in the map to place it. The copy gets its own name"))
            {
                draft.message = markers::check_links(s.editor.document(), point, false);
                arm_entity_placement(s, point);
            }
            ImGui::EndDisabled();
        }
    }
    text(draft.message);
    ImGui::PopID();
}
