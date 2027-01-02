// Included in map_audio_entities_ui.cpp after the common field / preview hooks.
void client_sound(MapAudioPanelState &s)
{
    const auto client_key = audio_client_event_key(s.draft.classname);
    if (!client_key.empty() && point_audio::field(s.draft) != client_key)
    {
        note("The game does not read the key this sound is written in.");
        if (rsr::ui::secondary_button("Use this sound in game", rsr::ui::Icon::Check, {-FLT_MIN, 0}))
        {
            std::string name = value(s.draft, point_audio::field(s.draft));
            value(s.draft, client_key) = std::move(name);
            s.dirty = true;
        }
    }
}
bool has_sound_path(MapAudioPanelState &s)
{
    std::vector<std::string> unreadable;
    return !audio_path(s.draft.properties, &unreadable).empty() || !unreadable.empty();
}
void sound_path(MapAudioPanelState &s)
{
    using K = AudioFieldKind;
    auto &props = s.draft.properties;
    // The sound sits at the point of the path nearest to the listener. Coordinates count from the entity.
    std::vector<std::string> unreadable;
    const auto segments = audio_path(props, &unreadable);
    auto points = audio_path_points(segments);
    rsr::ui::section_title("Sound path", int(points.empty() ? segments.size() : points.size()));
    {
        note("The sound follows the listener along this path. Drag the square handles in the viewport.");
        bool changed = false;
        std::size_t remove = SIZE_MAX, insert = SIZE_MAX;
        for (std::size_t i = 0; i < points.size(); ++i)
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
        edit_field(s, {"parentBrushModel", "Moves with", "", K::Text, {}, "A brush model of the map, written as *number."});
    }
}
void other_emitter_keys(MapAudioPanelState &s, const Editor *editor)
{
    using K = AudioFieldKind;
    rsr::ui::section_title("Keys Season 3 does not read");
    note("They are kept for maps that have them.");
    edit_field(s, {"environment", "Environment", "", K::Text, "environment"}, editor);
    edit_field(s, {"isWaveAmbient", "Wave ambient", "0", K::Boolean});
    edit_field(s, {"occlusion_adjustment", "Occlusion outside", "0", K::Real});
}

// Name of the sound that will be heard once it is read; empty when none is on its way.
std::string_view loading_preview(const MapAudioPanelState &s)
{
    if (!s.queued_preview.empty())
        return s.queued_preview;
    if (s.bank_job.valid())
        return s.pending_reference;
    return s.preview_job.valid() && !s.discard_preview ? std::string_view(s.pending_preview_name) : std::string_view();
}
// Ends what plays and what is still being read. A running read ends by itself and is then dropped.
void stop_preview(MapAudioPanelState &s)
{
    s.queued_preview.clear();
    s.pending_reference.clear();
    s.discard_preview = s.preview_job.valid();
    if (s.player)
        s.player->stop();
}
void preview_reference(MapAudioPanelState &s, std::string_view ref, bool client_key)
{
    if (client_key)
        ref = point_audio::client_name(ref);
    const std::string name(ref); // stopping clears the names a caller may have handed in
    ref = name;
    stop_preview(s);
    s.status.clear();
    // One job per slot: replacing a running std::async future would block on it. The newest request plays next.
    if (s.preview_job.valid() || s.bank_job.valid())
    {
        s.queued_preview = name;
        return;
    }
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
            s.status = "This bank has several sounds of this name. Pick one under Whole map, Sound bank file.";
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
    s.bank_job = rsr::map::map_async([path = path_utf8(s.bank_path)] {
        return std::make_shared<Package>(open_audio_package(path));
    });
}

