// Included in map_audio_entities_ui.cpp after the common field / preview hooks.
void point_properties(MapAudioPanelState &s, const Editor *editor)
{
    using K = AudioFieldKind;
    auto &props = s.draft.properties;
    const auto client_key = audio_client_event_key(s.draft.classname);
    if (!client_key.empty() && point_audio::field(s.draft) != client_key)
    {
        if (ImGui::Button("Use this sound in game"))
        {
            std::string name = value(s.draft, point_audio::field(s.draft));
            value(s.draft, client_key) = std::move(name);
            s.dirty = true;
        }
    }
<<<<<<< origin/main
    if (!ImGui::TreeNode("Sound path along a brush"))
        return;
    // Keep segment keys and ordering as authored. No
    // assumption about numbering, coordinate space or a mandatory suffix.
    edit_field(s, {"parentBrushModel", "Parent brush model (*number)", "", K::Text});
    for (auto &[key, v] : props)
        if (key.starts_with("polyline_segment_"))
=======
    // FUN_1405e19e0: the sound sits at the point of the path nearest to the listener. Coordinates count from the entity.
    std::vector<std::string> unreadable;
    const auto segments = audio_path(props, &unreadable);
    auto points = audio_path_points(segments);
    if (rsr::ui::section_header("Sound path", int(points.empty() ? segments.size() : points.size()), true))
    {
        note("The sound follows the listener along this path. Drag the square handles in the viewport.");
        bool changed = false;
        std::size_t remove = SIZE_MAX, insert = SIZE_MAX;
        for (std::size_t i = 0; i < points.size(); ++i)
>>>>>>> 1dfba1289247efffe35883b7a90aaed2a9743044
        {
            ImGui::PushID(int(i));
            double at[] = {points[i].x, points[i].y, points[i].z};
            const float side = rsr::ui::met().icon_button + ImGui::GetStyle().ItemSpacing.x;
            ImGui::SetNextItemWidth(-side * 2);
            if (ImGui::InputScalarN("##point", ImGuiDataType_Double, at, 3, nullptr, nullptr, "%.6g"))
            {
                points[i] = {at[0], at[1], at[2]};
                changed = true;
            }
            ImGui::SameLine();
            if (rsr::ui::icon_button("##insert", rsr::ui::Icon::Plus, "Add a point after this one"))
                insert = i;
            ImGui::SameLine();
            if (rsr::ui::icon_button("##remove", rsr::ui::Icon::Trash,
                                     points.size() > 2 ? "Remove this point" : "Remove the path"))
                remove = i;
            ImGui::PopID();
        }
        if (insert < points.size())
        {
            // Halfway to the next point, or one more step in the direction of the last segment.
            const Vec3 next = insert + 1 < points.size() ? (points[insert] + points[insert + 1]) * .5
                                                         : points[insert] * 2 - points[insert - 1];
            points.insert(points.begin() + std::ptrdiff_t(insert) + 1, next);
            changed = true;
        }
        if (remove < points.size())
        {
            points.erase(points.begin() + std::ptrdiff_t(remove));
            changed = true;
        }
        if (segments.empty() && unreadable.empty() &&
            rsr::ui::secondary_button("Add a sound path", rsr::ui::Icon::Plus, {-FLT_MIN, 0}))
        {
            // As long as the box a new audio entity gets.
            const auto box = default_audio_entity(s.draft.classname, {});
            points = {{0, 0, 0}, {box.maximum.x - box.minimum.x, 0, 0}};
            changed = true;
        }
        if (changed)
        {
            set_audio_path_points(props, points);
            s.dirty = true;
        }
        // Segments that do not join, and text that is no segment, stay as written.
        if (points.empty())
            for (const auto &segment : segments)
                edit_field(s, {segment.key, segment.key, "", K::Text});
        for (const auto &key : unreadable)
        {
            edit_field(s, {key, key, "", K::Text});
            note("Not a path segment. Write it as (x y z) (x y z).");
        }
        edit_field(s, {"parentBrushModel", "Moves with brush model (*number)", "", K::Text});
    }
    if (ImGui::TreeNode("Other emitter keys"))
    {
        note("The Season 3 emitter does not read these. They are kept for maps that have them.");
        edit_field(s, {"environment", "Audio environment", "", K::Text, "environment"}, editor);
        edit_field(s, {"isWaveAmbient", "Wave ambient", "0", K::Boolean});
        edit_field(s, {"occlusion_adjustment", "Occlusion adjustment", "0", K::Real});
        ImGui::TreePop();
    }
}

