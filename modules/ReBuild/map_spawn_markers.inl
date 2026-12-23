// Included beside map_editor_place.inl inside the editor's anonymous namespace.
#include "map_spawn_controls.inl"
// Cursor hologram placement (map_editor_placement.inl).
void arm_entity_placement(State &s, Entity e);
bool begin_staged_placement(State &s, const std::function<bool(Editor &, std::string &)> &place, std::string &message,
                            std::vector<std::string> point_keys);
void draw_spawn_markers(State &s)
{
    namespace markers = map::spawn_markers;
    if (!ImGui::CollapsingHeader("Spawns and gamemode markers"))
        return;
    ImGui::PushID("spawn-markers");
    auto &draft = s.spawn_marker;
    auto &point = draft.point;
    const auto &entities = s.editor.document().entities;
    // New points are placed with the cursor hologram, so a fresh draft is local to the world origin.
    auto ahead = [] {
        return markers::coordinates({});
    };
    auto load = [&](const Entity &e) {
        point = e;
        draft.new_key.clear();
        draft.revision = s.editor.revision();
        draft.message.clear();
    };
    // Picking a new point type arms the cursor hologram at once (click places, Shift keeps placing, Esc cancels);
    // placement::add keeps names and GUIDs unique.
    auto arm = [&](const Entity &e) {
        load(e);
        if (const auto issue = markers::validate(point); !issue.empty())
        {
            draft.message = issue;
            return;
        }
        arm_entity_placement(s, point);
        draft.message = s.status;
    };

    namespace presets = map::spawn_presets;
    const auto &spawn_profile = map::spawn_markers::profile();
    const auto &playlists = spawn_controls::playlists();
    static const spawn_controls::Playlist unspecified{};
    if (draft.playlist < 0 || draft.playlist >= static_cast<int>(playlists.size()))
        draft.playlist = 0;
    const auto &playlist = playlists.empty() ? unspecified : playlists[std::size_t(draft.playlist)];
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##playlist", playlist.name.c_str()))
    {
        for (int i = 0; i < static_cast<int>(playlists.size()); ++i)
            if (ImGui::Selectable(playlists[std::size_t(i)].name.c_str(), i == draft.playlist))
            {
                draft.playlist = i;
                draft.message.clear();
            }
        ImGui::EndCombo();
    }
    ImGui::TextDisabled("Playlist preview (%s)", spawn_profile.playlist_source.c_str());
    if (ImGui::Button("Check placed spawns"))
        draft.message = spawn_controls::audit(s.editor.document(), playlist);
    if (ImGui::Button("Place Jump Tower"))
    {
        // Built around the world origin; the hologram carries it to the cursor. The cable's rest points are payload
        // points like the origins, so they follow the placement.
        auto rest_keys = presets::tower_point_keys();
        begin_staged_placement(
            s, [](Editor &scratch, std::string &error) { return presets::place_tower(scratch, {}, error); },
            draft.message, std::move(rest_keys));
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Click in the viewport to place the tower base. Needs %g units of headroom.",
                          presets::tower_height());
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##scripted", "New scripted marker"))
    {
        for (const auto &[label, fields] : spawn_profile.scripted)
        {
            if (!ImGui::Selectable(label.c_str()))
                continue;
            if (spawn_profile.companions.contains(label))
            {
                begin_staged_placement(
                    s,
                    [label](Editor &scratch, std::string &error) {
                        return presets::place_scripted(scratch, label, {}, error);
                    },
                    draft.message, {});
                continue;
            }
            Entity fresh{};
            fresh.properties = fields;
            fresh.set_property("origin", ahead());
            arm(fresh);
        }
        ImGui::EndCombo();
    }
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##new", "New point"))
    {
        for (const auto &name : spawn_profile.classes)
        {
            if (ImGui::Selectable(name.c_str()))
            {
                Entity fresh{};
                fresh.properties = {{"classname", name}, {"origin", ahead()}};
                arm(fresh);
            }
        }
        ImGui::EndCombo();
    }
    if (ImGui::Button("Load selected point"))
    {
        const auto &selection = s.editor.selection();
        auto it = std::find_if(entities.begin(), entities.end(),
                               [&](const Entity &e) { return selection.size() == 1 && e.id == selection.front(); });
        if (it != entities.end() && markers::candidate(*it))
            load(*it);
        else
            draft.message = "Select 1 spawn, node, target or scripted point.";
    }
    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputTextWithHint("##find", "Search marker keys or values", &draft.filter))
        draft.cursor = 0;
    if (ImGui::Button("Find next in map"))
    {
        draft.message = "No matching source point.";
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
            load(e);
            draft.cursor = index + 1;
            s.editor.select(e.id);
            changed(s);
            break;
        }
    }

    if (!point.properties.empty())
    {
        const auto name = point.property("classname");
        ImGui::TextWrapped("%s", name.c_str());
        if (point.id)
            ImGui::TextDisabled("Source %llu", static_cast<unsigned long long>(point.id));
        spawn_controls::compatibility(point, playlist);
        if (map::spawn_markers::has_prefix(name, spawn_profile.graph_prefixes))
            ImGui::TextWrapped("Check graph bindings and node references before baking.");
        if (point.id)
            ImGui::TextDisabled("Copies get a fresh name and GUID when taken");
        spawn_controls::key_menu(draft);
        auto &rows = point.properties;
        for (std::size_t i = 0; i < rows.size(); ++i)
        {
            auto &[key, value] = rows[i];
            if (key == "classname")
                continue;
            ImGui::PushID(static_cast<int>(i));
            const bool fixed = key == "origin";
            ImGui::TextWrapped("%s", key.c_str());
            bool remove = false;
            if (!fixed)
            {
                remove = ImGui::Button("-", {ImGui::GetFrameHeight(), 0});
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("Remove keyvalue");
                ImGui::SameLine();
            }
            ImGui::SetNextItemWidth(-1);
            if (ImGui::InputTextWithHint("##value", "Value", &value))
                draft.message.clear();
            ImGui::PopID();
            if (remove)
            {
                rows.erase(rows.begin() + static_cast<std::ptrdiff_t>(i));
                draft.message.clear();
                break;
            }
        }
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##new-key", "New key", &draft.new_key);
        if (ImGui::Button("Add keyvalue"))
        {
            if (draft.new_key.empty())
                draft.message = "Enter a key first.";
            else if (std::any_of(rows.begin(), rows.end(), [&](const auto &kv) { return kv.first == draft.new_key; }))
                draft.message = "This key already exists.";
            else
            {
                rows.emplace_back(draft.new_key, std::string{});
                draft.new_key.clear();
                draft.message.clear();
            }
        }
        // Installed Survival Loot Bin preset and mod spawn sidecars.
        // Leave every other flag and any absent keys alone.
        if (ImGui::BeginCombo("##modes", "Add gamemode flag"))
        {
            for (const auto &[flag, value] : spawn_profile.gamemode_flags)
            {
                const bool present =
                    std::any_of(rows.begin(), rows.end(), [&](const auto &kv) { return kv.first == flag; });
                const auto label = flag + " = " + value;
                if (ImGui::Selectable(label.c_str(), present) && !present)
                {
                    rows.emplace_back(flag, value);
                    draft.message.clear();
                }
            }
            ImGui::EndCombo();
        }
        const auto warning = markers::team_warning(point);
        if (!warning.empty())
            ImGui::TextWrapped("%s", warning.c_str());
        const auto issue = markers::validate(point);
        if (!issue.empty())
            ImGui::TextWrapped("%s", issue.c_str());
        if (ImGui::Button("Check copy links"))
        {
            draft.message = markers::check_links(s.editor.document(), point, false);
            if (draft.message.empty())
                draft.message = "No local GUID conflicts found for this copy.";
        }
        ImGui::BeginDisabled(!issue.empty());
        if (point.id && ImGui::Button("Apply to source") && markers::commit(s.editor, draft, true))
            changed(s);
        // A loaded map point places copies through the cursor hologram; new points armed when their type was picked.
        if (point.id && ImGui::Button("Place copy"))
        {
            const auto warning = markers::check_links(s.editor.document(), point, false);
            arm_entity_placement(s, point);
            draft.message = warning.empty() ? s.status : s.status + " " + warning;
        }
        ImGui::EndDisabled();
    }
    if (!draft.message.empty())
        ImGui::TextWrapped("%s", draft.message.c_str());
    ImGui::PopID();
}
