// Included in the map editor anonymous namespace.
namespace spawn_controls
{
// Playlists, mode flags, audit roles and marker notes come from
// foundation/profiles/rebuild/spawn-markers.json. No runtime overrides or map rotation are inferred.
using Playlist = map::spawn_markers::Playlist;
inline const std::vector<Playlist> &playlists()
{
    return map::spawn_markers::profile().playlists;
}

// What the players of a playlist find in this map. A build can still add spawns of its own.
std::string audit(const State &s, const Playlist &playlist)
{
    static std::uint64_t revision = ~std::uint64_t{};
    static std::string of, result;
    if (revision == s.editor.revision() && of == playlist.name)
        return result;
    revision = s.editor.revision();
    of = playlist.name;
    const auto &p = map::spawn_markers::profile();
    const auto &entities = s.editor.document().entities;
    auto count = [&](std::string_view role) {
        const auto r = p.roles.find(role);
        return r == p.roles.end() ? std::size_t{}
                                  : std::size_t(std::count_if(entities.begin(), entities.end(),
                                                              [&](const Entity &e) { return r->second(e); }));
    };
    const auto humans = count("humans");
    std::pair<std::size_t, const char *> found{humans, "Human spawns"};
    if (const auto starts = count("starts"))
        found = {starts, "Human starts"};
    if (const auto players = count("players"))
        found = {players, "Player starts"};
    result = found.first ? "Players start at: " + std::string(found.second) + " (" + std::to_string(found.first) + ")."
                         : "Players have no start. Place a Player start or a Human spawn.";
    if (found.first && !humans)
        result += "\nNo Human spawns. A playlist that picks random spawns needs them.";
    auto off = [&](const char *role, const char *flag, const char *what) {
        if (const auto n = count(role); n && p.has_flag(playlist, flag))
            result += "\n" + playlist.name + what + std::to_string(n) + ").";
    };
    off("ticks", "ticks_disabled", " has loot ticks off. Loot tick points that do nothing (");
    off("chambers", "removes_chambers", " removes respawn chambers (");
    off("bins", "bin_loot_disabled", " puts no loot in loot bins (");
    return result;
}

void compatibility(const Entity &point, const Playlist &playlist)
{
    const auto &p = map::spawn_markers::profile();
    if (!playlist.mode.empty() && !p.mode_note.empty())
    {
        auto note = p.mode_note;
        if (const auto at = note.find("{mode}"); at != std::string::npos)
            note.replace(at, 6, playlist.mode);
        ImGui::TextWrapped("%s", note.c_str());
    }
    const auto name = point.property("classname");
    const auto rule = std::find_if(p.notes.begin(), p.notes.end(), [&](const auto &n) { return n.match(point); });
    if (rule == p.notes.end())
    {
        if (!p.notes_fallback.empty())
            ImGui::TextWrapped("%s", p.notes_fallback.c_str());
    }
    else
        for (const auto &line : rule->lines)
        {
            if (!line.classname.empty() && name != line.classname)
                continue;
            if (!line.classname_not.empty() && name == line.classname_not)
                continue;
            if (!line.flag.empty() && !p.has_flag(playlist, line.flag))
                continue;
            ImGui::TextWrapped("%s", line.text.c_str());
            if (line.stop)
                break;
        }
    for (const auto &[prefix, text] : p.key_prefix_notes)
        if (std::any_of(point.properties.begin(), point.properties.end(),
                        [&](const auto &row) { return row.first.starts_with(prefix); }))
            ImGui::TextWrapped("%s", text.c_str());
}

// Which game modes keep the point: the gamemode_ keys, named in the profile.
bool game_modes(Entity &e)
{
    const auto &p = map::spawn_markers::profile();
    std::size_t set = 0;
    for (const auto &mode : p.gamemode_flags)
        set += !e.property(mode.key).empty();
    if (!ui::section_header("Game modes", int(set), false))
        return false;
    bool edited = false;
    for (const auto &mode : p.gamemode_flags)
    {
        const char *names[] = {"Not set", "On", "Off"};
        const auto now = e.property(mode.key);
        const int at = now.empty() ? 0 : now == "0" ? 2 : 1;
        ImGui::PushID(mode.key.c_str());
        ImGui::TextUnformatted(mode.label.c_str());
        ImGui::SetItemTooltip("%s", mode.key.c_str());
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##mode", names[at]))
        {
            for (int i = 0; i < 3; ++i)
                if (ImGui::Selectable(names[i], i == at) && i != at)
                {
                    std::erase_if(e.properties, [&](const auto &kv) { return kv.first == mode.key; });
                    if (i)
                        e.set_property(mode.key, i == 1 ? "1" : "0");
                    edited = true;
                }
            ImGui::EndCombo();
        }
        ImGui::PopID();
    }
    return edited;
}

// Fields the rows of the class do not offer: another link, script fields of the profile, or any key by name.
bool more_fields(Entity &e, std::string &typed, std::string &message)
{
    if (!ui::section_header("Add a field", -1, false))
        return false;
    bool edited = false;
    auto add = [&](const std::string &key) {
        const auto &rows = e.properties;
        if (std::any_of(rows.begin(), rows.end(),
                        [&](const auto &kv) { return ImStricmp(kv.first.c_str(), key.c_str()) == 0; }))
        {
            message = key + " is already in the list above.";
            return;
        }
        e.properties.emplace_back(key, std::string{});
        message.clear();
        edited = true;
    };
    std::vector<std::string> offered{"editorclass"};
    if (const auto prefix = std::string(map::rb_entity_semantics_s3().link.prefix); !prefix.empty())
    {
        std::size_t n = 0;
        while (std::any_of(e.properties.begin(), e.properties.end(),
                           [&](const auto &kv) { return kv.first == prefix + std::to_string(n); }))
            ++n;
        offered.push_back(prefix + std::to_string(n));
    }
    for (const auto &[match, extra] : map::spawn_markers::profile().extra_keys)
        if (match(e))
            offered.insert(offered.end(), extra.begin(), extra.end());
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##fields", "Choose a field"))
    {
        for (const auto &key : offered)
            if (std::none_of(e.properties.begin(), e.properties.end(), [&](const auto &kv) { return kv.first == key; }) &&
                ImGui::Selectable(key.c_str()))
                add(key);
        ImGui::EndCombo();
    }
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##new-key", "Or type its name", &typed);
    ImGui::BeginDisabled(typed.empty());
    if (studio_button("add-field", "Add", SI::None, SS::Tool, false, ImGui::GetContentRegionAvail().x,
                      typed.empty() ? "Type the name of the field first" : "Its value goes in the list above"))
    {
        add(typed);
        if (edited)
            typed.clear();
    }
    ImGui::EndDisabled();
    return edited;
}
} // namespace spawn_controls