void preview_reference(MapAudioPanelState &s, std::string_view ref, bool client_key)
{
    // One job per slot: replacing a running std::async future would block on it and drop its request.
    if (s.preview_job.valid() || s.bank_job.valid())
    {
        s.status = "A sound is still loading";
        return;
    }
    if (client_key)
        ref = point_audio::client_name(ref);
    auto id = point_audio::sound_id(ref);
    auto local = s.event_ids.find(id);
    const auto *source = &s.script_events;
    auto indexed = source->matches.find(id);
    if (indexed == source->matches.end())
    {
        source = &s.catalog.index;
        indexed = source->matches.find(id);
    }
    s.event_index = SIZE_MAX;
    if (local != s.event_ids.end())
    {
        if (local->second.size() != 1)
        {
            s.status = "Multiple events share this sound ID. Select the event manually.";
            return;
        }
        s.event_index = local->second.front();
        s.event_filter = s.bank->assets[s.event_index].name;
        preview(s, s.event_index);
        return;
    }
    if (indexed == source->matches.end())
    {
        s.status = "Sound event " + std::string(ref) + " is not in the game's sound banks.";
        return;
    }
    s.bank_path = source->banks.at(indexed->second.front());
    s.pending_reference = ref;
    s.bank_job = std::async(std::launch::async, [path = path_utf8(s.bank_path)] {
        return std::make_shared<Package>(open_audio_package(path));
    });
    s.status = "Loading " + s.bank_path;
}

void poll_audio_sources(MapAudioPanelState &s)
{
    if (s.script_job.valid() && s.script_job.wait_for(0s) == std::future_status::ready)
    {
        try
        {
            s.script_events = s.script_job.get();
            s.status = std::to_string(s.script_events.refs.size()) + " script sound candidates.";
        }
        catch (const std::exception &e)
        {
            s.status = e.what();
        }
    }
    if (!s.bank_job.valid() || s.bank_job.wait_for(0s) != std::future_status::ready)
        return;
    auto requested = std::move(s.pending_reference);
    s.pending_reference.clear();
    try
    {
        auto bank = s.bank_job.get();
        decltype(s.event_ids) ids;
        decltype(s.event_indices) indices;
        for (std::size_t i = 0; i < bank->assets.size(); ++i)
            if (bank->assets[i].type == "miles_event")
            {
                indices.push_back(i);
                ids[point_audio::sound_id(bank->assets[i].name)].push_back(i);
            }
        s.bank = std::move(bank);
        s.event_ids = std::move(ids);
        s.event_indices = std::move(indices);
        s.event_index = SIZE_MAX;
        s.status = "Loaded " + std::to_string(s.event_indices.size()) + " Miles events.";
        if (!requested.empty())
        {
            if (s.event_ids.contains(point_audio::sound_id(requested)))
                preview_reference(s, requested, false);
            else
                s.status = "Bank changed since indexing. Scan the game folder again.";
        }
    }
    catch (const std::exception &e)
    {
        s.status = e.what();
    }
}

