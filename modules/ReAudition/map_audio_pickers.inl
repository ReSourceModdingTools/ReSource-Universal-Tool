// Included in map_audio_entities_ui.cpp. Searchable lists of what the installed game ships, and what each entry does.
void preview_reference(MapAudioPanelState &, std::string_view, bool);
void poll_library(MapAudioPanelState &s)
{
    if (!s.library_started)
        read_audio_library(s);
    if (s.library_job.valid() && s.library_job.wait_for(0s) == std::future_status::ready)
        try
        {
            s.library = s.library_job.get();
            auto &p = s.zones;
            p.installed = s.library.soundscapes;
            p.stock.clear();
            for (const auto &row : p.installed)
                p.stock.push_back(row.name);
            p.environments.clear();
            for (const auto &row : s.library.environments)
                p.environments.push_back(row.name);
            p.report.clear();
        }
        catch (const std::exception &e)
        {
            s.library = {};
            s.library.problems.push_back(e.what());
        }
    // Event names come first: the banks they were found in are the banks to read.
    if (!s.playback_started && s.catalog_started && !s.catalog_job.valid())
    {
        s.playback_started = true;
        s.playback_job = std::async(std::launch::async, [banks = s.catalog.index.banks] {
            std::pair<MapAudioPanelState::Playback, std::vector<std::string>> out;
            for (const auto &bank : banks)
                try
                {
                    auto read = read_miles_bank_playback(path_utf8(bank));
                    for (auto &[name, play] : read.events)
                        out.first.emplace(point_audio::sound_id(name), std::move(play));
                    out.second.insert(out.second.end(), read.errors.begin(), read.errors.end());
                }
                catch (const std::exception &e)
                {
                    out.second.push_back(bank + "  " + e.what());
                }
            return out;
        });
    }
    if (s.playback_job.valid() && s.playback_job.wait_for(0s) == std::future_status::ready)
        try
        {
            std::tie(s.playback, s.playback_errors) = s.playback_job.get();
        }
        catch (const std::exception &e)
        {
            s.playback_errors.push_back(e.what());
        }
}
void note(std::string_view text)
{
    if (text.empty())
        return;
    rsr::ui::push_font_small();
    ImGui::PushStyleColor(ImGuiCol_Text, rsr::ui::tok().dim);
    ImGui::PushTextWrapPos(0);
    ImGui::TextUnformatted(text.data(), text.data() + text.size());
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
    rsr::ui::pop_font();
}
void play_button(MapAudioPanelState &s, const std::string &name, bool client_key = false)
{
    const std::string_view heard = client_key ? point_audio::client_name(name) : std::string_view(name);
    const bool playing = s.player && s.player->playing() &&
                         point_audio::sound_id(s.preview_name) == point_audio::sound_id(heard);
    ImGui::BeginDisabled(name.empty());
    if (rsr::ui::icon_button("##play", playing ? rsr::ui::Icon::Stop : rsr::ui::Icon::Play, playing ? "Stop" : "Play"))
    {
        if (playing)
        {
            s.player->stop();
            s.discard_preview = s.preview_job.valid();
        }
        else
            preview_reference(s, name, client_key);
    }
    ImGui::EndDisabled();
}
const char *repeat_text(const MilesEventPlayback *play)
{
    return !play ? "" : play->loops ? "Loops" : play->plays ? "One shot" : "No sound";
}
void fact(const char *label, const std::string &text)
{
    // Names from the game can be wider than the label column.
    const float x = ImGui::GetCursorPosX(), width = ImGui::CalcTextSize(label).x + rsr::ui::met().space_s;
    ImGui::PushStyleColor(ImGuiCol_Text, rsr::ui::tok().dim);
    ImGui::TextUnformatted(label);
    ImGui::PopStyleColor();
    ImGui::SameLine(x + std::max(width, rsr::ui::met().label_w));
    ImGui::TextWrapped("%s", text.c_str());
}
std::string number_text(double value)
{
    char text[32];
    std::snprintf(text, sizeof text, "%.4g", value);
    return text;
}
std::string span_text(const MilesEventPlayback::Value &v, const char *unit)
{
    std::string out;
    if (v.set)
        out = (v.low == v.high ? number_text(v.low) : number_text(v.low) + " to " + number_text(v.high)) + unit;
    if (v.driven)
        out += out.empty() ? "Set by the game while it plays" : ", also set by the game";
    return out;
}
// What the event itself decides. None of it is a map property, so it is shown and not editable.
void event_facts(MapAudioPanelState &s, std::string_view event)
{
    if (event.empty())
        return;
    const auto *play = audio_event_playback(s, event);
    if (!play)
    {
        if (s.catalog_job.valid() || s.playback_job.valid() || !s.playback_started)
            note("Reading how the sound plays...");
        else if (s.catalog.index.matches.contains(point_audio::sound_id(event)))
            note("How this event plays could not be read from its bank.");
        else
            note("This event is not in the installed sound banks.");
        return;
    }
    rsr::ui::chip(repeat_text(play), play->loops ? rsr::ui::Tone::Ok : rsr::ui::Tone::Neutral, play->loops,
                  play->loops  ? "The event repeats until it is stopped"
                  : play->plays ? "The event plays and ends"
                                : "The event starts no sound of its own");
    note("Set by the sound event. A map entity cannot change these values.");
    if (play->plays)
    {
        if (!play->loops && play->repeats > 1)
            fact("Plays", number_text(play->repeats) + " times");
        fact("Volume", span_text(play->gain_db, " dB"));
        if (play->gain_random_db != 0)
            fact("Volume varies", number_text(play->gain_random_db) + " dB");
        fact("Pitch", span_text(play->pitch_semitones, " semitones"));
        if (play->pitch_random_semitones != 0)
            fact("Pitch varies", number_text(play->pitch_random_semitones) + " semitones");
        fact("Start delay", span_text(play->delay_ms, " ms"));
    }
    fact("Heard up to", play->max_distance ? number_text(*play->max_distance) + " units" : "No limit in the event");
    if (play->external)
        note("It also starts an event of another bank, which is not counted here.");
}
void controllers(const char *title, const audio_zones::Environment::Controllers &rows)
{
    if (rows.empty())
        return;
    rsr::ui::push_font_semibold();
    ImGui::TextUnformatted(title);
    rsr::ui::pop_font();
    for (const auto &[name, value] : rows)
        fact(name.c_str(), number_text(value));
}
void environment_facts(const audio_zones::Environment &e)
{
    fact("Based on", e.inherit.empty() ? (e.name == "default" ? "Nothing" : "default") : e.inherit);
    fact("Roof check", e.allow_roof ? "On" : "Off");
    std::string suffixes;
    for (const auto &x : e.suffixes)
        suffixes += (suffixes.empty() ? "" : ", ") + x;
    fact("Event suffixes", suffixes.empty() ? "None" : suffixes);
    if (!e.listener_play_event.empty())
        fact("Room sound", e.listener_play_event);
    controllers("Reverb and tails on sounds", e.emitter);
    controllers("Room effects on the listener", e.listener);
}
void soundscape_facts(MapAudioPanelState &s, const audio_zones::Definition &d, bool controls)
{
    fact("Automatic DSP", d.automatic ? "On" : "Off");
    if (d.automatic)
        fact("DSP mix", d.mix);
    fact("Loop event", d.loop.empty() ? "None" : d.loop);
    if (!controls || d.loop.empty())
        return;
    ImGui::PushID("loop");
    play_button(s, d.loop);
    ImGui::PopID();
    event_facts(s, d.loop);
}
void library_status(MapAudioPanelState &s)
{
    if (s.library_job.valid())
        note("Reading the game's soundscapes and environments...");
    for (const auto &problem : s.library.problems)
        note(problem);
}
// A clipped, scrolling list of rows: an optional play button, the name and a short state at the right edge.
template <class Row, class Hover>
int pick_rows(MapAudioPanelState &s, std::size_t count, bool playable, Row &&row, Hover &&hover)
{
    int picked = -1;
    const float step = std::max(ImGui::GetFrameHeight(), playable ? rsr::ui::met().icon_button : 0.f) +
                       ImGui::GetStyle().ItemSpacing.y;
    if (ImGui::BeginChild("rows", {0, step * std::min(8.f, std::max(1.f, float(count)))}))
    {
        ImGuiListClipper clip;
        clip.Begin(int(count), step);
        while (clip.Step())
            for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
            {
                struct
                {
                    std::string name, sound, state;
                    bool selected = false;
                } r;
                std::tie(r.name, r.sound, r.state, r.selected) = row(std::size_t(i));
                ImGui::PushID(i);
                if (playable)
                {
                    play_button(s, r.sound);
                    ImGui::SameLine();
                }
                const ImVec2 at = ImGui::GetCursorScreenPos();
                const float right = at.x + ImGui::GetContentRegionAvail().x, pad = ImGui::GetStyle().FramePadding.y,
                            tag = r.state.empty() ? 0 : ImGui::CalcTextSize(r.state.c_str()).x;
                if (ImGui::Selectable("##pick", r.selected, ImGuiSelectableFlags_None, {0, ImGui::GetFrameHeight()}))
                    picked = i;
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
                {
                    ImGui::BeginTooltip();
                    ImGui::PushTextWrapPos(rsr::ui::met().label_w * 4);
                    ImGui::TextUnformatted(r.name.c_str());
                    hover(std::size_t(i));
                    ImGui::PopTextWrapPos();
                    ImGui::EndTooltip();
                }
                auto *draw = ImGui::GetWindowDrawList();
                rsr::ui::text_fit(draw, {at.x, at.y + pad}, right - tag - (tag > 0 ? rsr::ui::met().space_s : 0),
                                  rsr::ui::tok().text, r.name.c_str());
                if (tag > 0)
                    draw->AddText({right - tag, at.y + pad}, rsr::ui::tok().dim, r.state.c_str());
                ImGui::PopID();
            }
    }
    ImGui::EndChild();
    return picked;
}
bool contains(const std::string &text, const std::string &lowered)
{
    return lowered.empty() || lower(text).find(lowered) != std::string::npos;
}
// Every event of the game's sound banks, or the loop events of its soundscapes. True when one was chosen.
bool event_browser(MapAudioPanelState &s, std::string &chosen)
{
    namespace kit = rsr::ui;
    bool picked = false;
    ImGui::PushID("event-browser");
    const char *const sources[] = {"Sound events", "Soundscapes"};
    kit::segmented("##source", &s.browse_source, sources, 2, nullptr, nullptr, ImGui::GetContentRegionAvail().x);
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputTextWithHint("##search", s.browse_source ? "Search soundscapes" : "Search sound events",
                             &s.browse_filter);
    const char *const repeats[] = {"All", "Loops", "One shot"};
    const bool known = !s.playback.empty();
    const bool usable[] = {true, known, known};
    if (!known)
        s.browse_repeat = 0;
    kit::segmented("##repeat", &s.browse_repeat, repeats, 3, nullptr, nullptr, ImGui::GetContentRegionAvail().x,
                   usable);
    const auto wanted = [&](std::string_view event) {
        if (!s.browse_repeat)
            return true;
        const auto *play = audio_event_playback(s, event);
        return play && play->plays && play->loops == (s.browse_repeat == 1);
    };
    // The lists hold up to every event of the game: filtered when a filter or the data changes, not per frame.
    struct Shown
    {
        const MapAudioPanelState *owner{};
        std::string filter;
        int source{}, repeat{};
        std::size_t events{}, soundscapes{}, playback{};
        bool operator==(const Shown &) const = default;
    };
    static Shown state;
    static std::vector<std::size_t> shown;
    const auto &loops = s.library.soundscapes;
    if (Shown now{&s,           lower(s.browse_filter), s.browse_source,  s.browse_repeat, s.catalog.names.size(),
                  loops.size(), s.playback.size()};
        !(now == state))
    {
        state = std::move(now);
        shown.clear();
        if (s.browse_source)
        {
            for (std::size_t i = 0; i < loops.size(); ++i)
                if (!loops[i].loop.empty() && wanted(loops[i].loop) &&
                    (contains(loops[i].name, state.filter) || contains(loops[i].loop, state.filter)))
                    shown.push_back(i);
        }
        else
            for (std::size_t i = 0; i < s.catalog.names.size(); ++i)
                if (wanted(s.catalog.names[i]) && contains(s.catalog.names[i], state.filter))
                    shown.push_back(i);
    }
    if (s.browse_source)
        library_status(s);
    else if (s.catalog_job.valid())
        note("Reading the game's sound banks...");
    else if (s.catalog.names.empty())
        note("No sound banks found in the game folder.");
    if (s.playback_job.valid())
        note("Reading which sounds loop...");
    if (!s.playback_errors.empty())
        note(std::to_string(s.playback_errors.size()) + " events or banks could not be read. The first is " +
             s.playback_errors.front());
    // Data read again since the list was filtered may be shorter.
    std::erase_if(shown, [&](auto i) { return i >= (s.browse_source ? loops.size() : s.catalog.names.size()); });
    const auto event_of = [&](std::size_t i) -> const std::string & {
        return s.browse_source ? loops[shown[i]].loop : s.catalog.names[shown[i]];
    };
    const int row = pick_rows(
        s, shown.size(), true,
        [&](std::size_t i) {
            return std::tuple(s.browse_source ? loops[shown[i]].name : event_of(i), event_of(i),
                              std::string(repeat_text(audio_event_playback(s, event_of(i)))), false);
        },
        [&](std::size_t i) {
            if (s.browse_source)
                soundscape_facts(s, loops[shown[i]], false);
        });
    if (row >= 0)
    {
        chosen = event_of(std::size_t(row));
        picked = true;
    }
    note(std::to_string(shown.size()) + (s.browse_source ? " soundscapes with a sound" : " sound events"));
    ImGui::PopID();
    return picked;
}
// Named environments or soundscapes of the installed game and of this map. True when one was chosen.
bool source_browser(MapAudioPanelState &s, std::string_view source, const std::string &current,
                    const std::vector<audio_zones::Definition> &project, std::string &chosen)
{
    const bool rooms = source == "environment";
    ImGui::PushID("source-browser");
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputTextWithHint("##search", rooms ? "Search environments" : "Search soundscapes", &s.browse_filter);
    library_status(s);
    const auto filter = lower(s.browse_filter);
    std::vector<const audio_zones::Environment *> environments;
    std::vector<std::pair<const audio_zones::Definition *, bool>> soundscapes;
    if (rooms)
    {
        for (const auto &row : s.library.environments)
            if (contains(row.name, filter))
                environments.push_back(&row);
    }
    else
    {
        for (const auto &row : project)
            if (contains(row.name, filter))
                soundscapes.emplace_back(&row, true);
        for (const auto &row : s.library.soundscapes)
            if (contains(row.name, filter))
                soundscapes.emplace_back(&row, false);
    }
    const int row = pick_rows(
        s, rooms ? environments.size() : soundscapes.size(), !rooms,
        [&](std::size_t i) {
            if (rooms)
                return std::tuple(environments[i]->name, std::string{}, environments[i]->inherit,
                                  lower(environments[i]->name) == lower(current));
            const auto &[d, own] = soundscapes[i];
            return std::tuple(d->name, d->loop,
                              own ? std::string("This map")
                                  : std::string(repeat_text(audio_event_playback(s, d->loop))),
                              lower(d->name) == lower(current));
        },
        [&](std::size_t i) {
            if (rooms)
                environment_facts(*environments[i]);
            else
                soundscape_facts(s, *soundscapes[i].first, false);
        });
    if (row >= 0)
        chosen = rooms ? environments[std::size_t(row)]->name : soundscapes[std::size_t(row)].first->name;
    ImGui::PopID();
    return row >= 0;
}
void source_facts(MapAudioPanelState &s, std::string_view source, const std::string &name,
                  const std::vector<audio_zones::Definition> &project)
{
    if (name.empty())
        return;
    const auto unknown = [&] {
        if (!s.library_job.valid())
            note(s.library.problems.empty() ? "The installed game has no entry with this name."
                                            : "The game's list could not be read, so this name is not checked.");
    };
    if (source == "environment")
    {
        if (const auto *e = s.library.environment(name))
            environment_facts(*e);
        else
            unknown();
        return;
    }
    const auto own = std::find_if(project.begin(), project.end(),
                                  [&](const auto &d) { return lower(d.name) == lower(name); });
    if (own != project.end())
        soundscape_facts(s, *own, true);
    else if (const auto *d = s.library.soundscape(name))
        soundscape_facts(s, *d, true);
    else
        unknown();
}
