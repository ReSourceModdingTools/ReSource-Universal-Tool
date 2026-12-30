// Interactive tutorials (app/tutorials/tut_reaudition.cpp): reports real state, shows views and makes in-memory example
// edits on request. Nothing here writes a file, and edits need a tutorial example to be open.
bool unsavedWork()
{
    return (!clips.empty() || !events.empty()) && !rsr::ui::tutorial::in_workspace(fs::u8path(projectFile)) &&
           baseline != studioState(true);
}
// Asked before another file is opened or RUT closes. False keeps what is open.
bool confirmReplace(HWND owner)
{
    if (!unsavedWork())
        return true;
    const int answer = rsr::dialogs::message(owner, L"The preview settings have unsaved changes. Save them first?", L"ReAudition",
                                             MB_YESNOCANCEL | MB_ICONQUESTION);
    return answer == IDYES ? saveStudio() : answer == IDNO;
}
void tutorialSound()
{
    namespace tut = rsr::ui::tutorial;
    if (!tut::g_live)
        return;
    auto inside = [](const String &file) { return !file.empty() && tut::in_workspace(fs::u8path(file)); };
    auto text = [](const fs::path &file) {
        const auto name = file.u8string();
        return String(name.begin(), name.end());
    };
    const bool example = inside(projectFile);
    const bool free = busy.empty() && !analysis.valid();

    if (free)
        if (const char *arg = RSR_TUT_REQUEST("reaudition.load_example"))
        {
            if (unsavedWork())
                notice = "Save your preview settings first. The example replaces what is loaded.";
            else
            {
                path = text(tut::example(arg));
                notice.clear();
                if (path.size() >= 4 && matches(path.substr(path.size() - 4), ".wav"))
                {
                    retireBank();
                    readWave();
                }
                else
                    open();
            }
        }
    if (const char *arg = RSR_TUT_REQUEST("reaudition.sound.show_view"))
    {
        const std::string_view name = arg;
        tut::on_exit([this, tab = tab, mix = mix, lanes = lanes, sheet = sheet, studioConsole = studioConsole,
                      eventEditor = eventEditor, dynamic = dynamic, commands = commands, drawer = drawer] {
            this->tab = tab;
            this->mix = mix;
            this->lanes = lanes;
            this->sheet = sheet;
            this->studioConsole = studioConsole;
            this->eventEditor = eventEditor;
            this->dynamic = dynamic;
            this->commands = commands;
            this->drawer = drawer;
        });
        const bool eventView = name.starts_with("event");
        mix = sheet = false;
        drawer = Drawer::Closed;
        tab = eventView ? 0 : name == "batch" ? 4 : 1;
        lanes = eventView || name == "lanes";
        if (lanes)
        {
            studioConsole = name == "event_actions";
            dynamic = false;
        }
        if (eventView)
        {
            eventEditor = true;
            eventPreview = false;
        }
    }
    if (const char *arg = RSR_TUT_REQUEST("reaudition.sound.show_left"))
    {
        const std::string_view name = arg;
        tut::on_exit([this, left = left, mix = mix, sheet = sheet, search = search, tree = tree,
                      sourcesOpen = sourcesOpen] {
            this->left = left;
            this->mix = mix;
            this->sheet = sheet;
            this->search = search;
            this->tree = tree;
            this->sourcesOpen = sourcesOpen;
        });
        const int wanted = name == "events" ? 1 : name == "buses" ? 2 : 0;
        if (left != wanted)
            search.clear();
        left = wanted;
        mix = sheet = false;
        tree = sourcesOpen = true;
        drawer = Drawer::Closed;
    }
    if (const char *arg = RSR_TUT_REQUEST("reaudition.sound.show_drawer"))
    {
        tut::on_exit([this, drawer = drawer] { this->drawer = drawer; });
        drawer = std::string_view(arg) == "banks" ? Drawer::Banks : Drawer::Project;
    }
    if (RSR_TUT_DO("reaudition.sound.show_inspector"))
    {
        tut::on_exit([this, studioDetails = studioDetails] { this->studioDetails = studioDetails; });
        studioDetails = true;
    }
    if (RSR_TUT_DO("reaudition.sound.show_transport"))
    {
        tut::on_exit([this, expandedTransport = expandedTransport] { this->expandedTransport = expandedTransport; });
        expandedTransport = true;
    }
    if (RSR_TUT_DO("reaudition.sound.show_split"))
    {
        tut::on_exit([this, dynamic = dynamic] { this->dynamic = dynamic; });
        dynamic = true;
    }
    if (const char *arg = RSR_TUT_REQUEST("reaudition.sound.fill_path"))
        path = text(tut::example(arg));
    if (RSR_TUT_DO("reaudition.sound.play_range"))
    {
        tut::on_exit([this, range = range] { this->range = range; });
        range = 1;
    }
    if (const char *arg = RSR_TUT_REQUEST("reaudition.sound.example_output"); arg && example)
    {
        tut::on_exit([this, destination = destination] { this->destination = destination; });
        // Save copy takes a new file beside the project, Compile bank a new folder. Both stay in the tutorial folder.
        const bool copy = std::string_view(arg) == "copy";
        const auto source = fs::u8path(projectFile);
        const auto folder = copy ? source.parent_path() : tut::workspace() / "reaudition" / "out";
        std::error_code error;
        fs::create_directories(folder, error);
        const auto stem = text(source.stem()) + (copy ? "_copy" : "_bank");
        for (int i = 1;; ++i)
        {
            const auto file = folder / fs::u8path(stem + (i > 1 ? "_" + std::to_string(i) : "") + (copy ? ".json" : ""));
            if (fs::exists(file, error))
                continue;
            destination = text(file);
            break;
        }
    }
    if (const char *arg = RSR_TUT_REQUEST("reaudition.sound.edit_clip"); arg && example && !clips.empty())
    {
        const std::string_view change = arg;
        auto &it = clips[std::clamp(clip, 0, int(clips.size()) - 1)];
        const float length = std::max(0.f, it.end - it.start);
        if (change == "playhead")
        {
            cursor = std::clamp(it.delay + length * it.stretch * .5f, 0.f, duration);
            if (device.handle)
                startPreview(cursor);
        }
        else if (change == "zoom")
        {
            tut::on_exit([this, zoom = zoom] { this->zoom = zoom; });
            zoom = std::clamp(zoom * 2, 1.f, 12.f); // the ruler's own zoom range
        }
        else if (change == "range")
        {
            markIn = std::clamp(it.delay + length * it.stretch * .25f, 0.f, duration);
            markOut = std::clamp(it.delay + length * it.stretch * .75f, markIn, duration);
        }
        else
        {
            undo = clips;
            if (change == "trim_start")
            {
                it.start += length * .1f;
                it.delay += length * .1f;
            }
            else if (change == "trim_end")
                it.end -= length * .1f;
            else if (change == "fade")
                it.fadeOut = length * .2f;
            else if (change == "quieter")
                it.gain = std::max(it.gain - 6, gainFloorDb);
            else if (change == "move")
                it.delay += length * .2f;
            else if (change == "pitch")
                it.pitch = 3;
        }
    }

    const Clip *sound = !clips.empty() ? &clips[std::clamp(clip, 0, int(clips.size()) - 1)] : nullptr;
    const auto found = actions.find(selected);
    const auto *list = found != actions.end() && !found->second.empty() ? &found->second : nullptr;
    const bool wave = example && free && !audio.pcm.empty() && sound;
    if (ImGui::GetTime() >= unsavedNext || ImGui::GetTime() + 1 < unsavedNext)
    {
        // Comparing a large bank takes time, so a running tutorial does it twice a second.
        unsavedNext = ImGui::GetTime() + .5;
        unsavedShown = unsavedWork();
    }
    // Trimming moves the start of the clip with its left edge, so only the rest of the delay is a move. Edges can also
    // snap a little to a silent point.
    const float moved = sound ? sound->delay - sound->start : 0;

    RSR_TUT_STATE("reaudition.unsaved", unsavedShown);
    RSR_TUT_STATE("reaudition.has_project", example && free && (!clips.empty() || !events.empty()));
    RSR_TUT_STATE("reaudition.sound.has_wave", wave);
    RSR_TUT_STATE("reaudition.sound.single_wave", wave && clips.size() == 1);
    RSR_TUT_STATE("reaudition.sound.has_several", wave && clips.size() > 1);
    RSR_TUT_STATE("reaudition.sound.has_events", example && free && !events.empty());
    RSR_TUT_STATE("reaudition.sound.path_filled", inside(path));
    RSR_TUT_STATE("reaudition.sound.drawer_project", drawer == Drawer::Project);
    RSR_TUT_STATE("reaudition.sound.drawer_banks", drawer == Drawer::Banks);
    RSR_TUT_STATE("reaudition.sound.tab_sound", !mix && tab == 1);
    RSR_TUT_STATE("reaudition.sound.tab_batch", !mix && tab == 4);
    RSR_TUT_STATE("reaudition.sound.lanes_on", !mix && lanes);
    RSR_TUT_STATE("reaudition.sound.commands_open", commands);
    RSR_TUT_STATE("reaudition.sound.playing", running && !paused);
    RSR_TUT_STATE("reaudition.sound.paused", running && paused);
    RSR_TUT_STATE("reaudition.sound.loop_on", loop);
    RSR_TUT_STATE("reaudition.sound.range_on", range != 0);
    RSR_TUT_STATE("reaudition.sound.range_marked", markOut > markIn && (markIn > 0 || markOut < duration));
    RSR_TUT_STATE("reaudition.sound.playhead_moved", cursor > 0);
    RSR_TUT_STATE("reaudition.sound.zoomed", zoom > 1);
    RSR_TUT_STATE("reaudition.sound.view_wave", view == 0);
    RSR_TUT_STATE("reaudition.sound.trimmed_start", sound && sound->start > 0);
    RSR_TUT_STATE("reaudition.sound.trimmed_end", sound && sound->end < duration);
    RSR_TUT_STATE("reaudition.sound.faded", sound && (sound->fadeIn > 0 || sound->fadeOut > 0));
    RSR_TUT_STATE("reaudition.sound.quieter", sound && sound->gain < 0);
    RSR_TUT_STATE("reaudition.sound.moved", moved > duration * .02f);
    RSR_TUT_STATE("reaudition.sound.pitched", sound && sound->pitch != 0);
    RSR_TUT_STATE("reaudition.sound.filtered", !search.empty());
    RSR_TUT_STATE("reaudition.sound.unfiltered", search.empty());
    RSR_TUT_STATE("reaudition.sound.takes_sequence", mode == 'e');
    RSR_TUT_STATE("reaudition.sound.grid_on", snap);
    RSR_TUT_STATE("reaudition.sound.zero_on", zero);
    RSR_TUT_STATE("reaudition.sound.ripple_on", ripple);
    RSR_TUT_STATE("reaudition.sound.dynamic_on", dynamic);
    RSR_TUT_STATE("reaudition.sound.remove_silence_on", removeQuiet);
    RSR_TUT_STATE("reaudition.sound.has_action", list != nullptr);
    RSR_TUT_STATE("reaudition.sound.action_rtpc",
                  list && (*list)[std::clamp(actionIndex, 0, int(list->size()) - 1)].kind == "Set RTPC");
    RSR_TUT_STATE("reaudition.sound.batch_applied",
                  std::any_of(clips.begin(), clips.end(), [](const Clip &item) { return item.applied; }));
    RSR_TUT_STATE("reaudition.sound.after_on", after);
    std::error_code error;
    RSR_TUT_STATE("reaudition.sound.copy_saved", inside(destination) && fs::is_regular_file(fs::u8path(destination), error));
}
double unsavedNext = 0;
bool unsavedShown = false;