void point_references(const Editor &editor, MapAudioPanelState &s)
{
    if (!ImGui::TreeNode("Sounds used by game scripts"))
        return;
    ImGui::InputText("Source path", &s.script_path);
    if (ImGui::TreeNode("Referenced sound script"))
    {
        ImGui::InputTextMultiline("##script", &s.sound_script_text, {-1, 110});
        ImGui::TreePop();
    }
    bool busy = s.preview_job.valid() || s.bank_job.valid();
    ImGui::BeginDisabled(s.script_job.valid() || busy);
    if (ImGui::Button("Scan sources and pasted text"))
    {
        s.script_events = {};
        s.script_job = std::async(std::launch::async, [path = s.script_path, text = s.sound_script_text] {
            return sound_script::scan_sources(path_utf8(path), text);
        });
    }
    ImGui::EndDisabled();
    if (s.script_job.valid())
        ImGui::TextDisabled("Scanning sources...");
    auto &found = s.script_events;
    ImGui::TextWrapped("%zu scripts, %zu missing, %zu skipped, %zu unresolved calls", found.files, found.missing,
                       found.skipped, found.unresolved.size());
    if ((!found.errors.empty() || !found.unresolved.empty()) && ImGui::TreeNode("Scan issues and unresolved calls"))
    {
        for (auto &line : found.errors)
            ImGui::TextWrapped("%s", line.c_str());
        for (auto &line : found.unresolved)
            ImGui::TextUnformatted(line.c_str());
        ImGui::TreePop();
    }
    if (s.bank)
        ImGui::TextWrapped("Active bank  %s", path_text(s.bank->path).c_str());
    ImGui::BeginDisabled(busy);
    for (auto &path : found.banks)
    {
        if (ImGui::Button(path_text(path_utf8(path).filename()).c_str()))
        {
            s.bank_path = path;
            s.bank_job = std::async(std::launch::async, [file = path_utf8(path)] {
                return std::make_shared<Package>(open_audio_package(file));
            });
            break;
        }
    }
    ImGui::EndDisabled();
    ImGui::InputText("Find reference", &s.reference_filter);
    auto filter = lower(s.reference_filter);
    struct Reference
    {
        std::string label, name;
        bool client_key;
    };
    static std::vector<Reference> refs;
    static const Editor *owner = nullptr;
    static std::uint64_t revision = 0;
    if (owner != &editor || revision != editor.revision())
    {
        owner = &editor;
        revision = editor.revision();
        refs.clear();
        for (const auto &entity : editor.document().entities)
        {
            const auto cls = entity.property("classname");
            for (const auto &[key, v] : entity.properties)
            {
                if (v.empty())
                    continue;
                auto add = [&](std::string_view name, bool client) {
                    refs.push_back({std::string(name) + "  " + cls + " #" + std::to_string(entity.id) + "  " + key,
                                    std::string(name), client});
                };
                const auto *spec = find_audio_entity(cls);
                if (spec && std::find(spec->event_keys.begin(), spec->event_keys.end(), key) != spec->event_keys.end())
                    add(v, key == audio_client_event_key(cls));
                else if (v.find("Sound") != v.npos && v.find('(') != v.npos)
                {
                    sound_script::Results parsed;
                    sound_script::Scanner{}.scan(v, key, parsed);
                    for (auto &item : parsed.refs)
                        add(item.name, false);
                }
            }
        }
    }
    if (ImGui::BeginListBox("##sound-refs", {-1, 180}))
    {
        auto show = [&](const Reference &ref, int row) {
            ImGui::PushID(row);
            ImGui::BeginDisabled(s.preview_job.valid() || s.bank_job.valid());
            auto id =
                point_audio::sound_id(ref.client_key ? point_audio::client_name(ref.name) : std::string_view(ref.name));
            auto label = ref.label;
            if (auto it = found.matches.find(id); it != found.matches.end())
            {
                for (auto index : it->second)
                    label += "  " + path_text(path_utf8(found.banks[index]).filename());
            }
            else if (s.event_ids.contains(id))
                label += "  Active bank";
            else if (s.bank || !found.banks.empty())
                label += "  No match";
            bool clicked = ImGui::Selectable(label.c_str(), false);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", label.c_str());
            if (clicked)
            {
                s.event_filter = ref.name;
                s.event_index = SIZE_MAX;
                preview_reference(s, ref.name, ref.client_key);
                if (s.bank && s.event_index < s.bank->assets.size())
                    s.event_filter = s.bank->assets[s.event_index].name;
            }
            ImGui::EndDisabled();
            ImGui::PopID();
        };
        // Format paths and resolve bank IDs for visible rows only.
        std::vector<std::size_t> filtered;
        if (!filter.empty())
        {
            for (std::size_t i = 0; i < refs.size(); ++i)
                if (lower(refs[i].label).find(filter) != std::string::npos)
                    filtered.push_back(i);
            for (std::size_t i = 0; i < found.refs.size(); ++i)
                if (lower(found.refs[i].name + "  " + found.refs[i].source).find(filter) != std::string::npos)
                    filtered.push_back(refs.size() + i);
        }
        ImGuiListClipper clip;
        clip.Begin(static_cast<int>(filter.empty() ? refs.size() + found.refs.size() : filtered.size()));
        while (clip.Step())
            for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
            {
                auto index = filter.empty() ? std::size_t(i) : filtered[i];
                if (index < refs.size())
                    show(refs[index], i);
                else
                {
                    const auto &item = found.refs[index - refs.size()];
                    show({item.name + "  " + item.source, item.name, false}, i);
                }
            }
        ImGui::EndListBox();
    }
    ImGui::TreePop();
}

void point_transport(MapAudioPanelState &s)
{
    if (!s.player || (!s.player->playing() && !s.player->paused()))
        return;
    try
    {
        auto &player = *s.player;
        ImGui::TextWrapped("%s  %.2f s", s.preview_name.c_str(), player.position());
        if (ImGui::Button(player.paused() ? "Resume" : "Pause"))
        {
            if (player.paused())
                player.resume();
            else
                player.pause();
        }
        ImGui::SameLine();
        if (ImGui::Button("Stop playback"))
        {
            player.stop();
            s.pending_reference.clear();
            s.discard_preview = s.preview_job.valid();
        }
        bool loop = player.looping();
        if (ImGui::Checkbox("Loop preview", &loop))
            player.looping(loop);
    }
    catch (const std::exception &e)
    {
        s.status = e.what();
    }
}