void poll_audio_sources(MapAudioPanelState &s)
{
    if (s.script_job.valid() && s.script_job.wait_for(0s) == std::future_status::ready)
    {
        try
        {
            s.script_events = s.script_job.get();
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
        if (!requested.empty())
        {
            if (s.event_ids.contains(point_audio::sound_id(requested)))
                preview_reference(s, requested, false);
            else
                s.status = "The sound banks changed while RUT was open. Start RUT again to read them.";
        }
    }
    catch (const std::exception &e)
    {
        s.status = e.what();
    }
}

void point_references(const Editor &editor, MapAudioPanelState &s)
{
    if (!rsr::ui::section_header("Sounds used by scripts", -1, false))
        return;
    note("Finds the sounds that scripts and the entities of this map start, and plays them.");
    rsr::ui::prop_label("Scripts folder");
    ImGui::InputText("##source-path", &s.script_path);
    note("Or paste script text to search");
    ImGui::InputTextMultiline("##script", &s.sound_script_text, {-1, ImGui::GetTextLineHeight() * 5});
    bool busy = s.preview_job.valid() || s.bank_job.valid();
    ImGui::BeginDisabled(s.script_job.valid() || busy);
    if (rsr::ui::secondary_button("Scan", rsr::ui::Icon::Search, {-FLT_MIN, 0}))
    {
        s.script_events = {};
        s.script_job = rsr::map::map_async([path = s.script_path, text = s.sound_script_text] {
            return sound_script::scan_sources(path_utf8(path), text);
        });
    }
    ImGui::EndDisabled();
    if (s.script_job.valid())
        ImGui::TextDisabled("Scanning sources...");
    auto &found = s.script_events;
    ImGui::TextWrapped("%zu scripts read", found.files);
    if (found.missing + found.skipped)
        ImGui::TextWrapped("%zu scripts could not be read", found.missing + found.skipped);
    if (!found.unresolved.empty())
        ImGui::TextWrapped("%zu sounds are chosen while the game runs, so their names are not known here",
                           found.unresolved.size());
    if ((!found.errors.empty() || !found.unresolved.empty()) &&
        rsr::ui::section_header("Details", int(found.errors.size() + found.unresolved.size()), false))
    {
        for (auto &line : found.errors)
            ImGui::TextWrapped("%s", line.c_str());
        for (auto &line : found.unresolved)
            ImGui::TextWrapped("%s", line.c_str());
    }
    if (s.bank)
        ImGui::TextWrapped("Open bank: %s", path_text(path_utf8(path_text(s.bank->path)).filename()).c_str());
    ImGui::BeginDisabled(busy);
    for (auto &path : found.banks)
    {
        if (ImGui::Button(path_text(path_utf8(path).filename()).c_str()))
        {
            s.bank_path = path;
            s.bank_job = rsr::map::map_async([file = path_utf8(path)] {
                return std::make_shared<Package>(open_audio_package(file));
            });
            break;
        }
    }
    ImGui::EndDisabled();
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputTextWithHint("##find-reference", "Search the sounds found", &s.reference_filter);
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
                label += "  in the open bank";
            else if (s.bank || !found.banks.empty())
                label += "  not found";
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
}

// Always the same height, so nothing below it moves when a sound starts or ends.
void point_transport(MapAudioPanelState &s)
{
    namespace kit = rsr::ui;
    bool live = false, paused = false, loop = false;
    const std::string loading(loading_preview(s));
    std::string text = loading.empty() ? "Nothing is playing" : "Loading  " + loading;
    auto *player = s.player.get();
    // The sound device can go away between 2 frames.
    const auto guarded = [&](auto &&act) {
        try
        {
            act();
        }
        catch (const std::exception &e)
        {
            s.status = e.what();
        }
    };
    guarded([&] {
        if (!player || (!player->playing() && !player->paused()))
            return;
        paused = player->paused();
        loop = player->looping();
        char time[32];
        std::snprintf(time, sizeof time, "%.1f s  ", player->position());
        if (loading.empty())
            text = time + s.preview_name;
        live = true;
    });
    ImGui::PushID("transport");
    ImGui::BeginDisabled(!live);
    if (kit::icon_button("##pause", paused ? kit::Icon::Play : kit::Icon::Pause, paused ? "Resume" : "Pause"))
        guarded([&] { paused ? player->resume() : player->pause(); });
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!live && loading.empty());
    if (kit::icon_button("##stop", kit::Icon::Stop, "Stop"))
        guarded([&] { stop_preview(s); });
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!live);
    if (kit::icon_button("##loop", kit::Icon::Refresh, "Repeat what is playing here. The map is not changed", loop))
        guarded([&] { player->looping(!loop); });
    ImGui::EndDisabled();
    ImGui::SameLine();
    float volume = preview_volume() * 100;
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (kit::met().icon_button - ImGui::GetFrameHeight()) * .5f);
    if (ImGui::SliderFloat("##preview-volume", &volume, 0, 100, "Volume %.0f%%", ImGuiSliderFlags_AlwaysClamp))
        guarded([&] {
            preview_volume(volume / 100, false);
            if (player)
                player->volume(volume / 100);
        });
    if (ImGui::IsItemDeactivatedAfterEdit())
        preview_volume(preview_volume(), true);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("How loud previews are in RUT. The map is not changed");
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float width = std::max(1.f, ImGui::GetContentRegionAvail().x);
    ImGui::Dummy({width, ImGui::GetTextLineHeight()});
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", text.c_str());
    kit::text_fit(ImGui::GetWindowDrawList(), at, at.x + width, kit::tok().dim, text.c_str());
    ImGui::PopID();
}
