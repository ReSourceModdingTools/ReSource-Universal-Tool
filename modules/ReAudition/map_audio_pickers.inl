// Included in map_audio_entities_ui.cpp. Searchable lists of what the installed game ships, and what each entry does.
void preview_reference(MapAudioPanelState &, std::string_view, bool);
void point_transport(MapAudioPanelState &);
void stop_preview(MapAudioPanelState &);
std::string_view loading_preview(const MapAudioPanelState &);
void poll_library(MapAudioPanelState &s)
{
    if (!s.library_started)
        read_audio_library(s);
    if (s.library_job.valid() && s.library_job.wait_for(0s) == std::future_status::ready)
        try
        {
            ++s.reads;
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
        s.playback_job = rsr::map::map_async([banks = s.catalog.index.banks] {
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
            ++s.reads;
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
// The name is in none of the sound banks of the game that is set up, nor in the bank opened here.
bool missing_event(const MapAudioPanelState &s, std::string_view event)
{
    const auto id = point_audio::sound_id(event);
    return !s.catalog.names.empty() && !s.catalog_job.valid() && !s.catalog.index.matches.contains(id) &&
           !s.script_events.matches.contains(id) && !s.event_ids.contains(id);
}
void play_button(MapAudioPanelState &s, const std::string &name, bool client_key = false)
{
    const std::string_view heard = client_key ? point_audio::client_name(name) : std::string_view(name);
    const bool playing = s.player && (s.player->playing() || s.player->paused()) &&
                         point_audio::sound_id(s.preview_name) == point_audio::sound_id(heard);
    const auto id = point_audio::sound_id(heard);
    const auto loading = loading_preview(s);
    const bool active = playing || (!loading.empty() && point_audio::sound_id(loading) == id);
    const bool unknown = missing_event(s, heard);
    ImGui::BeginDisabled(name.empty() || unknown);
    if (rsr::ui::icon_button("##play", active ? rsr::ui::Icon::Stop : rsr::ui::Icon::Play, active ? "Stop" : "Play"))
    {
        if (active)
            stop_preview(s);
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
    fact("Repeats", play->loops   ? "Loops until it is stopped"
                    : play->plays ? "One shot, plays and ends"
                                  : "The event starts no sound of its own");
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
// A clipped list of rows in the pane's own scrolling: an optional play button, the name and a short state at the right
// edge.
template <class Row, class Hover>
int pick_rows(MapAudioPanelState &s, std::size_t count, bool playable, Row &&row, Hover &&hover)
{
    int picked = -1;
    const float step = std::max(ImGui::GetFrameHeight(), playable ? rsr::ui::met().icon_button : 0.f) +
                       ImGui::GetStyle().ItemSpacing.y;
    ImGui::PushID("rows");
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
    ImGui::PopID();
    return picked;
}
bool contains(const std::string &text, const std::string &lowered)
{
    return lowered.empty() || lower(text).find(lowered) != std::string::npos;
}
// The first word of an event name, which the game groups its sounds by.
std::string event_group(std::string_view name)
{
    return lower(std::string(name.substr(0, name.find('_'))));
}
constexpr std::size_t wave_bars = 96;
// Loudest sample of each slice of the clip, over the loudest of the whole clip.
std::vector<float> wave_of(const AudioClip &clip)
{
    std::vector<float> out(std::min(wave_bars, clip.samples.size()));
    float top = 0;
    for (std::size_t i = 0; i < clip.samples.size(); ++i)
    {
        const float v = std::abs(float(clip.samples[i]));
        auto &bar = out[i * out.size() / clip.samples.size()];
        bar = std::max(bar, v);
        top = std::max(top, v);
    }
    if (top > 0)
        for (auto &v : out)
            v /= top;
    return out;
}
// Decodes 1 event the list asked for last frame, so what is in view comes first and scrolling past costs nothing.
void poll_waves(MapAudioPanelState &s)
{
    const auto event = std::exchange(s.wave_wanted, {});
    if (s.wave_job.valid())
    {
        if (s.wave_job.wait_for(0s) != std::future_status::ready)
            return;
        auto [id, wave, error] = s.wave_job.get();
        if (wave.empty())
            s.wave_errors.insert_or_assign(id, std::move(error));
        s.waves.insert_or_assign(id, std::move(wave));
    }
    if (event.empty() || s.catalog.names.empty() || s.catalog_job.valid())
        return;
    if (!s.wave_reader)
        s.wave_reader = std::make_shared<MapAudioPanelState::Waves>(s.catalog);
    s.wave_job = rsr::map::map_async([reader = s.wave_reader, event] {
        std::tuple<std::uint64_t, std::vector<float>, std::string> out{point_audio::sound_id(event), {}, {}};
        try
        {
            std::get<1>(out) = wave_of(reader->probe.clip(event));
        }
        catch (const std::exception &e)
        {
            std::get<2>(out) = e.what();
        }
        return out;
    });
}
float sound_card_height()
{
    return rsr::ui::met().icon_button + ImGui::GetTextLineHeight() * 2 + rsr::ui::met().space_xs * 3;
}
// 1 sound: Play or Stop, its waveform, its name and what is known about it. True when it was picked.
bool sound_card(MapAudioPanelState &s, const std::string &name, const std::string &event, int used, bool selected,
                float width, float height)
{
    namespace kit = rsr::ui;
    const auto &t = kit::tok();
    const auto &m = kit::met();
    const ImVec2 at = ImGui::GetCursorScreenPos(), end{at.x + width, at.y + height};
    ImGui::SetNextItemAllowOverlap();
    const bool picked = ImGui::InvisibleButton("##pick", {width, height});
    const bool hovered = ImGui::IsItemHovered();
    auto *draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(at, end, ImGui::GetColorU32(hovered ? ImGuiCol_FrameBgHovered : ImGuiCol_FrameBg), m.space_xs);
    if (selected)
        draw->AddRect(at, end, ImGui::GetColorU32(ImGuiCol_CheckMark), m.space_xs, 0, 2);
    const float pad = m.space_xs, line = ImGui::GetTextLineHeight();
    const float left = at.x + pad + m.icon_button + m.space_s, right = end.x - m.space_s;
    const float top = at.y + pad, bottom = end.y - pad * 2 - line * 2;
    const auto wave = s.waves.find(point_audio::sound_id(event));
    const auto *play = audio_event_playback(s, event);
    std::string why;
    if (missing_event(s, event))
        kit::text_fit(draw, {left, top}, right, t.dim, "Not in this game's sound banks");
    else if (wave == s.waves.end())
    {
        if (ImGui::IsRectVisible(at, end) && s.wave_wanted.empty())
            s.wave_wanted = event;
    }
    else if (wave->second.empty())
    {
        if (const auto error = s.wave_errors.find(wave->first); error != s.wave_errors.end())
            why = error->second;
        kit::text_fit(draw, {left, top}, right, t.dim, play && !play->plays ? "This event is silent" : "No preview");
    }
    else
    {
        const float mid = (top + bottom) * .5f, half = (bottom - top) * .5f, step = (right - left) / wave->second.size();
        const ImU32 ink = ImGui::GetColorU32(selected ? ImGuiCol_CheckMark : ImGuiCol_PlotLines);
        for (std::size_t i = 0; i < wave->second.size(); ++i)
        {
            const float x = left + step * i, h = std::max(.5f, half * wave->second[i]);
            draw->AddRectFilled({x, mid - h}, {x + std::max(1.f, step * .6f), mid + h}, ink);
        }
    }
    std::string facts = repeat_text(play);
    if (used)
        facts += (facts.empty() ? "" : ", ") + ("used " + std::to_string(used) + (used == 1 ? " time" : " times"));
    kit::text_fit(draw, {at.x + m.space_s, end.y - pad - line * 2}, right, t.text, name.c_str());
    kit::text_fit(draw, {at.x + m.space_s, end.y - pad - line}, right, t.dim, facts.c_str());
    if (hovered)
        ImGui::SetItemTooltip("%s", (why.empty() ? name : name + "\n" + why).c_str());
    const ImVec2 next = ImGui::GetCursorScreenPos();
    ImGui::SetCursorScreenPos({at.x + pad, top});
    play_button(s, event);
    ImGui::SetCursorScreenPos(next);
    ImGui::Dummy({0, 0});
    return picked;
}
// Every event of the game's sound banks, or the loop events of its soundscapes. True when one was chosen.
bool event_browser(MapAudioPanelState &s, const std::unordered_map<std::uint64_t, int> &used, const std::string &current,
                   std::string &chosen)
{
    namespace kit = rsr::ui;
    bool picked = false;
    ImGui::PushID("event-browser");
    const char *const sources[] = {"Sound events", "Soundscapes"};
    kit::segmented("##source", &s.browse_source, sources, 2, nullptr, nullptr, ImGui::GetContentRegionAvail().x);
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputTextWithHint("##search", s.browse_source ? "Search soundscapes" : "Search sound events",
                             &s.browse_filter);
    const char *const repeats[] = {"All", "Loops", "One shot", "In this map"};
    const bool known = !s.playback.empty();
    const bool usable[] = {true, known, known, true};
    if (!known && s.browse_repeat != 3)
        s.browse_repeat = 0;
    kit::segmented("##repeat", &s.browse_repeat, repeats, 4, nullptr, nullptr, ImGui::GetContentRegionAvail().x,
                   usable);
    const auto uses = [&](std::string_view event) {
        const auto at = used.find(point_audio::sound_id(event));
        return at == used.end() ? 0 : at->second;
    };
    // The groups come from the names themselves.
    static std::map<std::string, int> groups;
    static std::pair<const MapAudioPanelState *, std::uint64_t> grouped{};
    if (const std::pair now{static_cast<const MapAudioPanelState *>(&s), s.reads}; now != grouped)
    {
        grouped = now;
        groups.clear();
        for (const auto &name : s.catalog.names)
            ++groups[event_group(name)];
        if (!groups.contains(s.browse_group))
            s.browse_group.clear();
    }
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("##group", s.browse_group.empty() ? "All kinds of sound" : s.browse_group.c_str()))
    {
        if (ImGui::Selectable("All kinds of sound", s.browse_group.empty()))
            s.browse_group.clear();
        for (const auto &[name, count] : groups)
            if (!name.empty() &&
                ImGui::Selectable((name + "  " + std::to_string(count) + "##" + name).c_str(), name == s.browse_group))
                s.browse_group = name;
        ImGui::EndCombo();
    }
    const auto wanted = [&](std::string_view event) {
        if (!s.browse_group.empty() && event_group(event) != s.browse_group)
            return false;
        if (!s.browse_repeat)
            return true;
        if (s.browse_repeat == 3)
            return uses(event) > 0;
        const auto *play = audio_event_playback(s, event);
        return play && play->plays && play->loops == (s.browse_repeat == 1);
    };
    // The lists hold up to every event of the game: filtered when a filter or the data changes, not per frame.
    struct Shown
    {
        const MapAudioPanelState *owner{};
        std::string filter, group;
        int source{}, repeat{};
        std::uint64_t reads{};
        std::unordered_map<std::uint64_t, int> used; // only for the sounds of this map
        bool operator==(const Shown &) const = default;
    };
    static Shown state;
    static std::vector<std::size_t> shown;
    const auto &loops = s.library.soundscapes;
    if (Shown now{&s, lower(s.browse_filter), s.browse_group, s.browse_source, s.browse_repeat, s.reads,
                  s.browse_repeat == 3 ? used : std::unordered_map<std::uint64_t, int>{}}; !(now == state))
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
    note(std::to_string(shown.size()) + (s.browse_source ? " soundscapes with a sound" : " sound events"));
    // A name of a bank that is not installed here is still a valid choice.
    if (shown.empty() && !s.browse_source && !s.browse_filter.empty() && !s.catalog_job.valid() &&
        kit::secondary_button("Use the typed name", kit::Icon::Check, {-FLT_MIN, 0}))
    {
        chosen = s.browse_filter;
        picked = true;
    }
    // Cards in the pane's own window: no second scrollbar, and only the rows in view are drawn.
    const auto &style = ImGui::GetStyle();
    const float room = ImGui::GetContentRegionAvail().x;
    const int columns = std::max(1, int((room + style.ItemSpacing.x) / (kit::met().label_w * 1.5f + style.ItemSpacing.x)));
    const float width = (room - style.ItemSpacing.x * (columns - 1)) / columns,
                height = sound_card_height();
    const auto selected = current.empty() ? 0 : point_audio::sound_id(current);
    ImGuiListClipper clip;
    clip.Begin(int((shown.size() + std::size_t(columns) - 1) / std::size_t(columns)), height + style.ItemSpacing.y);
    while (clip.Step())
        for (int r = clip.DisplayStart; r < clip.DisplayEnd; ++r)
        {
            const ImVec2 line = ImGui::GetCursorScreenPos();
            for (int c = 0; c < columns; ++c)
            {
                const auto i = std::size_t(r) * std::size_t(columns) + std::size_t(c);
                if (i >= shown.size())
                    break;
                const auto &event = event_of(i);
                ImGui::PushID(int(i));
                ImGui::SetCursorScreenPos({line.x + c * (width + style.ItemSpacing.x), line.y});
                if (sound_card(s, s.browse_source ? loops[shown[i]].name : event, event, uses(event),
                               !current.empty() && point_audio::sound_id(event) == selected, width, height))
                {
                    chosen = event;
                    picked = true;
                }
                ImGui::PopID();
            }
            ImGui::SetCursorScreenPos(line);
            ImGui::Dummy({room, height});
        }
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
