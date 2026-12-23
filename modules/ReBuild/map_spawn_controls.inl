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

// Evaluate authored records only. prepare_spawns can add roles at bake time.
std::string audit(const Document &doc, const Playlist &playlist)
{
    const auto &p = map::spawn_markers::profile();
    auto count = [&](std::string_view role) {
        const auto r = p.roles.find(role);
        if (r == p.roles.end())
            return std::size_t{};
        return std::size_t(
            std::count_if(doc.entities.begin(), doc.entities.end(), [&](const Entity &e) { return r->second(e); }));
    };
    const auto players = count("players"), starts = count("starts"), humans = count("humans"),
               chambers = count("chambers"), ticks = count("ticks"), bins = count("bins");
    std::string result = "Authored points before bake. Default onboarding finds ";
    if (players)
        result += std::to_string(players) + " player starts.";
    else if (starts)
        result += std::to_string(starts) + " human starts.";
    else if (humans)
        result += std::to_string(humans) + " human spawns.";
    else
        result += "no start or human fallback.";
    if (!humans)
        result += " No human spawns for random staging.";
    if (ticks && p.has_flag(playlist, "ticks_disabled"))
        result += " Disabled loot tick markers (" + std::to_string(ticks) + ").";
    if (chambers && p.has_flag(playlist, "removes_chambers"))
        result += " Respawn chambers removed (" + std::to_string(chambers) + ").";
    if (bins && p.has_flag(playlist, "bin_loot_disabled"))
        result += " Standard bin loot disabled (" + std::to_string(bins) + ").";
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

void key_menu(map::spawn_markers::Draft &draft)
{
    auto &rows = draft.point.properties;
    const auto *schema = map::rb_find_entity_s3(draft.point.property("classname"));
    if (!schema)
        ImGui::TextWrapped("No S3 class registration in the recovered schema.");
    if (!ImGui::BeginCombo("##fields", "Add S3 key or output"))
        return;
    std::unordered_set<std::string_view> offered;
    auto offer = [&](std::string_view key, const map::S3EntityField *field = nullptr) {
        if (key == "classname" || !offered.insert(key).second)
            return;
        const bool repeat = field && field->is_output() && map::entity_output::event_key(key);
        std::string label(key);
        if (!repeat && std::any_of(rows.begin(), rows.end(),
                                   [&](const auto &kv) { return ImStricmp(kv.first.c_str(), label.c_str()) == 0; }))
            return;
        if (field && field->is_output())
            label += " (output)";
        if (ImGui::Selectable(label.c_str()))
        {
            rows.emplace_back(std::string(key), std::string{});
            draft.message.clear();
        }
        if (field && ImGui::IsItemHovered())
            ImGui::SetTooltip("%s.%s\nS3 type ID %u", std::string(field->declared_by).c_str(),
                              std::string(field->member).c_str(), static_cast<unsigned>(field->type));
    };
    if (schema)
        for (const auto &f : schema->fields)
            if (f.is_key())
                offer(f.name, &f);
    for (auto k : map::rb_entity_special_keys_s3())
        offer(k);
    offer("editorclass");
    std::size_t n = 0;
    std::unordered_set<std::string_view> keys;
    for (const auto &row : rows)
        keys.insert(row.first);
    while (keys.contains("link_to_guid_" + std::to_string(n)))
        ++n;
    const auto link = "link_to_guid_" + std::to_string(n);
    offer(link);
    for (const auto &[match, extra] : map::spawn_markers::profile().extra_keys)
        if (match(draft.point))
            for (const auto &key : extra)
                offer(key);
    ImGui::EndCombo();
}
} // namespace spawn_controls
