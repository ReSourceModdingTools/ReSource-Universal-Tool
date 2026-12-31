// The collapsed inspector can use the space alongside the icon strip. Each
// property opens the existing editor, including fields too wide for this pane.
void laneInspectorSummary(bool routing = false)
{
    using namespace ImGui;
    auto d = GetWindowDrawList();
    const float w = GetContentRegionAvail().x;
    const bool narrow = w < 140;
    const bool details = w >= 255;
    const bool example = !laneExample.sources.empty();
    const float padX = narrow ? 5.f : 16.f;
    const int count = int(std::count_if(clips.begin(), clips.end(), [](const Clip &it) { return it.chosen; }));
    PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
    auto hint = [&](const char *message) {
        auto p = GetCursorScreenPos();
        float textWidth = w - padX * 2 - 46;
        float height = CalcTextSize(message, nullptr, false, textWidth).y + 22;
        d->AddRectFilled({p.x + padX, p.y}, {p.x + w - padX, p.y + height}, IM_COL32(11, 11, 12, 255), 6);
        ui::draw_icon(d, Icon::Refresh, {p.x + padX + 19, p.y + 18}, 13, muted);
        d->AddText(GetFont(), GetFontSize(), {p.x + padX + 36, p.y + 10}, muted, message, nullptr, textWidth);
        Dummy({w, height + 8});
    };
    auto row = [&](const String &caption, const String &shortName, float height, ImU32 color, const String &badge = "",
                   bool open = false) {
        auto p = GetCursorScreenPos();
        if (InvisibleButton(caption.c_str(), {w, height}))
            studioDetails = true;
        if (IsItemHovered())
            d->AddRectFilled(p, GetItemRectMax(), ui::tok().hover, 4);
        SetItemTooltip("%s - open Inspector", caption.c_str());
        float right = w - padX;
        if (details && !badge.empty())
        {
            float bw = std::min(w * .53f, CalcTextSize(badge.c_str()).x + 16);
            float mid = p.y + height * .5f;
            d->AddRectFilled({p.x + right - bw, mid - 10}, {p.x + right, mid + 10},
                             open && height == 34 ? tint(gold, .15f) : IM_COL32(24, 24, 27, 255), 10);
            labelAt({p.x + right - bw + 5, p.y}, bw - 10, height, badge, open && height == 34 ? gold : muted, .5f);
            right -= bw + 4;
        }
        float x = padX;
        if (!narrow && (open || color == ink) && height == 38)
        {
            ui::draw_icon(d, open ? Icon::ChevronDown : Icon::ChevronRight, {p.x + x + 6, p.y + 19}, 11, muted);
            x += 18;
        }
        labelAt({p.x + x, p.y}, right - x, height, narrow ? shortName : caption, color);
        return p;
    };
    auto choices = [&](const char *name, int &index, const char *const *items, int size) {
        auto p = GetCursorScreenPos();
        labelAt({p.x + padX, p.y}, 100, 34, name, muted);
        SetCursorScreenPos({p.x + 122, p.y + 5});
        bool changed = ui::segmented(name, &index, items, size);
        SetCursorScreenPos({p.x, p.y + 34});
        return changed;
    };
    if (tab == 4)
    {
        row("BATCH OPERATIONS", "Batch", 34, muted, std::to_string(steps.size()) + " steps");
        for (int i = 0; i < int(steps.size()); ++i)
        {
            auto &step = steps[i];
            PushID(i);
            auto p = GetCursorScreenPos();
            if (InvisibleButton("operation", {w, 56}))
                studioDetails = true;
            SetItemTooltip("%s - open Batch operations", step.label.c_str());
            float cardX = p.x + padX, right = p.x + w - padX;
            d->AddRectFilled({cardX, p.y}, {right, p.y + 50},
                             IsItemHovered() ? ui::tok().hover : IM_COL32(24, 24, 27, 255), 6);
            laneIcon(d, step.enabled ? Icon::Check : Icon::Plus, {cardX + 17, p.y + 25}, step.enabled ? gold : muted);
            if (!narrow)
            {
                const auto &name = step.label;
                auto v = compact(step.value);
                bool bake = name == "Loudness match", naming = name == "Rename";
                String sub = naming                   ? rename + (example ? "{n:02}" : "")
                             : bake                   ? v + " LUFS"
                             : name == "Pitch random" ? v + " st"
                             : name == "High-pass"    ? v + " Hz"
                             : name == "Fades"        ? "in 2 ms, out " + v + " ms"
                             : name == "Normalize"    ? "peak " + v + " dBFS"
                                                      : "below " + v + " dB" + (example ? ", keep 5 ms" : "");
                labelAt({cardX + 33, p.y + 5}, right - cardX - (details ? 113 : 38), 22, name, ink);
                ui::push_font_small();
                labelAt({cardX + 33, p.y + 25}, right - cardX - (details ? 110 : 38), 19, sub, laneFaint);
                if (details)
                {
                    labelAt({right - 84, p.y + 5}, 74, 22,
                            naming ? "Project"
                            : bake ? "Baked"
                                   : "Stored",
                            naming ? muted
                            : bake ? gold
                                   : IM_COL32(95, 176, 122, 255),
                            1);
                    labelAt({cardX + std::min(w * .55f, 170.f), p.y + 25},
                            right - cardX - std::min(w * .55f, 170.f) - 10, 19, bake ? "new source WAV" : step.key,
                            laneFaint, 1);
                }
                ui::pop_font();
            }
            PopID();
        }
        if (details)
        {
            Dummy({1, 8});
            SetCursorPosX(padX);
            if (pick("Add step", false, 100, Icon::Plus))
                OpenPopup("add batch step");
            if (BeginPopup("add batch step"))
            {
                for (int i = 0; i < 7; ++i)
                    if (MenuItem(steps[i].label.c_str()))
                        steps.push_back(steps[i]);
                EndPopup();
            }
            SameLine(w - padX - 128);
            String apply = "Apply to " + std::to_string(count);
            if (ui::primary_button(apply.c_str(), Icon::Check, {128, 28}, count > 0) && count > 0)
                applyBatchSteps();
            Dummy({1, 16});
            hint("Baked steps render a new WAV; undo restores the batch");
        }
    }
    else if ((studioConsole || routing) && !clips.empty())
    {
        auto &sound = clips[clip];
        auto name = takeStem(sound.name);
        String kind = mode == 'w' ? "Switch" : mode == 'e' ? "Sequence" : "Random";
        const bool source = routing && (!studioConsole || name.empty());
        row(source         ? flowSoundName(sound.name)
            : name.empty() ? sound.name
                           : name,
            "Sound", 34, ink, source ? "Sound" : kind + " container", true);
        row("General", "Main", 38, ink, "", true);
        auto slider = [&](const char *name, const char *label, float Clip::*member, float low, float high,
                          const String &value) {
            if (!details)
            {
                row(name, label, 38, muted);
                return;
            }
            auto p = GetCursorScreenPos();
            labelAt({p.x + padX, p.y}, 100, 38, name, muted);
            float x = p.x + 122, end = p.x + std::min(w - 84, 258.f), y = p.y + 19;
            SetCursorScreenPos({x - 6, p.y});
            InvisibleButton(name, {end - x + 12, 38});
            if (IsItemActive())
            {
                float fraction = std::clamp((GetIO().MousePos.x - x) / (end - x), 0.f, 1.f);
                float v = member == &Clip::gain && fraction < .2f
                              ? std::lerp(-96.f, std::lerp(low, high, .2f), fraction / .2f)
                              : std::lerp(low, high, fraction);
                sound.*member = v;
                for (auto &item : clips)
                    if (item.chosen && !routing)
                        item.*member = v;
            }
            float t = (sound.*member - low) / (high - low);
            if (member == &Clip::gain && t < .2f)
                t = .2f * (sound.*member + 96) / (std::lerp(low, high, .2f) + 96);
            float handle = std::lerp(x, end, std::clamp(t, 0.f, 1.f));
            d->AddRectFilled({x, y - 2}, {end, y + 2}, IM_COL32(38, 38, 43, 255), 2);
            d->AddRectFilled({x, y - 2}, {handle, y + 2}, gold, 2);
            d->AddCircleFilled({handle, y}, 7, gold);
            d->AddCircleFilled({handle, y}, 5, ink);
            labelAt({end + 6, p.y}, 62, 38, value, ink, 1);
        };
        slider("Volume", "Gain", &Clip::gain, -27, 12, number(sound.gain, "%.1f dB"));
        slider("Pitch", "Pitch", &Clip::pitch, -24, 24, number(sound.pitch * 100, "%+.0f ct"));
        if (routing)
            slider("Pitch random", "Rand", &Clip::random, 0, 12, number(sound.random * 100, "%.0f ct"));
        if (details)
        {
            auto p = GetCursorScreenPos();
            labelAt({p.x + padX, p.y}, 100, 38, "Output bus", muted);
            SetCursorScreenPos({p.x + 122, p.y + 6});
            String currentBus = flowRoute(&sound);
            String route = example ? laneExample.folder + " / " + currentBus : currentBus;
            if (routing && !flowFolders.empty())
                route = flowFolders.front().name + " / " + currentBus;
            if (laneDropdown(route.empty() ? "Master" : route.c_str(), w - 138))
                OpenPopup("route");
            if (BeginPopup("route"))
            {
                for (int i = 0; i < int(buses.size()); ++i)
                {
                    const auto &bus = buses[i].first;
                    if (Selectable(bus.empty() ? "Master" : bus.c_str(), currentBus == bus))
                    {
                        sourceRoutes[sound.file.empty() ? sound.name : sound.file] = bus;
                        busIndex = i;
                        sendMix();
                    }
                }
                if (MenuItem("Edit routing"))
                    studioDetails = true;
                EndPopup();
            }
            SetCursorScreenPos({p.x, p.y + 38});
        }
        else
            row("Output bus", "Bus", 38, muted);
        String rtpcBadge = parameter;
        if (routing)
        {
            row("Voice class", "Voice", 34, muted, voice);
            if (source)
            {
                row("Source", "Source", 38, ink, "", true);
                row("File", "File", 34, muted,
                    sound.file.empty() ? sound.name + (flowExample ? ".wav" : "") : sound.file);
                row("Format", "Format", 34, muted,
                    compact(audio.rate / 1000.f) + " kHz " +
                        (audio.channels == 2   ? "stereo"
                         : audio.channels == 1 ? "mono"
                                               : std::to_string(audio.channels) + " ch") +
                        " 16 bit");
                const char *ranges[] = {"Full", "In to Out"};
                choices("Range", range, ranges, 2);
                int repeat = infinite ? 2 : loop ? 1 : 0;
                const char *loops[] = {"Off", "Range", "Infinite"};
                if (choices("Loop", repeat, loops, 3))
                {
                    loop = repeat == 1;
                    infinite = repeat == 2;
                }
            }
            else
            {
                row(kind + " container", "Takes", 38, ink, "", true);
                const char *modes[] = {"Standard", "Shuffle"};
                int order = shuffle ? 1 : 0;
                if (choices("Mode", order, modes, 2))
                    shuffle = order == 1;
                const char *historySizes[] = {"Off", "1", "2"};
                choices("Avoid last", avoid, historySizes, 3);
                for (int i = 0; i < int(clips.size()); ++i)
                {
                    const auto &take = clips[i];
                    if (takeStem(take.name) != name)
                        continue;
                    PushID(i);
                    auto p = GetCursorScreenPos();
                    if (InvisibleButton("take", {w, 31}))
                    {
                        clip = i;
                        eventPreview = false;
                        if (native.decode)
                            selectBankAudio(false);
                    }
                    if (i == clip || IsItemHovered())
                        d->AddRectFilled({p.x + padX, p.y}, {p.x + w - padX, p.y + 30}, tint(gold, .1f), 4);
                    labelAt({p.x + padX + 8, p.y}, 36, 31, take.name.substr(name.size() + 1), ink);
                    requestOverview(take.asset);
                    flowWave(take, {p.x + padX + 44, p.y + 4}, w - 2 * padX - 106, 23, .85f);
                    labelAt({p.x + w - padX - 60, p.y}, 52, 31, "w " + compact(take.weight), muted, 1);
                    PopID();
                }
            }
            String prefix = flowRoute(&sound) + "/";
            auto n = std::count_if(mappings.begin(), mappings.end(),
                                   [&](const auto &item) { return item.first.starts_with(prefix); });
            rtpcBadge = std::to_string(n) + (n == 1 ? " curve" : " curves");
        }
        else
            Dummy({1, 14});
        row("RTPC", "RTPC", 38, ink, rtpcBadge, true);
        if (!parameter.empty() && !buses.empty())
        {
            auto found = mappings.find((routing ? flowRoute(&sound) : levels()[busIndex].first) + "/" + parameter +
                                       "/" + target);
            if (found != mappings.end())
            {
                auto p = GetCursorScreenPos();
                float span = std::min(318.f, w - 2 * padX);
                float h = routing ? std::clamp(GetContentRegionAvail().y - 160, 88.f, 170.f) : narrow ? 54.f : 170.f;
                if (InvisibleButton("parameter curve", {w, h}))
                {
                    tab = 3;
                    curves = true;
                    sheet = false;
                }
                p.x += padX;
                d->AddRectFilled(p, {p.x + span, p.y + h}, IM_COL32(13, 13, 15, 255), 6);
                for (int j = 1; j <= 3; ++j)
                {
                    float x = p.x + span * j / 4, y = p.y + h * j / 4;
                    d->AddLine({x, p.y}, {x, p.y + h}, grid);
                    d->AddLine({p.x, y}, {p.x + span, y}, grid);
                }
                ImVec2 points[5];
                for (int j = 0; j < 5; ++j)
                {
                    constexpr float times[] = {0, .30f, .55f, .80f, 1};
                    points[j] = {p.x + span * (example ? times[j] : j * .25f), p.y + h * (1 - found->second.points[j])};
                }
                d->AddPolyline(points, 5, gold, 0, narrow ? 1.f : 2.f);
                if (!narrow)
                    for (auto point : points)
                    {
                        d->AddCircleFilled(point, 4, IM_COL32(17, 17, 19, 255));
                        d->AddCircle(point, 4, gold, 0, 2);
                    }
                float x = p.x + span * std::clamp(live, 0.f, 1.f);
                for (float y = p.y; y < p.y + h; y += 6)
                    d->AddLine({x, y}, {x, y + 3}, lightGold);
                if (!narrow)
                {
                    row(parameter + " to " + target, "", 38, muted, example ? "0.62 to 0.77" : number(live));
                    Dummy({1, 4});
                }
            }
        }
        if (!routing)
            row(kind + " container", "Takes", 38, ink, shuffle ? "Shuffle" : "");
        row("Positioning", "3D", 38, ink, emitter ? "3D emitter" : "");
        row("Conversion", "Codec", 38, ink, formatName);
        row("Advanced", "More", 38, ink);
    }
    else if (!clips.empty())
    {
        auto &sound = clips[clip];
        row(std::to_string(count) + " ITEMS", std::to_string(count) + " clips", 34, muted,
            count > 1 ? "Multi edit" : "", true);
        auto field = [&](const char *caption, const char *shortName, const char *key, const String &value) {
            auto p = row(caption, shortName, 34, muted);
            if (!details)
                return;
            d->AddRectFilled({p.x + 122, p.y + 4}, {p.x + 232, p.y + 30}, IM_COL32(11, 11, 12, 255), 4);
            labelAt({p.x + 129, p.y}, 98, 34, value, ink);
            if (IsWindowHovered() && IsMouseHoveringRect(p, {p.x + w, p.y + 34}))
                SetTooltip("Name in the Miles project: %s", key);
        };
        auto ms = [&](float Clip::*member) {
            for (auto &item : clips)
                if (count > 1 && item.chosen && item.*member != sound.*member)
                    return String("mixed");
            return number(sound.*member * 1000, "%.0f ms");
        };
        field("Start", "Start", "start_ms", example ? "mixed" : ms(&Clip::start));
        field("End", "End", "end_ms", ms(&Clip::end));
        field("Fade in", "Fade in", "fade_in_ms", example ? "mixed" : ms(&Clip::fadeIn));
        field("Fade out", "Out", "fade_out_ms", example ? "+20 ms rel" : ms(&Clip::fadeOut));
        field("Volume", "Gain", "gain_db", number(example ? -2.f : sound.gain, "%.1f dB"));
        field("Pitch", "Pitch", "pitch_st", number(sound.pitch, "%+.1f st"));
        field("Pitch random", "Rand", "pitch_random_st", number(example ? 1.f : sound.random, "%.1f st"));
        field("Pre-delay", "Delay", "pre_delay_ms", example ? "0 ms" : ms(&Clip::delay));
        field("Loop", "Loop", "loop_mode", "Repeat " + std::to_string(example ? 2 : sound.loops));
        field("Loop overlap", "Blend", "loop_crossfade_ms", ms(&Clip::overlap));
        row("Rendered for preview", "Render", 38, ink, "", true);
        if (w >= 305)
        {
            const char *shapes[] = {"Linear", "Fast", "Slow", "S"};
            choices("Fade shape", sound.shape, shapes, 4);
            int reverse = sound.reverse ? 1 : 0;
            const char *directions[] = {"Off", "On"};
            choices("Reverse", reverse, directions, 2);
            sound.reverse = reverse != 0;
            Dummy({1, 1});
        }
        else
        {
            row("Fade shape", "Shape", 34, muted);
            row("Reverse", "Rev", 34, muted);
        }
    }
    PopStyleVar();
}
